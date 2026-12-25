// Primvar visualizers (docs/done/PRIMVAR_VISUALIZERS.md): what of a prim can be drawn, which
// visualizers match it by prim type, name, role and interpolation, and the lines the normals
// visualizers make. Runs in usdcc_tests.
#include "test_harness.h"

#include "usdcc/usd/primvar_visualizers.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/basisCurves.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/points.h>
#include <pxr/usd/usdGeom/tokens.h>

#include <algorithm>
#include <cmath>
#include <string>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace usdcc::usd;

namespace {
// A unit quad in z = 0 facing +z, two triangles (four corners, six face corners), with what the
// test asks for, under a scale of 2 in x.
constexpr const char* kStage = R"(#usda 1.0
def Xform "World" (
)
{
    double3 xformOp:scale = (2, 1, 1)
    uniform token[] xformOpOrder = ["xformOp:scale"]

    def Mesh "Quad"
    {
        int[] faceVertexCounts = [3, 3]
        int[] faceVertexIndices = [0, 1, 2, 0, 2, 3]
        point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
        normal3f[] normals = [(0, 0, 1), (0, 0, 1), (0, 0, 1), (0, 0, -1)] (
            interpolation = "vertex"
        )
        normal3f[] primvars:cornerN = [(0, 0, 1), (0, 0, 1), (0, 0, 1), (0, 0, 1), (0, 0, 1), (0, 0, -1)] (
            interpolation = "faceVarying"
        )
        normal3f[] primvars:faceN = [(0, 0, 1)] (
            interpolation = "uniform"
        )
        int[] primvars:faceN:indices = [0, 0]
        float[] primvars:dirt = [0, 1, 2, 3] (
            interpolation = "vertex"
        )
        vector3f[] velocities = [(1, 0, 0), (1, 0, 0), (1, 0, 0), (1, 0, 0)]
    }

    def Mesh "Left" (
    )
    {
        uniform token orientation = "leftHanded"
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
        point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0)]
    }

    def Mesh "Overridden"
    {
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
        point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0)]
        normal3f[] normals = [(1, 0, 0)] (
            interpolation = "constant"
        )
        normal3f[] primvars:normals = [(0, 0, 1)] (
            interpolation = "constant"
        )
    }

    def Points "Dots"
    {
        point3f[] points = [(0, 0, 0)]
        normal3f[] normals = [(0, 1, 0)]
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

std::vector<std::string> idsOf(const std::vector<const PrimvarVisualizer*>& visualizers) {
    std::vector<std::string> ids;
    for (const PrimvarVisualizer* visualizer : visualizers) ids.push_back(visualizer->id);
    return ids;
}

bool closeTo(const GfVec3d& a, const GfVec3d& b) { return (a - b).GetLength() < 1e-6; }

VisualizerOutput draw(const UsdStageRefPtr& stage, const char* path, const std::string& name, PrimvarVisualizerOptions options = {}) {
    const UsdPrim prim = stage->GetPrimAtPath(SdfPath(path));
    const std::vector<VisualizerSubject> subjects = visualizerSubjects(prim);
    VisualizerOutput output;
    const VisualizerSubject* subject = subjectNamed(subjects, name);
    VisualizerInput input;
    if (!subject || !readVisualizerInput(prim, *subject, UsdTimeCode::Default(), input)) {
        output.problem = "no subject";
        return output;
    }
    if (options.length == 0.0) options.length = 0.5;
    input.options = options;
    buildNormalLines(input, output);
    return output;
}
}  // namespace

USDCC_TEST(primvar_visualizer_subjects) {
    const UsdStageRefPtr stage = makeStage();
    const std::vector<VisualizerSubject> quad = visualizerSubjects(stage->GetPrimAtPath(SdfPath("/World/Quad")));
    const VisualizerSubject* normals = subjectNamed(quad, "normals");
    CHECK(normals && normals->source == VisualizerSource::Attribute && normals->interpolation == UsdGeomTokens->vertex,
          "the normals attribute, with its interpolation");
    const VisualizerSubject* faceN = subjectNamed(quad, "faceN");
    CHECK(faceN && faceN->source == VisualizerSource::Primvar && faceN->indexed && faceN->interpolation == UsdGeomTokens->uniform,
          "an indexed primvar");
    CHECK(subjectNamed(quad, "velocities") && subjectNamed(quad, "dirt"), "velocities and a float primvar");
    CHECK(!quad.empty() && quad.back().name == kFaceNormalsSubject && quad.back().source == VisualizerSource::Computed,
          "a mesh's computed face normals, last");

    const std::vector<VisualizerSubject> overridden = visualizerSubjects(stage->GetPrimAtPath(SdfPath("/World/Overridden")));
    const auto named = std::count_if(overridden.begin(), overridden.end(), [](const VisualizerSubject& s) { return s.name == "normals"; });
    const VisualizerSubject* winner = subjectNamed(overridden, "normals");
    CHECK(named == 1 && winner && winner->source == VisualizerSource::Primvar, "primvars:normals hides the attribute");

    const std::vector<VisualizerSubject> dots = visualizerSubjects(stage->GetPrimAtPath(SdfPath("/World/Dots")));
    CHECK(subjectNamed(dots, "normals") && !subjectNamed(dots, kFaceNormalsSubject), "points have normals but no faces");
    CHECK(visualizerSubjects(UsdPrim()).empty(), "no prim, nothing");
}

USDCC_TEST(primvar_visualizer_matching) {
    PrimvarVisualizers& registry = PrimvarVisualizers::instance();
    registry.reset();
    const UsdStageRefPtr stage = makeStage();
    const UsdPrim quad = stage->GetPrimAtPath(SdfPath("/World/Quad"));
    const std::vector<VisualizerSubject> subjects = visualizerSubjects(quad);

    CHECK(idsOf(registry.matching(quad, *subjectNamed(subjects, "normals"))) == std::vector<std::string>{kNormalsVisualizer},
          "a mesh's normals: Normals as Lines");
    CHECK(idsOf(registry.matching(quad, *subjectNamed(subjects, "cornerN"))) == std::vector<std::string>{kNormalsVisualizer},
          "another name, by its role");
    CHECK(registry.matching(quad, *subjectNamed(subjects, "dirt")).empty(), "a float: nothing");
    CHECK(idsOf(registry.matching(quad, *subjectNamed(subjects, "velocities"))) == std::vector<std::string>{kVectorsVisualizer},
          "velocities: Vectors as Arrows");
    CHECK(idsOf(registry.matching(quad, *subjectNamed(subjects, kFaceNormalsSubject))) == std::vector<std::string>{kFaceNormalsVisualizer},
          "computed face normals: Face Normals as Lines");
    const UsdPrim dots = stage->GetPrimAtPath(SdfPath("/World/Dots"));
    CHECK(registry.matching(dots, *subjectNamed(visualizerSubjects(dots), "normals")).empty(), "a Points prim isn't a Mesh");

    // A plugin's for any point-based prim, and one closer for meshes: the mesh's comes first.
    const std::uint64_t before = registry.generation();
    PrimvarVisualizer anyVectors;
    anyVectors.id = "test.vectors";
    anyVectors.label = "Vectors";
    anyVectors.primTypes = {TfType::Find<UsdGeomPointBased>()};
    anyVectors.roles = {SdfValueRoleNames->Normal, SdfValueRoleNames->Vector};
    anyVectors.build = [](const VisualizerInput&, VisualizerOutput&) {};
    registry.add(anyVectors);
    CHECK(registry.generation() > before, "adding counts");
    CHECK(idsOf(registry.matching(quad, *subjectNamed(subjects, "normals"))) ==
              (std::vector<std::string>{kNormalsVisualizer, "test.vectors"}),
          "the closer prim type first");
    CHECK(idsOf(registry.matching(dots, *subjectNamed(visualizerSubjects(dots), "normals"))) == std::vector<std::string>{"test.vectors"},
          "points get the point-based one");
    CHECK(idsOf(registry.matching(quad, *subjectNamed(subjects, "velocities"))) ==
              (std::vector<std::string>{kVectorsVisualizer, "test.vectors"}),
          "velocities by their name before by their role");

    PrimvarVisualizer onlyCorners = anyVectors;
    onlyCorners.id = "test.corners";
    onlyCorners.primTypes = {TfType::Find<UsdGeomMesh>()};
    onlyCorners.interpolations = {UsdGeomTokens->faceVarying};
    onlyCorners.applies = [](const UsdPrim& prim, const VisualizerSubject&) { return prim.GetName() == "Quad"; };
    registry.add(onlyCorners);
    CHECK(idsOf(registry.matching(quad, *subjectNamed(subjects, "cornerN")))[1] == "test.corners", "faceVarying matches");
    CHECK(idsOf(registry.matching(quad, *subjectNamed(subjects, "normals"))).size() == 2, "vertex doesn't");
    const UsdPrim overridden = stage->GetPrimAtPath(SdfPath("/World/Overridden"));
    PrimvarVisualizer constantCorners = onlyCorners;
    constantCorners.interpolations = {};
    registry.add(constantCorners);
    CHECK(idsOf(registry.matching(overridden, *subjectNamed(visualizerSubjects(overridden), "normals"))).size() == 2,
          "applies() turns it down on another prim");
    CHECK(registry.remove("test.corners") && !registry.remove("test.corners"), "removed once");

    PrimvarVisualizer typed = anyVectors;
    typed.id = "test.doubles";
    typed.types = {SdfValueTypeNames->Double3};
    CHECK(!visualizerMatch(typed, TfType::Find<UsdGeomMesh>(), *subjectNamed(subjects, "normals")), "float3 isn't double3");
    typed.types = {SdfValueTypeNames->Float3};
    CHECK(visualizerMatch(typed, TfType::Find<UsdGeomMesh>(), *subjectNamed(subjects, "normals")).has_value(), "normal3f is a float3");
    CHECK(!visualizerMatch(typed, TfType::Find<UsdGeomMesh>(), *subjectNamed(subjects, kFaceNormalsSubject)),
          "a computed subject only where asked for");
    registry.reset();
    CHECK(registry.visualizers().size() == 6 && registry.find(kNormalsVisualizer) && !registry.find("test.vectors"), "reset");
}

USDCC_TEST(primvar_visualizer_normal_lines) {
    const UsdStageRefPtr stage = makeStage();

    // Vertex normals: one line a point, in world space, the last one flipped against its faces.
    const VisualizerOutput vertex = draw(stage, "/World/Quad", "normals");
    CHECK(vertex.problem.empty() && vertex.lines.size() == 4 && vertex.elements == 4 && vertex.stride == 1, "a line per point: %zu",
          vertex.lines.size());
    CHECK(vertex.lines.size() == 4 && closeTo(vertex.lines[1].a, GfVec3d(2, 0, 0)) && closeTo(vertex.lines[1].b, GfVec3d(2, 0, 0.5)),
          "from the point, scaled into the world, the length in world units");
    CHECK(vertex.flipped == 1 && vertex.lines.size() == 4 && vertex.lines[3].color != vertex.lines[0].color, "the flipped one marked");
    PrimvarVisualizerOptions unmarked;
    unmarked.markFlipped = false;
    CHECK(draw(stage, "/World/Quad", "normals", unmarked).flipped == 0, "or not");

    // Face corners: pulled towards their face's centre.
    const VisualizerOutput corners = draw(stage, "/World/Quad", "cornerN");
    CHECK(corners.lines.size() == 6 && corners.flipped == 1, "a line per face corner");
    const GfVec3d centre(2.0 * 2.0 / 3.0, 1.0 / 3.0, 0.0);  // the first face's, scaled
    CHECK(corners.lines.size() == 6 && closeTo(corners.lines[0].a, GfVec3d(0, 0, 0) + centre * 0.15), "a corner starts inside its face");

    // Uniform through indices: one line a face, from its centre.
    const VisualizerOutput faces = draw(stage, "/World/Quad", "faceN");
    CHECK(faces.lines.size() == 2 && closeTo(faces.lines[0].a, centre), "a line per face, through the indices");

    // The length as the value's, times the length.
    PrimvarVisualizerOptions scaled;
    scaled.length = 2.0;
    scaled.scaleByValue = true;
    const VisualizerOutput long_ = draw(stage, "/World/Quad", "faceN", scaled);
    CHECK(long_.lines.size() == 2 && std::abs((long_.lines[0].b - long_.lines[0].a).GetLength() - 2.0) < 1e-6, "scaled by the value");

    // Computed face normals honour the orientation.
    const VisualizerOutput right = draw(stage, "/World/Quad", kFaceNormalsSubject);
    CHECK(right.lines.size() == 2 && right.lines[0].b[2] > right.lines[0].a[2], "right-handed: up");
    const VisualizerOutput left = draw(stage, "/World/Left", kFaceNormalsSubject);
    CHECK(left.lines.size() == 1 && left.lines[0].b[2] < left.lines[0].a[2], "left-handed: down");

    // The budget: every other element.
    const UsdPrim quad = stage->GetPrimAtPath(SdfPath("/World/Quad"));
    VisualizerInput input;
    CHECK(readVisualizerInput(quad, *subjectNamed(visualizerSubjects(quad), "cornerN"), UsdTimeCode::Default(), input), "read");
    input.options.length = 1.0;
    input.maxLines = 3;
    VisualizerOutput thinned;
    buildNormalLines(input, thinned);
    CHECK(thinned.stride == 2 && thinned.lines.size() == 3 && thinned.elements == 6, "thinned to the budget: %zu lines", thinned.lines.size());

    // What can't be drawn says why.
    input.values = VtValue(VtVec3fArray(5));
    buildNormalLines(input, thinned);
    CHECK(thinned.lines.empty() && thinned.problem == "5 normals for 6 face corners.", "a count that's off: %s", thinned.problem.c_str());
    input.values = VtValue(VtFloatArray(6));
    buildNormalLines(input, thinned);
    CHECK(thinned.lines.empty() && !thinned.problem.empty(), "not vectors");
    input.options.length = 0.0;
    buildNormalLines(input, thinned);
    CHECK(thinned.lines.empty() && !thinned.problem.empty(), "no length");
}

USDCC_TEST(primvar_visualizer_default_length) {
    const UsdStageRefPtr stage = makeStage();
    const double length = defaultVisualizerLength({stage->GetPrimAtPath(SdfPath("/World/Quad"))}, UsdTimeCode::Default());
    CHECK(std::abs(length - std::sqrt(5.0) * 0.015) < 1e-9, "1.5%% of the world bounds' diagonal: %g", length);
    CHECK(defaultVisualizerLength({}, UsdTimeCode::Default()) == 1.0, "no bounds: 1");
}

namespace {
// Phase 3's subjects: a mesh's velocities, rest positions and tangents with normals, and points
// with widths, under a translate of 10 in z.
constexpr const char* kMoreStage = R"(#usda 1.0
def Xform "World"
{
    double3 xformOp:translate = (0, 0, 10)
    uniform token[] xformOpOrder = ["xformOp:translate"]

    def Mesh "Quad"
    {
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
        vector3f[] velocities = [(2, 0, 0), (2, 0, 0), (0, 0, 0), (2, 0, 0)]
        point3f[] primvars:rest = [(0, 0, -1), (1, 0, 0), (1, 1, 0), (0, 1, 0)] (
            interpolation = "vertex"
        )
        vector3f[] primvars:tangents = [(1, 0, 0)] (
            interpolation = "uniform"
        )
        normal3f[] primvars:normals = [(0, 0, 1)] (
            interpolation = "uniform"
        )
        float3[] primvars:tangent = [(1, 0, 0), (1, 0, 0), (1, 0, 0)] (
            interpolation = "faceVarying"
        )
    }

    def Points "Dots"
    {
        point3f[] points = [(0, 0, 0), (5, 0, 0)]
        float[] widths = [1, 2] (
            interpolation = "vertex"
        )
    }
}
)";

VisualizerOutput drawWith(const UsdStageRefPtr& stage, const char* path, const std::string& name, const char* visualizerId) {
    const UsdPrim prim = stage->GetPrimAtPath(SdfPath(path));
    const std::vector<VisualizerSubject> subjects = visualizerSubjects(prim);
    const PrimvarVisualizer* visualizer = PrimvarVisualizers::instance().find(visualizerId);
    const VisualizerSubject* subject = subjectNamed(subjects, name);
    VisualizerOutput output;
    VisualizerInput input;
    if (!visualizer || !subject || !visualizerMatch(*visualizer, prim.GetPrimTypeInfo().GetSchemaType(), *subject) ||
        !readVisualizerInput(prim, *subject, UsdTimeCode::Default(), input, visualizer->alsoReads)) {
        output.problem = "no match";
        return output;
    }
    input.options.length = 0.5;
    visualizer->build(input, output);
    return output;
}
}  // namespace

USDCC_TEST(primvar_visualizer_more_lines) {
    PrimvarVisualizers::instance().reset();
    SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    layer->ImportFromString(kMoreStage);
    const UsdStageRefPtr stage = UsdStage::Open(layer);

    const VisualizerOutput arrows = drawWith(stage, "/World/Quad", "velocities", kVectorsVisualizer);
    CHECK(arrows.problem.empty() && arrows.elements == 4 && arrows.lines.size() == 9, "three arrows of three lines, none for a zero: %zu",
          arrows.lines.size());
    CHECK(arrows.lines.size() == 9 && closeTo(arrows.lines[0].a, GfVec3d(0, 0, 10)) && closeTo(arrows.lines[0].b, GfVec3d(0.5, 0, 10)),
          "from the point along the velocity, as long as asked");
    CHECK(arrows.lines.size() == 9 && closeTo(arrows.lines[1].a, GfVec3d(0.5, 0, 10)) && arrows.lines[1].b[0] < 0.5, "a head at its end");

    const VisualizerOutput rest = drawWith(stage, "/World/Quad", "rest", kRestOffsetsVisualizer);
    CHECK(rest.problem.empty() && rest.lines.size() == 1, "only the point that moved: %zu", rest.lines.size());
    CHECK(rest.lines.size() == 1 && closeTo(rest.lines[0].a, GfVec3d(0, 0, 9)) && closeTo(rest.lines[0].b, GfVec3d(0, 0, 10)),
          "from rest to now, in world space");

    const VisualizerOutput frames = drawWith(stage, "/World/Quad", "tangents", kTangentFramesVisualizer);
    CHECK(frames.problem.empty() && frames.lines.size() == 3, "a tangent, a normal, a bitangent: %zu", frames.lines.size());
    CHECK(frames.lines.size() == 3 && closeTo(frames.lines[0].a, GfVec3d(0.5, 0.5, 10)) && closeTo(frames.lines[2].b, GfVec3d(0.5, 1.0, 10)),
          "at the face's centre, the bitangent the normal crossed with the tangent");
    const VisualizerOutput corners = drawWith(stage, "/World/Quad", "tangent", kTangentFramesVisualizer);
    CHECK(corners.lines.empty() && corners.problem == "3 tangents for 4 face corners.", "%s", corners.problem.c_str());

    const VisualizerOutput crosses = drawWith(stage, "/World/Dots", "widths", kWidthsVisualizer);
    CHECK(crosses.problem.empty() && crosses.lines.size() == 6, "a cross a point: %zu", crosses.lines.size());
    CHECK(crosses.lines.size() == 6 && closeTo(crosses.lines[3].a, GfVec3d(4, 0, 10)) && closeTo(crosses.lines[3].b, GfVec3d(6, 0, 10)),
          "as long as the width");
}
