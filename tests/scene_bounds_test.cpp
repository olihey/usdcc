// What Fit to View frames (scene_bounds.h): the world-space box around the selected
// prims, or the whole stage, as the viewport draws them. Runs in usdcc_tests.
#include "test_harness.h"

#include "usdcc/usd/scene_bounds.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdGeom/tokens.h>

#include <cstdio>
#include <optional>
#include <string>

using usdcc::usd::measuredBounds;
using usdcc::usd::primBounds;
using usdcc::usd::sceneBounds;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
const char* kScene = R"(#usda 1.0
def Xform "World"
{
    double3 xformOp:translate = (10, 0, 0)
    uniform token[] xformOpOrder = ["xformOp:translate"]

    def Cube "Box"
    {
        double size = 2
    }

    def Sphere "Ball"
    {
        double radius = 1
        double3 xformOp:translate = (0, 5, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }

    def Cube "Hidden"
    {
        token visibility = "invisible"
        double3 xformOp:translate = (100, 0, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }

    def Cube "Guide"
    {
        uniform token purpose = "guide"
        double3 xformOp:translate = (0, -100, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
}

def Scope "Looks"
{
    def Material "Mat"
    {
    }
}
)";

// Unit squares with extents far too large, as some exporters author them: one plain, one
// hidden, one a guide, and one that a joint moves 10 up at time 1 and 20 up at time 2, under a
// root scaled to a tenth.
const char* kLooseExtents = R"(#usda 1.0
def Xform "World"
{
    double3 xformOp:translate = (10, 0, 0)
    uniform token[] xformOpOrder = ["xformOp:translate"]

    def Mesh "Plain"
    {
        float3[] extent = [(-1200, -1200, -1200), (1200, 1200, 1200)]
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
    }

    def Mesh "Hidden"
    {
        token visibility = "invisible"
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        point3f[] points = [(500, 0, 0), (501, 0, 0), (501, 1, 0), (500, 1, 0)]
    }

    def Mesh "Guide"
    {
        uniform token purpose = "guide"
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        point3f[] points = [(0, -100, 0), (1, -100, 0), (1, -99, 0), (0, -99, 0)]
    }

    def Sphere "Ball"
    {
        double radius = 1
        double3 xformOp:translate = (0, 5, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
}

def SkelRoot "Character"
{
    float3 xformOp:scale = (0.1, 0.1, 0.1)
    uniform token[] xformOpOrder = ["xformOp:scale"]

    def Skeleton "Skeleton" (
        prepend apiSchemas = ["SkelBindingAPI"]
    )
    {
        uniform token[] joints = ["Hip"]
        uniform matrix4d[] bindTransforms = [((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1))]
        uniform matrix4d[] restTransforms = [((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1))]
        rel skel:animationSource = </Character/Skeleton/Dance>

        def SkelAnimation "Dance"
        {
            uniform token[] joints = ["Hip"]
            quatf[] rotations = [(1, 0, 0, 0)]
            half3[] scales = [(1, 1, 1)]
            float3[] translations.timeSamples = {
                1: [(0, 10, 0)],
                2: [(0, 20, 0)],
            }
        }
    }

    def Mesh "Frill" (
        prepend apiSchemas = ["SkelBindingAPI"]
    )
    {
        float3[] extent = [(-1200, -1200, -1200), (1200, 1200, 1200)]
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
        int[] primvars:skel:jointIndices = [0] (
            elementSize = 1
            interpolation = "constant"
        )
        float[] primvars:skel:jointWeights = [1] (
            elementSize = 1
            interpolation = "constant"
        )
        rel skel:skeleton = </Character/Skeleton>
    }
}
)";

UsdStageRefPtr makeStage(const char* scene = kScene) {
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    stage->GetRootLayer()->ImportFromString(scene);
    return stage;
}

bool closeTo(const GfRange3d& a, const GfRange3d& b) {
    return (a.GetMin() - b.GetMin()).GetLength() < 1e-6 && (a.GetMax() - b.GetMax()).GetLength() < 1e-6;
}

std::string text(const std::optional<GfRange3d>& range) {
    if (!range) return "none";
    char buffer[160];
    std::snprintf(buffer, sizeof(buffer), "(%g %g %g)-(%g %g %g)", range->GetMin()[0], range->GetMin()[1],
                  range->GetMin()[2], range->GetMax()[0], range->GetMax()[1], range->GetMax()[2]);
    return buffer;
}
}  // namespace

USDCC_TEST(scene_bounds_of_selected_prims) {
    const UsdStageRefPtr stage = makeStage();
    const GfRange3d box(GfVec3d(9, -1, -1), GfVec3d(11, 1, 1));
    const GfRange3d ball(GfVec3d(9, 4, -1), GfVec3d(11, 6, 1));

    auto bounds = sceneBounds(stage, {SdfPath("/World/Box")});
    CHECK(bounds && closeTo(*bounds, box), "a cube, in world space (its extent computed): %s", text(bounds).c_str());
    bounds = sceneBounds(stage, {SdfPath("/World/Box"), SdfPath("/World/Ball")});
    CHECK(bounds && closeTo(*bounds, GfRange3d(GfVec3d(9, -1, -1), GfVec3d(11, 6, 1))), "two prims: around both: %s",
          text(bounds).c_str());
    bounds = sceneBounds(stage, {SdfPath("/World")});
    CHECK(bounds && closeTo(*bounds, GfRange3d(GfVec3d(9, -1, -1), GfVec3d(11, 6, 1))),
          "a parent: its visible, drawn children, not the hidden or guide ones: %s", text(bounds).c_str());
    bounds = sceneBounds(stage, {SdfPath("/World/Box"), SdfPath("/Looks/Mat")});
    CHECK(bounds && closeTo(*bounds, box), "a prim without bounds adds nothing: %s", text(bounds).c_str());
    bounds = sceneBounds(stage, {SdfPath("/World/Box.size")});
    CHECK(bounds && closeTo(*bounds, box), "a property path stands for its prim");

    CHECK(!sceneBounds(stage, {SdfPath("/Looks/Mat")}), "a material has none");
    CHECK(!sceneBounds(stage, {SdfPath("/Looks"), SdfPath("/World/Hidden"), SdfPath("/World/Guide")}),
          "nor a scope, a hidden prim, or a guide: %s",
          text(sceneBounds(stage, {SdfPath("/Looks"), SdfPath("/World/Hidden"), SdfPath("/World/Guide")})).c_str());
    CHECK(!sceneBounds(stage, {SdfPath("/Missing")}), "nor a path with no prim");
    UsdGeomImageable(stage->GetPrimAtPath(SdfPath("/World"))).MakeInvisible();
    CHECK(!sceneBounds(stage, {SdfPath("/World/Box")}), "nor a prim under a hidden parent");
    CHECK(!sceneBounds(stage, {}), "and with that hidden, the stage has nothing to show");
    CHECK(!sceneBounds(nullptr, {}), "nor no stage");
}

USDCC_TEST(scene_bounds_of_the_whole_stage) {
    const UsdStageRefPtr stage = makeStage();
    const auto bounds = sceneBounds(stage, {});
    CHECK(bounds && closeTo(*bounds, GfRange3d(GfVec3d(9, -1, -1), GfVec3d(11, 6, 1))),
          "nothing selected: everything drawn: %s", text(bounds).c_str());

    // With guides shown (docs/done/VIEWPORT_DISPLAY.md): the guide cube counts too.
    const auto withGuides = sceneBounds(stage, {}, UsdTimeCode::Default(),
                                        {UsdGeomTokens->default_, UsdGeomTokens->guide, UsdGeomTokens->proxy});
    CHECK(withGuides && closeTo(*withGuides, GfRange3d(GfVec3d(9, -101, -1), GfVec3d(11, 6, 1))),
          "guides shown: the guide adds its box: %s", text(withGuides).c_str());
    CHECK(sceneBounds(stage, {SdfPath("/World/Guide")}, UsdTimeCode::Default(),
                      {UsdGeomTokens->default_, UsdGeomTokens->guide}),
          "and a selected guide has bounds");

    const UsdStageRefPtr empty = UsdStage::CreateInMemory();
    empty->DefinePrim(SdfPath("/Empty"), TfToken("Xform"));
    CHECK(!sceneBounds(empty, {}), "a stage with no geometry has none");
}

USDCC_TEST(scene_bounds_of_one_prim) {
    const UsdStageRefPtr stage = makeStage();
    const auto at = [&](const char* path) { return primBounds(stage->GetPrimAtPath(SdfPath(path)), UsdTimeCode(1)); };
    auto bounds = at("/World/Hidden");
    CHECK(bounds && closeTo(*bounds, GfRange3d(GfVec3d(109, -1, -1), GfVec3d(111, 1, 1))), "a hidden prim has its box: %s",
          text(bounds).c_str());
    bounds = at("/World/Guide");
    CHECK(bounds && closeTo(*bounds, GfRange3d(GfVec3d(9, -101, -1), GfVec3d(11, -99, 1))), "and a guide: %s",
          text(bounds).c_str());
    bounds = at("/World");
    CHECK(bounds && closeTo(*bounds, GfRange3d(GfVec3d(9, -1, -1), GfVec3d(111, 6, 1))),
          "a parent's has the hidden ones, not the guides: %s", text(bounds).c_str());
    CHECK(!at("/Looks") && !at("/Looks/Mat") && !at("/Missing"), "nothing without geometry");
    stage->GetPrimAtPath(SdfPath("/World/Box")).SetActive(false);
    CHECK(!at("/World/Box"), "nor an inactive prim");
}

USDCC_TEST(measured_bounds_of_loose_extents) {
    const UsdStageRefPtr stage = makeStage(kLooseExtents);
    const GfRange3d plain(GfVec3d(10, 0, 0), GfVec3d(11, 1, 0));

    auto bounds = measuredBounds(stage, {SdfPath("/World/Plain")});
    CHECK(bounds && closeTo(*bounds, plain), "a mesh: round its points, not its authored extent: %s", text(bounds).c_str());
    bounds = measuredBounds(stage, {SdfPath("/World")});
    CHECK(bounds && closeTo(*bounds, GfRange3d(GfVec3d(9, 0, -1), GfVec3d(11, 6, 1))),
          "a parent: what is drawn under it, not the hidden mesh or the guide: %s", text(bounds).c_str());
    bounds = measuredBounds(stage, {SdfPath("/World/Guide")}, UsdTimeCode::Default(),
                            {UsdGeomTokens->default_, UsdGeomTokens->guide});
    CHECK(bounds && closeTo(*bounds, GfRange3d(GfVec3d(10, -100, 0), GfVec3d(11, -99, 0))), "a guide when guides are drawn: %s",
          text(bounds).c_str());
    CHECK(!measuredBounds(stage, {SdfPath("/World/Hidden"), SdfPath("/World/Guide"), SdfPath("/Missing")}),
          "none for what isn't drawn");
    CHECK(!measuredBounds(nullptr, {}), "nor for no stage");
}

USDCC_TEST(measured_bounds_of_a_skinned_mesh) {
    const UsdStageRefPtr stage = makeStage(kLooseExtents);
    auto bounds = measuredBounds(stage, {SdfPath("/Character/Frill")}, UsdTimeCode(1));
    CHECK(bounds && closeTo(*bounds, GfRange3d(GfVec3d(0, 1, 0), GfVec3d(0.1, 1.1, 0))), "where its joint puts it: %s",
          text(bounds).c_str());
    bounds = measuredBounds(stage, {SdfPath("/Character/Frill")}, UsdTimeCode(2));
    CHECK(bounds && closeTo(*bounds, GfRange3d(GfVec3d(0, 2, 0), GfVec3d(0.1, 2.1, 0))), "at the time asked for: %s",
          text(bounds).c_str());
}

USDCC_TEST(measured_bounds_agree_with_right_extents) {
    const UsdStageRefPtr stage = makeStage();
    for (const char* path : {"/World/Box", "/World/Ball", "/World"}) {
        const auto measured = measuredBounds(stage, {SdfPath(path)});
        const auto quick = sceneBounds(stage, {SdfPath(path)});
        CHECK(measured && quick && closeTo(*measured, *quick), "%s: %s", path, text(measured).c_str());
    }
    const auto measured = measuredBounds(stage, {});
    CHECK(measured && closeTo(*measured, GfRange3d(GfVec3d(9, -1, -1), GfVec3d(11, 6, 1))), "the whole stage: %s",
          text(measured).c_str());
    CHECK(!measuredBounds(stage, {SdfPath("/Looks/Mat")}), "a material has none");
}
