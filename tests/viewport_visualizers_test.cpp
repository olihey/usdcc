// A viewport's primvar visualizations made into lines (docs/done/PRIMVAR_VISUALIZERS.md §5): which
// prims they're drawn on, adding and taking them away, and the lines built on a worker.
// Runs in usdcc_tests.
#include "test_harness.h"

#include "usdcc/usd/viewport_visualizers.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/stage.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

#include <cmath>
#include <functional>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace usdcc::usd;

namespace {
// Two quads, one under a scope, with vertex normals.
constexpr const char* kStage = R"(#usda 1.0
def Xform "World"
{
    def Mesh "A"
    {
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        point3f[] points = [(0, 0, 0), (10, 0, 0), (10, 10, 0), (0, 10, 0)]
        normal3f[] normals = [(0, 0, 1), (0, 0, 1), (0, 0, 1), (0, 0, 1)] (
            interpolation = "vertex"
        )
    }

    def Scope "Group"
    {
        def Mesh "B"
        {
            int[] faceVertexCounts = [3]
            int[] faceVertexIndices = [0, 1, 2]
            point3f[] points = [(0, 0, 5), (1, 0, 5), (1, 1, 5)]
        }
    }
}
)";

UsdStageRefPtr makeStage() {
    SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    layer->ImportFromString(kStage);
    return UsdStage::Open(layer);
}

bool waitFor(const std::function<bool()>& done, int timeoutMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    return done();
}

std::size_t linesOf(const ViewportVisualizers& visualizers, std::size_t i = 0) {
    return i < visualizers.lines().size() ? visualizers.lines()[i].lines.size() : 0;
}
}  // namespace

USDCC_TEST(viewport_visualizers_prims) {
    const UsdStageRefPtr stage = makeStage();
    const auto paths = [](const std::vector<UsdPrim>& prims) {
        std::vector<std::string> result;
        for (const UsdPrim& prim : prims) result.push_back(prim.GetPath().GetString());
        return result;
    };
    CHECK(paths(ViewportVisualizers::primsFor(stage, {SdfPath("/World")}, false)) ==
              (std::vector<std::string>{"/World/A", "/World/Group/B"}),
          "the selected prim and those under it, only geometry");
    CHECK(paths(ViewportVisualizers::primsFor(stage, {SdfPath("/World/Group"), SdfPath("/World/Group/B")}, false)) ==
              std::vector<std::string>{"/World/Group/B"},
          "each once");
    CHECK(paths(ViewportVisualizers::primsFor(stage, {}, true)).size() == 2, "every prim");
    CHECK(ViewportVisualizers::primsFor(stage, {}, false).empty(), "nothing selected, nothing");
}

USDCC_TEST(viewport_visualizers_toggled) {
    const UsdStageRefPtr stage = makeStage();
    const std::vector<SdfPath> selection{SdfPath("/World/A")};
    PrimvarVisualizations shown =
        ViewportVisualizers::toggled({}, "normals", kNormalsVisualizer, true, stage, selection, UsdTimeCode::Default());
    CHECK(shown.shown.size() == 1 && std::abs(shown.shown[0].options.length - std::sqrt(200.0) * 0.015) < 1e-9,
          "the first gets 1.5%% of the selection's diagonal: %g", shown.shown.empty() ? 0.0 : shown.shown[0].options.length);
    shown.shown[0].options.xray = true;
    shown = ViewportVisualizers::toggled(shown, kFaceNormalsSubject, kFaceNormalsVisualizer, true, stage, {}, UsdTimeCode::Default());
    CHECK(shown.shown.size() == 2 && shown.shown[1].options == shown.shown[0].options, "the next takes the options there");
    CHECK(ViewportVisualizers::toggled(shown, "normals", kNormalsVisualizer, true, stage, selection, UsdTimeCode::Default()) == shown,
          "added once");
    shown = ViewportVisualizers::toggled(shown, "normals", {}, false, stage, selection, UsdTimeCode::Default());
    CHECK(shown.shown.size() == 1 && shown.shown[0].subject == kFaceNormalsSubject, "every one of a subject taken away");
}

USDCC_TEST(viewport_visualizers_lines) {
    const UsdStageRefPtr stage = makeStage();
    ViewportVisualizers visualizers;
    std::size_t changes = 0;
    QObject::connect(&visualizers, &ViewportVisualizers::linesChanged, [&changes]() { ++changes; });
    visualizers.setStage(stage);
    visualizers.setSelection({SdfPath("/World")});
    PrimvarVisualizations shown;
    shown.shown.push_back({"normals", kNormalsVisualizer, {.length = 1.0}});
    shown.shown.push_back({kFaceNormalsSubject, kFaceNormalsVisualizer, {.length = 1.0}});
    visualizers.setVisualizations(shown);
    CHECK(visualizers.isBuilding(), "asked for");
    CHECK(waitFor([&] { return !visualizers.isBuilding(); }) && changes == 1, "built once for the burst");
    CHECK(visualizers.lines().size() == 2 && linesOf(visualizers, 0) == 4 && visualizers.lines()[0].prims == 1,
          "the normals of the one mesh that has them: %zu", linesOf(visualizers, 0));
    CHECK(linesOf(visualizers, 1) == 2 && visualizers.lines()[1].prims == 2, "a face normal for each mesh's face");
    CHECK(visualizers.lines()[0].label == "Normals as Lines", "with the visualizer's label");

    // An edit, then a refresh.
    const UsdAttribute normals = stage->GetPrimAtPath(SdfPath("/World/A")).GetAttribute(TfToken("normals"));
    normals.Set(VtVec3fArray{GfVec3f(0, 0, 1), GfVec3f(0, 0, 1), GfVec3f(0, 0, 1), GfVec3f(0, 0, -1)});
    visualizers.refresh();
    CHECK(waitFor([&] { return !visualizers.isBuilding(); }) && visualizers.lines()[0].flipped == 1, "the edit is drawn");

    // The selection moves to the scope: only the second mesh, which has no normals.
    visualizers.setSelection({SdfPath("/World/Group")});
    CHECK(waitFor([&] { return !visualizers.isBuilding(); }) && visualizers.lines()[0].prims == 0 && linesOf(visualizers, 1) == 1,
          "the selection's prims only");

    // An unknown visualizer says so; none at all clears the lines.
    shown.shown = {{"normals", "test.gone", {.length = 1.0}}};
    visualizers.setVisualizations(shown);
    CHECK(waitFor([&] { return !visualizers.isBuilding(); }) && visualizers.lines().size() == 1 &&
              !visualizers.lines()[0].problems.empty(),
          "a visualizer that isn't there");
    visualizers.setVisualizations({});
    CHECK(waitFor([&] { return !visualizers.isBuilding(); }) && visualizers.lines().empty(), "off, nothing");
}
