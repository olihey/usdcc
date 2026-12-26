// Select Elements and Paint (docs/done/PRIMVAR_VIEWER.md §21, §22), driven as the viewport drives
// them: clicks with each modifier, a marquee, the domain Auto picks, and brush strokes on a vertex,
// a uniform and a faceVarying primvar, with what refuses one. Runs in usdcc_tests.
#include "test_harness.h"

#include "usdcc/usd/element_tools.h"
#include "usdcc/usd/stage_manager.h"

#include <pxr/base/gf/frustum.h>
#include <pxr/base/gf/math.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/points.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/tokens.h>

#include <string>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace usdcc::usd;
using usdcc::tools::ToolContext;

namespace {
// A 2 by 1 grid of quads in z = 0 facing +z, with a primvar of each kind.
const char* const kStage = R"(#usda 1.0
def Mesh "Grid"
{
    int[] faceVertexCounts = [4, 4]
    int[] faceVertexIndices = [0, 1, 4, 3, 1, 2, 5, 4]
    point3f[] points = [(0, 0, 0), (1, 0, 0), (2, 0, 0), (0, 1, 0), (1, 1, 0), (2, 1, 0)]
    float[] primvars:dirt = [0, 0, 0, 0, 0, 0] (
        interpolation = "vertex"
    )
    color3f[] primvars:tint = [(0, 0, 0), (0, 0, 0)] (
        interpolation = "uniform"
    )
    float[] primvars:seam = [0, 0, 0, 0, 0, 0, 0, 0] (
        interpolation = "faceVarying"
    )
    float[] primvars:timed (
        interpolation = "vertex"
    )
    float[] primvars:timed.timeSamples = {
        1: [0, 0, 0, 0, 0, 0],
    }
    float primvars:whole = 0 (
        interpolation = "constant"
    )
}

def Xform "Empty"
{
}
)";

// A camera at (1, 0.5, 5) looking down -z at the grid, 1000 pixels square.
GfFrustum camera() {
    GfFrustum frustum;
    frustum.SetPerspective(60.0, 1.0, 0.1, 100.0);
    frustum.SetPosition(GfVec3d(1.0, 0.5, 5.0));
    return frustum;
}

struct Fixture {
    StageManager stages;
    StageRefPtr stage;
    UsdStageRefPtr usd;
    SdfPath hit;  // what the viewport's pick answers
    Fixture() {
        SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
        layer->ImportFromString(kStage);
        usd = UsdStage::Open(layer);
        stage = stages.adoptStage(usd);
    }
    ToolContext context(std::vector<SdfPath> selection = {SdfPath("/Grid")}, bool shift = false, bool control = false) {
        ToolContext ctx;
        ctx.stage = usd;
        ctx.selection = std::move(selection);
        const GfFrustum frustum = camera();
        ctx.viewMatrix = frustum.ComputeViewMatrix();
        ctx.projMatrix = frustum.ComputeProjectionMatrix();
        ctx.cameraPos = frustum.GetPosition();
        ctx.viewportPixels = GfVec2d(1000.0, 1000.0);
        ctx.pickPrim = [this](const GfVec2d&) { return hit; };
        ctx.shift = shift;
        ctx.control = control;
        return ctx;
    }
    GfVec2d ndc(const GfVec3d& world) const {
        const GfFrustum frustum = camera();
        ElementView view;
        view.view = frustum.ComputeViewMatrix();
        view.projection = frustum.ComputeProjectionMatrix();
        return *view.project(world);
    }
    static GfRay ray(const GfVec2d& ndc) { return camera().ComputePickRay(ndc); }
    VtFloatArray floats(const char* name) const {
        VtFloatArray values;
        UsdGeomPrimvarsAPI(usd->GetPrimAtPath(SdfPath("/Grid"))).GetPrimvar(TfToken(name)).ComputeFlattened(&values);
        return values;
    }
};

std::vector<std::size_t> list(std::initializer_list<std::size_t> items) { return items; }

void click(usdcc::tools::Tool& tool, Fixture& f, const GfVec3d& at, const ToolContext& ctx) {
    const GfVec2d ndc = f.ndc(at);
    const usdcc::tools::ToolResult result = tool.mousePress(ctx, ndc, Fixture::ray(ndc));
    if (result.newSelection) f.stages.setSelectedPaths(f.stage, *result.newSelection);
    const auto selection = tool.clickSelection();
    tool.mouseRelease();
    if (selection) f.stages.setSelectedPaths(f.stage, *selection);
}
}  // namespace

USDCC_TEST(element_tools_combine) {
    const SdfPath grid("/Grid");
    const PrimvarElements before{grid, "points", {1, 3}};
    const PrimvarElements picked{grid, "points", {3, 4}};
    CHECK(combineElements(before, picked, false, false).indices == list({3, 4}), "a plain click replaces");
    CHECK(combineElements(before, picked, true, false).indices == list({1, 3, 4}), "Shift adds");
    CHECK(combineElements(before, picked, false, true).indices == list({1}), "Ctrl removes");
    CHECK(combineElements(before, picked, true, true).indices == list({1, 4}), "both toggle");
    const PrimvarElements faces{grid, "faces", {0}};
    CHECK(combineElements(before, faces, true, false).indices == list({0}), "another domain starts afresh");
}

USDCC_TEST(element_tools_domain) {
    Fixture f;
    const UsdPrim grid = f.usd->GetPrimAtPath(SdfPath("/Grid"));
    const ElementShape shape = *elementShape(grid, UsdTimeCode::Default());
    CHECK(pickDomain(shape, "faces", grid, "seam") == "faces", "a domain chosen is kept");
    CHECK(pickDomain(shape, "auto", grid, "seam") == "face corners", "Auto: the focus primvar's, corners for faceVarying");
    CHECK(pickDomain(shape, "auto", grid, "tint") == "faces", "faces for uniform");
    CHECK(pickDomain(shape, "auto", grid, "whole") == "points", "points for a constant one");
    CHECK(pickDomain(shape, "auto", grid, "") == "points", "points without a focus");
    CHECK(pickDomain(shape, "curves", grid, "") == "points", "a domain the prim hasn't falls back");
}

USDCC_TEST(element_tools_select) {
    Fixture f;
    SelectElementsTool tool(stageLookup(&f.stages));
    tool.setOption("domain", std::string("points"));
    f.hit = SdfPath("/Grid");

    // A click on an unselected prim only selects it; the next picks on it.
    click(tool, f, GfVec3d(1.99, 0.01, 0), f.context({}));
    CHECK(f.stages.selectedPaths(f.stage) == std::vector<SdfPath>{SdfPath("/Grid")}, "the prim is selected");
    CHECK(f.stage->primvarElements().empty(), "and none of its points");
    click(tool, f, GfVec3d(1.99, 0.01, 0), f.context());
    CHECK(f.stage->primvarElements() == (PrimvarElements{SdfPath("/Grid"), "points", {2}}), "point 2 is picked");
    click(tool, f, GfVec3d(0.01, 0.99, 0), f.context({SdfPath("/Grid")}, true));
    CHECK(f.stage->primvarElements().indices == list({2, 3}), "Shift adds point 3");
    click(tool, f, GfVec3d(1.99, 0.01, 0), f.context({SdfPath("/Grid")}, false, true));
    CHECK(f.stage->primvarElements().indices == list({3}), "Ctrl removes point 2");

    // A marquee around the right face, from empty space.
    f.hit = SdfPath();
    tool.setOption("domain", std::string("faces"));
    const ToolContext ctx = f.context();
    const GfVec2d from = f.ndc(GfVec3d(1.05, -0.1, 0)), to = f.ndc(GfVec3d(2.1, 1.1, 0));
    tool.mousePress(ctx, from, Fixture::ray(from));
    CHECK(f.stage->primvarElements().empty(), "a plain click on nothing drops them");
    tool.mouseMove(ctx, to, Fixture::ray(to));
    CHECK(f.stage->primvarElements() == (PrimvarElements{SdfPath("/Grid"), "faces", {1}}), "the marquee picks face 1");
    CHECK(tool.readout() == "Select Elements  1 face", "the HUD says so: %s", tool.readout().c_str());
    const std::size_t withMarquee = tool.buildGizmo(ctx).lines.size();
    tool.mouseRelease();
    CHECK(withMarquee == tool.buildGizmo(ctx).lines.size() + 4 && tool.readout().empty(), "its rectangle is drawn, and gone after");

    // Edges, and a prim without elements.
    f.hit = SdfPath("/Grid");
    tool.setOption("domain", std::string("edges"));
    click(tool, f, GfVec3d(0.99, 0.5, 0), f.context());
    const ElementShape shape = *elementShape(f.usd->GetPrimAtPath(SdfPath("/Grid")), UsdTimeCode::Default());
    CHECK(f.stage->primvarElements().domain == "edges" && shape.edges[f.stage->primvarElements().indices.at(0)] == std::make_pair(1, 4),
          "the shared edge");
    f.hit = SdfPath("/Empty");
    click(tool, f, GfVec3d(0.5, 0.5, 0), f.context());
    CHECK(f.stages.selectedPaths(f.stage) == std::vector<SdfPath>{SdfPath("/Empty")} && f.stage->primvarElements().empty(),
          "a prim without elements is selected as Select does");
}

USDCC_TEST(element_tools_select_other) {
    Fixture f;
    const SdfPath grid("/Grid"), empty("/Empty");
    const auto selected = [&f]() { return f.stages.selectedPaths(f.stage); };
    const PrimvarElements points{grid, "points", {0, 2}};
    const auto reset = [&]() {
        f.stages.setSelectedPaths(f.stage, {grid});
        f.stage->setPrimvarElements(points);
    };
    SelectElementsTool tool(stageLookup(&f.stages));
    tool.setOption("domain", std::string("points"));
    const GfVec3d nowhere(1, 2.5, 0);

    reset();
    click(tool, f, nowhere, f.context());
    CHECK(selected().empty() && f.stage->primvarElements().empty(), "a click on nothing deselects everything");
    reset();
    click(tool, f, nowhere, f.context({grid}, true));
    CHECK(selected() == std::vector<SdfPath>{grid} && f.stage->primvarElements() == points, "with Shift it changes nothing");

    // Another prim: it alone, or with Shift it too.
    f.hit = empty;
    reset();
    click(tool, f, nowhere, f.context());
    CHECK(selected() == std::vector<SdfPath>{empty} && f.stage->primvarElements().empty(), "the other prim alone");
    reset();
    click(tool, f, nowhere, f.context({grid}, true));
    CHECK(selected() == (std::vector<SdfPath>{grid, empty}) && f.stage->primvarElements() == points, "Shift adds it");
    reset();
    click(tool, f, nowhere, f.context({grid}, false, true));
    CHECK(selected() == std::vector<SdfPath>{grid} && f.stage->primvarElements() == points, "Ctrl has nothing to remove");
    reset();
    click(tool, f, GfVec3d(2.01, -0.01, 0), f.context());
    CHECK(selected() == std::vector<SdfPath>{grid} && f.stage->primvarElements().indices == list({2}), "a point lit up beside the mesh is picked");
    reset();
    click(tool, f, GfVec3d(1.99, 0.01, 0), f.context());
    CHECK(selected() == std::vector<SdfPath>{empty}, "not one the other prim hides");

    // A drag from there is a marquee on the selected prim, which stays selected.
    reset();
    const GfVec2d from = f.ndc(GfVec3d(1.5, -0.5, 0)), to = f.ndc(GfVec3d(2.5, 1.5, 0));
    CHECK(!tool.mousePress(f.context(), from, Fixture::ray(from)).newSelection, "not before the release");
    tool.mouseMove(f.context(), to, Fixture::ray(to));
    CHECK(!tool.clickSelection() && f.stage->primvarElements().indices == list({2, 5}), "a marquee isn't a click");
    tool.mouseRelease();
}

USDCC_TEST(element_tools_paint_select) {
    Fixture f;
    const SdfPath grid("/Grid"), empty("/Empty");
    f.stages.setSelectedPaths(f.stage, {grid});
    f.stage->setPrimvarFocus("dirt");
    PaintTool tool(stageLookup(&f.stages));
    tool.setOption("falloff", std::string("constant"));
    tool.setOption("radius", 0.35);
    const auto press = [&](const GfVec3d& at, std::vector<SdfPath> selection) {
        const GfVec2d ndc = f.ndc(at);
        const ToolContext ctx = f.context(std::move(selection));
        const usdcc::tools::ToolResult result = tool.mousePress(ctx, ndc, Fixture::ray(ndc));
        tool.mouseRelease();
        return result;
    };
    const GfVec3d onGrid(1.95, 0.05, 0), nowhere(1, 2.5, 0);
    const VtFloatArray before = f.floats("dirt");

    usdcc::tools::ToolResult result = press(nowhere, {grid});
    CHECK(result.newSelection && result.newSelection->empty() && !result.startsEdit, "a click on nothing deselects");
    f.hit = empty;
    result = press(onGrid, {grid});
    CHECK(result.newSelection == std::vector<SdfPath>{empty} && !result.startsEdit, "another prim is selected, alone");
    f.hit = grid;
    result = press(onGrid, {empty});
    CHECK(result.newSelection == std::vector<SdfPath>{grid} && !result.startsEdit, "the one to paint is selected first");
    CHECK(f.floats("dirt") == before, "and nothing painted by any of them");
    result = press(onGrid, {empty, grid});
    CHECK(!result.newSelection && result.startsEdit && f.floats("dirt") != before, "a selected one is painted, the first or not");

    // Between two points that the brush is wide enough for, where Hydra finds nothing.
    UsdGeomPoints cloud = UsdGeomPoints::Define(f.usd, SdfPath("/Points"));
    cloud.CreatePointsAttr().Set(VtVec3fArray{GfVec3f(0.9f, 0.5f, 0), GfVec3f(1.1f, 0.5f, 0)});
    UsdGeomPrimvarsAPI(cloud).CreatePrimvar(TfToken("dirt"), SdfValueTypeNames->FloatArray, UsdGeomTokens->vertex).Set(VtFloatArray{0, 0});
    f.hit = SdfPath();
    result = press(GfVec3d(1.0, 0.5, 0), {cloud.GetPath()});
    CHECK(!result.newSelection && result.startsEdit, "points under the brush are painted");
    CHECK(press(nowhere, {cloud.GetPath()}).newSelection.has_value(), "away from them is nothing");
}

USDCC_TEST(element_tools_show) {
    Fixture f;
    SelectElementsTool tool(stageLookup(&f.stages));
    const auto shown = [&](const char* domain, std::vector<SdfPath> selection = {SdfPath("/Grid")}) {
        tool.setOption("domain", std::string(domain));
        return tool.buildGizmo(f.context(std::move(selection)));
    };
    // Before anything is picked: what there is to pick, each domain in a color of its own.
    const auto points = shown("points"), edges = shown("edges"), faces = shown("faces"), corners = shown("face corners");
    CHECK(points.points.size() == 6 && points.lines.empty(), "a dot at each point");
    CHECK(edges.lines.size() == 7 && edges.points.empty(), "each edge once");
    CHECK(faces.points.size() == 2 && faces.lines.size() == 7, "each face's middle and outline");
    CHECK(corners.points.size() == 8, "each corner");
    CHECK(points.points[0].color != edges.lines[0].color && points.points[0].color != faces.points[0].color &&
              points.points[0].color != corners.points[0].color && faces.points[0].color != corners.points[0].color,
          "in different colors");
    CHECK(shown("points", {}).points.empty() && shown("points", {SdfPath("/Empty")}).points.empty(), "nothing selected, nothing shown");

    // The picked ones are the overlay's to draw.
    f.stages.setSelectedPaths(f.stage, {SdfPath("/Grid")});
    f.stage->setPrimvarElements({SdfPath("/Grid"), "points", {0, 4}});
    CHECK(shown("points").points.size() == 4 && shown("edges").lines.size() == 7, "picked points left out, other domains whole");
    f.stage->setPrimvarElements({SdfPath("/Grid"), "faces", {1}});
    CHECK(shown("faces").points.size() == 1 && shown("faces").lines.size() == 3, "nor a picked face's outline");

    // The kept shape follows the points.
    UsdGeomMesh(f.usd->GetPrimAtPath(SdfPath("/Grid"))).GetPointsAttr().Set(VtVec3fArray{{0, 0, 1}, {1, 0, 0}, {2, 0, 0}, {0, 1, 0}, {1, 1, 0}, {2, 1, 0}});
    CHECK(GfIsClose(shown("points").points[0].at, GfVec3d(0, 0, 1), 1e-9), "a moved point is shown where it is");

    // Turned away from the camera: only through the surface.
    UsdGeomMesh(f.usd->GetPrimAtPath(SdfPath("/Grid"))).CreateOrientationAttr().Set(UsdGeomTokens->leftHanded);
    CHECK(shown("faces").points.empty(), "a face turned away isn't shown");
    tool.setOption("throughSurface", true);
    CHECK(shown("faces").points.size() == 1, "through the surface it is");
}

USDCC_TEST(element_tools_hover) {
    Fixture f;
    f.stages.setSelectedPaths(f.stage, {SdfPath("/Grid")});
    int picks = 0;
    usdcc::tools::ToolSet tools;
    addElementTools(tools, stageLookup(&f.stages));
    tools.setActive(usdcc::tools::kSelectElementsTool);
    tools.setActiveOption("domain", std::string("points"));
    const auto hover = [&](const GfVec3d& at, std::vector<SdfPath> selection = {SdfPath("/Grid")}) {
        ToolContext ctx = f.context(std::move(selection));
        ctx.pickPrim = [&picks](const GfVec2d&) {
            ++picks;
            return SdfPath();
        };
        const GfVec2d ndc = f.ndc(at);
        return tools.activeTool().mouseHover(ctx, ndc, Fixture::ray(ndc));
    };
    const auto hovered = [&]() -> const PrimvarElements& { return f.stage->primvarElementHover(); };
    const SdfPath grid("/Grid");

    CHECK(hover(GfVec3d(0.01, 0.01, 0)) && hovered() == (PrimvarElements{grid, "points", {0}}), "the point a click would pick");
    CHECK(!hover(GfVec3d(0.015, 0.01, 0)) && hover(GfVec3d(1.99, 0.99, 0)) && hovered().indices == list({5}), "draws again only for another");
    CHECK(picks == 0 && f.stage->primvarElements().empty(), "Hydra isn't asked, and nothing is picked");
    CHECK(tools.activeTool().buildGizmo(f.context()).points.size() == 5, "the overlay draws the hovered one");
    CHECK(hover(GfVec3d(1.5, 0.5, 0)) && hovered().empty(), "none from the middle of a face");
    hover(GfVec3d(0.01, 0.01, 0));
    CHECK(hover(GfVec3d(1, 2.5, 0)) && hovered().empty(), "none off the mesh");
    // A click there picks none either, and drops what was picked.
    f.hit = grid;
    click(tools.activeTool(), f, GfVec3d(0.01, 0.01, 0), f.context());
    CHECK(f.stage->primvarElements().indices == list({0}), "a click on a point");
    click(tools.activeTool(), f, GfVec3d(0.5, 0.5, 0), f.context());
    CHECK(f.stage->primvarElements().empty(), "a click on the surface between them");
    hover(GfVec3d(0.01, 0.01, 0));
    CHECK(tools.activeTool().mouseLeave() && hovered().empty(), "none once the cursor leaves");
    hover(GfVec3d(0.01, 0.01, 0));
    tools.setActiveOption("domain", std::string("faces"));
    CHECK(hovered().empty(), "none of the domain before");
    CHECK(hover(GfVec3d(1.5, 0.5, 0)) && hovered() == (PrimvarElements{grid, "faces", {1}}), "a face");
    f.hit = grid;
    click(tools.activeTool(), f, GfVec3d(1.5, 0.5, 0), f.context());
    CHECK(hovered().empty() && f.stage->primvarElements().indices == list({1}), "a click picks it, and it isn't hovered any more");
    hover(GfVec3d(0.5, 0.5, 0));
    tools.setActive(usdcc::tools::kSelectTool);
    CHECK(hovered().empty(), "none with another tool");
    tools.setActive(usdcc::tools::kSelectElementsTool);
    CHECK(!hover(GfVec3d(0.5, 0.5, 0), {}) && hovered().empty(), "none without a selection");
    // Another panel's hover isn't this tool's to clear.
    f.stage->setPrimvarElementHover({grid, "points", {2}});
    CHECK(!tools.activeTool().mouseLeave() && hovered().indices == list({2}), "the Values table's stays");
}

USDCC_TEST(element_tools_paint_numbers) {
    double numbers[3] = {0.0, 0.5, 1.0};
    PaintTool::paintNumbers(PaintTool::Mode::Set, 0.5, {1.0, 1.0, 1.0}, numbers, 3);
    CHECK(numbers[0] == 0.5 && numbers[1] == 0.75 && numbers[2] == 1.0, "Set goes half way at half weight");
    PaintTool::paintNumbers(PaintTool::Mode::Add, 0.5, {1.0, 0.0, -2.0}, numbers, 3);
    CHECK(numbers[0] == 1.0 && numbers[1] == 0.75 && numbers[2] == 0.0, "Add adds the weighted value");
    PaintTool::paintNumbers(PaintTool::Mode::Smooth, 1.0, {0.25, 0.25, 0.25}, numbers, 3);
    CHECK(numbers[0] == 0.25 && numbers[2] == 0.25, "Smooth at full weight is the mean");
}

USDCC_TEST(element_tools_paint) {
    Fixture f;
    f.stages.setSelectedPaths(f.stage, {SdfPath("/Grid")});
    f.hit = SdfPath("/Grid");
    PaintTool tool(stageLookup(&f.stages));
    tool.setOption("value", 1.0);
    tool.setOption("strength", 1.0);
    tool.setOption("falloff", std::string("constant"));
    tool.setOption("radius", 0.35);
    const ToolContext ctx = f.context();
    const GfVec2d at = f.ndc(GfVec3d(2.0, 0.0, 0));
    const GfVec2d nearCorner = f.ndc(GfVec3d(1.95, 0.05, 0));

    // Nothing to paint without a primvar in focus.
    usdcc::tools::ToolResult result = tool.mousePress(ctx, at, Fixture::ray(at));
    CHECK(result.handled && !result.startsEdit, "no stroke");
    CHECK(tool.readout().find("Pick a primvar") != std::string::npos, "and the HUD says why: %s", tool.readout().c_str());
    tool.mouseRelease();

    // A vertex float: the point under the brush becomes 1, the rest stay.
    f.stage->setPrimvarFocus("dirt");
    result = tool.mousePress(ctx, at, Fixture::ray(at));
    CHECK(result.startsEdit && f.floats("dirt")[2] == 0.0f, "a stroke starts, writing nothing yet");
    tool.mouseMove(ctx, nearCorner, Fixture::ray(nearCorner));
    CHECK(f.floats("dirt") == VtFloatArray({0, 0, 1, 0, 0, 0}), "point 2 painted");
    CHECK(tool.readout() == "Paint  dirt  Set  1 point", "the HUD: %s", tool.readout().c_str());
    tool.mouseRelease();

    // A click that doesn't move paints once, at half strength, Add.
    tool.setOption("mode", std::string("add"));
    tool.setOption("strength", 0.5);
    const GfVec2d left = f.ndc(GfVec3d(0.02, 0.02, 0));
    tool.mousePress(ctx, left, Fixture::ray(left));
    tool.mouseRelease();
    CHECK(f.floats("dirt") == VtFloatArray({0.5f, 0, 1, 0, 0, 0}), "point 0 gets half of 1 added");

    // Smooth: point 2 at 1 between neighbours at 0 comes down to their mean.
    tool.setOption("mode", std::string("smooth"));
    tool.setOption("strength", 1.0);
    tool.mousePress(ctx, nearCorner, Fixture::ray(nearCorner));
    tool.mouseRelease();
    CHECK(f.floats("dirt")[2] == 0.0f, "point 2 smoothed to its neighbours' mean, got %g", f.floats("dirt")[2]);

    // A uniform color: the face under the brush, with the tool's color.
    tool.setOption("mode", std::string("set"));
    tool.setOption("color", std::array<double, 3>{0.0, 1.0, 0.0});
    f.stage->setPrimvarFocus("tint");
    const GfVec2d middle = f.ndc(GfVec3d(1.5, 0.5, 0));
    tool.mousePress(ctx, middle, Fixture::ray(middle));
    tool.mouseRelease();
    VtVec3fArray tint;
    UsdGeomPrimvarsAPI(f.usd->GetPrimAtPath(SdfPath("/Grid"))).GetPrimvar(TfToken("tint")).Get(&tint);
    CHECK(tint.size() == 2 && tint[1] == GfVec3f(0, 1, 0) && tint[0] == GfVec3f(0, 0, 0), "face 1 is green");

    // FaceVarying: the corners near the brush on both faces.
    f.stage->setPrimvarFocus("seam");
    const GfVec2d shared = f.ndc(GfVec3d(1.0, 0.05, 0));
    tool.mousePress(ctx, shared, Fixture::ray(shared));
    tool.mouseRelease();
    const VtFloatArray seam = f.floats("seam");
    CHECK(seam.size() == 8 && seam[4] == 1.0f && seam[0] == 0.0f, "corner 4, point 1's in face 1, is painted");

    // Refused: time samples and constant primvars, with the reason in the HUD.
    f.stage->setPrimvarFocus("timed");
    result = tool.mousePress(ctx, at, Fixture::ray(at));
    CHECK(!result.startsEdit && !tool.readout().empty(), "time samples: %s", tool.readout().c_str());
    tool.mouseRelease();
    f.stage->setPrimvarFocus("whole");
    result = tool.mousePress(ctx, at, Fixture::ray(at));
    CHECK(!result.startsEdit && tool.readout().find("constant") != std::string::npos, "a constant one: %s", tool.readout().c_str());
    tool.mouseRelease();

    // The brush's outline follows the cursor over the surface and goes when it leaves.
    CHECK(tool.mouseHover(ctx, middle, Fixture::ray(middle)) && !tool.buildGizmo(ctx).lines.empty(), "an outline under the cursor");
    CHECK(tool.mouseLeave() && tool.buildGizmo(ctx).lines.empty(), "none once it leaves");
    // It's over the surface as it is now, not as it was before an edit.
    f.usd->GetPrimAtPath(SdfPath("/Grid")).GetAttribute(TfToken("points")).Set(VtVec3fArray(6, GfVec3f(50, 50, 0)));
    CHECK(!tool.mouseHover(ctx, middle, Fixture::ray(middle)) && tool.buildGizmo(ctx).lines.empty(), "none where the mesh was");
}

USDCC_TEST(element_tools_paint_radius) {
    Fixture f;
    PaintTool tool(stageLookup(&f.stages));
    const auto radius = [&tool]() {
        for (const usdcc::tools::ToolOption& option : tool.options()) {
            if (option.id == "radius") return option;
        }
        return usdcc::tools::ToolOption();
    };
    const auto value = [&radius]() { return std::get<double>(radius().value); };
    // The brush drawn: from its middle to the first point of its ring.
    const GfVec2d middle = f.ndc(GfVec3d(1.5, 0.5, 0));
    const auto drawn = [&](const ToolContext& ctx) {
        tool.mouseHover(ctx, middle, Fixture::ray(middle));
        const usdcc::tools::GizmoGeometry ring = tool.buildGizmo(ctx);
        return ring.lines.empty() ? 0.0 : (ring.lines.front().a - ring.lines.back().a).GetLength();
    };

    // A twentieth of the grid's 2 by 1, in the stage's units.
    const ToolContext ctx = f.context();
    CHECK(GfIsClose(drawn(ctx), 0.11, 1e-6) && GfIsClose(value(), 0.11, 1e-6), "fits the prim, got %g", value());
    CHECK(tool.takeOptionsChanged() && !tool.takeOptionsChanged(), "the options bar is told once");
    CHECK(radius().suffix == " units", "no unit authored: '%s'", radius().suffix.c_str());

    // As big from further away, where one in pixels covers more.
    ToolContext narrow = ctx;
    narrow.viewportPixels = GfVec2d(500.0, 500.0);
    tool.setOption("radius", 0.25);
    CHECK(GfIsClose(drawn(ctx), 0.25, 1e-6) && GfIsClose(drawn(narrow), 0.25, 1e-6), "the same in any view");
    tool.setOption("screenSpace", true);
    CHECK(tool.takeOptionsChanged() && radius().suffix == " px" && value() == 40.0, "in pixels");
    const double full = drawn(ctx);
    CHECK(full > 0.0 && GfIsClose(drawn(narrow), 2.0 * full, 1e-6), "twice as big at half the pixels");
    tool.setOption("radius", 10.0);
    tool.setOption("screenSpace", false);
    CHECK(value() == 0.25, "each keeps its own");
}

USDCC_TEST(element_tools_paint_radius_unit) {
    Fixture f;
    UsdGeomSetStageMetersPerUnit(f.usd, 0.01);
    UsdGeomPoints points = UsdGeomPoints::Define(f.usd, SdfPath("/Points"));
    points.CreatePointsAttr().Set(VtVec3fArray{GfVec3f(0, 0, 0), GfVec3f(2, 1, 0)});
    PaintTool tool(stageLookup(&f.stages));
    const auto suffix = [&tool]() {
        for (const usdcc::tools::ToolOption& option : tool.options()) {
            if (option.id == "radius") return option.suffix;
        }
        return std::string();
    };
    const GfVec2d middle = f.ndc(GfVec3d(1.5, 0.5, 0));
    tool.mouseHover(f.context(), middle, Fixture::ray(middle));
    CHECK(suffix() == " cm", "the stage's unit: '%s'", suffix().c_str());
    tool.mouseHover(f.context({SdfPath("/Points")}), middle, Fixture::ray(middle));
    CHECK(suffix() == " px", "points have no surface: '%s'", suffix().c_str());
}
