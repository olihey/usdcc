// The curve normals example plugin's visualizer (src/plugins/curve_normals_example,
// docs/done/PRIMVAR_VISUALIZERS.md §8): what it matches and the lines it makes. Runs in
// usdcc_tests, which builds curve_normals.cpp.
#include "test_harness.h"

#include "curve_normals.h"
#include "usdcc/usd/primvar_visualizers.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/tokens.h>

#include <algorithm>
#include <string>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace usdcc::usd;

namespace {
// Two linear curves of three points each along x, one at y = 0 and one at y = 1, moved up 10 in z.
constexpr const char* kStage = R"(#usda 1.0
def Xform "World"
{
    double3 xformOp:translate = (0, 0, 10)
    uniform token[] xformOpOrder = ["xformOp:translate"]

    def BasisCurves "Hair"
    {
        uniform token type = "linear"
        int[] curveVertexCounts = [3, 3]
        point3f[] points = [(0, 0, 0), (1, 0, 0), (2, 0, 0), (0, 1, 0), (1, 1, 0), (2, 1, 0)]
        normal3f[] normals = [(0, 0, 1), (0, 0, 1), (0, 0, 1), (0, 0, 1), (0, 0, 1), (0, 0, 1)] (
            interpolation = "vertex"
        )
        normal3f[] primvars:curveN = [(0, 1, 0), (0, -1, 0)] (
            interpolation = "uniform"
        )
        normal3f[] primvars:short = [(0, 0, 1)] (
            interpolation = "vertex"
        )
    }

    def Mesh "Quad"
    {
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
        point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0)]
        normal3f[] normals = [(0, 0, 1), (0, 0, 1), (0, 0, 1)] (
            interpolation = "vertex"
        )
    }
}
)";

UsdStageRefPtr makeStage() {
    SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    layer->ImportFromString(kStage);
    return UsdStage::Open(layer);
}

const VisualizerSubject* subjectNamed(const std::vector<VisualizerSubject>& subjects, const std::string& name) {
    const auto it = std::find_if(subjects.begin(), subjects.end(), [&name](const VisualizerSubject& s) { return s.name == name; });
    return it == subjects.end() ? nullptr : &*it;
}

bool closeTo(const GfVec3d& a, const GfVec3d& b) { return (a - b).GetLength() < 1e-6; }

VisualizerOutput draw(const UsdStageRefPtr& stage, const std::string& name, std::size_t maxLines = 250000) {
    const UsdPrim prim = stage->GetPrimAtPath(SdfPath("/World/Hair"));
    const std::vector<VisualizerSubject> subjects = visualizerSubjects(prim);
    VisualizerOutput output;
    const VisualizerSubject* subject = subjectNamed(subjects, name);
    VisualizerInput input;
    if (!subject || !readVisualizerInput(prim, *subject, UsdTimeCode::Default(), input)) {
        output.problem = "no subject";
        return output;
    }
    input.options.length = 0.5;
    input.maxLines = maxLines;
    curve_normals::buildCurveNormals(input, output);
    return output;
}
}  // namespace

USDCC_TEST(curve_normals_example_matching) {
    const UsdStageRefPtr stage = makeStage();
    PrimvarVisualizers& registry = PrimvarVisualizers::instance();
    registry.add(curve_normals::curveNormalsVisualizer());
    const UsdPrim hair = stage->GetPrimAtPath(SdfPath("/World/Hair"));
    const std::vector<VisualizerSubject> subjects = visualizerSubjects(hair);
    const auto ids = [&](const VisualizerSubject* subject) {
        std::vector<std::string> result;
        if (subject) {
            for (const PrimvarVisualizer* visualizer : registry.matching(hair, *subject)) result.push_back(visualizer->id);
        }
        return result;
    };
    CHECK(ids(subjectNamed(subjects, "normals")) == std::vector<std::string>{curve_normals::kId}, "the curves' normals");
    CHECK(ids(subjectNamed(subjects, "curveN")) == std::vector<std::string>{curve_normals::kId}, "a normal primvar, by its role");
    const UsdPrim quad = stage->GetPrimAtPath(SdfPath("/World/Quad"));
    const std::vector<VisualizerSubject> quadSubjects = visualizerSubjects(quad);
    const std::vector<const PrimvarVisualizer*> onQuad = registry.matching(quad, *subjectNamed(quadSubjects, "normals"));
    CHECK(onQuad.size() == 1 && onQuad[0]->id == kNormalsVisualizer, "not on a mesh");
    registry.reset();
}

USDCC_TEST(curve_normals_example_lines) {
    const UsdStageRefPtr stage = makeStage();
    const VisualizerOutput vertex = draw(stage, "normals");
    CHECK(vertex.problem.empty() && vertex.lines.size() == 6 && vertex.elements == 6, "a line per point: %zu", vertex.lines.size());
    CHECK(vertex.lines.size() == 6 && closeTo(vertex.lines[4].a, GfVec3d(1, 1, 10)) && closeTo(vertex.lines[4].b, GfVec3d(1, 1, 10.5)),
          "from the point, in world space, as long as asked");

    const VisualizerOutput uniform = draw(stage, "curveN");
    CHECK(uniform.problem.empty() && uniform.lines.size() == 2, "a line per curve: %zu", uniform.lines.size());
    CHECK(uniform.lines.size() == 2 && closeTo(uniform.lines[0].a, GfVec3d(1, 0, 10)) && closeTo(uniform.lines[1].b, GfVec3d(1, 0.5, 10)),
          "from each curve's middle point");

    const VisualizerOutput thinned = draw(stage, "normals", 3);
    CHECK(thinned.stride == 2 && thinned.lines.size() == 3, "every second point under a budget of 3");

    const VisualizerOutput wrong = draw(stage, "short");
    CHECK(wrong.lines.empty() && wrong.problem == "1 normals for 6 points.", "%s", wrong.problem.c_str());
}
