// The viewport's lights (docs/VIEWPORT_LIGHTS.md): what each UsdLux light is described as
// from its attributes, the lines built for it (a shape of its own size, or a symbol of one
// size on the screen), a click on those lines, the box Fit to View frames, and the cache
// that follows the stage. Runs in usdcc_tests.
#include "test_harness.h"

#include "usdcc/usd/light_gizmos.h"

#include <pxr/base/gf/frustum.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdLux/sphereLight.h>

#include <algorithm>
#include <cmath>
#include <string>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace usdcc::usd;

namespace {
// One light of each kind, and those that aren't drawn.
UsdStageRefPtr lightStage() {
    const SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    layer->ImportFromString(R"(#usda 1.0
(
    upAxis = "Z"
    metersPerUnit = 1
)
def DistantLight "Sun" {
    float inputs:angle = 10
}
def SphereLight "Bulb" {
    float inputs:radius = 2
    double3 xformOp:translate = (10, 0, 0)
    float3 xformOp:scale = (2, 2, 2)
    uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:scale"]
}
def SphereLight "Point" {
    bool treatAsPoint = 1
    float inputs:radius = 2
}
def DiskLight "Disk" {
    float inputs:radius = 3
}
def RectLight "Rect" {
    float inputs:width = 4
    float inputs:height = 2
    double3 xformOp:translate = (0, 5, 0)
    uniform token[] xformOpOrder = ["xformOp:translate"]
}
def CylinderLight "Tube" {
    float inputs:length = 6
    float inputs:radius = 0.5
}
def CylinderLight "Line" {
    bool treatAsLine = 1
    float inputs:length = 6
}
def DomeLight "Dome" {
    float guideRadius = 50
}
def DomeLight_1 "SceneDome" {
}
def DomeLight_1 "YDome" {
    uniform token poleAxis = "Y"
}
def PortalLight "Portal" {
    float inputs:width = 2
    float inputs:height = 1
}
def PluginLight "Plugin" {
}
def Mesh "MeshLight" (
    prepend apiSchemas = ["MeshLightAPI"]
) {
}
def SphereLight "Spot" (
    prepend apiSchemas = ["ShapingAPI"]
) {
    float inputs:shaping:cone:angle = 30
    float inputs:shaping:cone:softness = 0.5
}
def SphereLight "Wide" (
    prepend apiSchemas = ["ShapingAPI"]
) {
}
def SphereLight "Hidden" {
    token visibility = "invisible"
}
def SphereLight "Off" {
    float inputs:intensity = 0
}
def SphereLight "Warm" {
    color3f inputs:color = (0.5, 0.5, 0.5)
    bool inputs:enableColorTemperature = 1
    float inputs:colorTemperature = 2000
}
def SphereLight "Guide" {
    uniform token purpose = "guide"
}
def SphereLight "Inactive" (
    active = false
) {
}
class Xform "Proto" {
    def SphereLight "Inner" {
    }
}
def Xform "Instance" (
    instanceable = true
    references = </Proto>
) {
}
)");
    return UsdStage::Open(layer);
}

const LightDesc* find(const std::vector<LightDesc>& lights, const char* path) {
    const auto it = std::find_if(lights.begin(), lights.end(), [path](const LightDesc& light) { return light.path == SdfPath(path); });
    return it == lights.end() ? nullptr : &*it;
}

const LightGizmo* find(const std::vector<LightGizmo>& gizmos, const char* path) {
    const auto it = std::find_if(gizmos.begin(), gizmos.end(), [path](const LightGizmo& gizmo) { return gizmo.path == SdfPath(path); });
    return it == gizmos.end() ? nullptr : &*it;
}

// The farthest any of a gizmo's lines gets from `centre`.
double reach(const LightGizmo& gizmo, const GfVec3d& centre) {
    double farthest = 0.0;
    for (const auto& line : gizmo.geometry.lines) {
        farthest = std::max({farthest, (line.a - centre).GetLength(), (line.b - centre).GetLength()});
    }
    return farthest;
}

bool hasEnd(const LightGizmo& gizmo, const GfVec3d& point) {
    return std::any_of(gizmo.geometry.lines.begin(), gizmo.geometry.lines.end(),
                       [&point](const auto& line) { return GfIsClose(line.a, point, 1e-9) || GfIsClose(line.b, point, 1e-9); });
}

// A view from `distance` up the z axis, looking down it at the origin: 800 pixels square.
LightView viewFrom(double distance, bool orthographic = false) {
    GfFrustum frustum;
    frustum.SetPosition(GfVec3d(0, 0, distance));
    if (orthographic) {
        frustum.SetOrthographic(-10, 10, -10, 10, 0.1, 1000);
    } else {
        frustum.SetPerspective(45.0, 1.0, 0.1, 1000.0);
    }
    LightView view;
    view.viewMatrix = frustum.ComputeViewMatrix();
    view.projMatrix = frustum.ComputeProjectionMatrix();
    view.viewport = GfVec2d(800, 800);
    return view;
}

GfVec2d ndcOf(const LightView& view, const GfVec3d& point) {
    const GfVec4d clip = GfVec4d(point[0], point[1], point[2], 1.0) * (view.viewMatrix * view.projMatrix);
    return GfVec2d(clip[0] / clip[3], clip[1] / clip[3]);
}
}  // namespace

USDCC_TEST(viewport_lights_described) {
    const UsdStageRefPtr stage = lightStage();
    const std::vector<LightDesc> lights = collectLights(stage, UsdTimeCode::Default());
    const auto shape = [&lights](const char* path) {
        const LightDesc* light = find(lights, path);
        return light ? int(light->shape) : -1;
    };

    const LightDesc* sun = find(lights, "/Sun");
    CHECK(sun && sun->shape == LightShape::Distant && sun->angle == 10.0 && !sun->off && !sun->cone, "a distant light and its angle");
    const LightDesc* bulb = find(lights, "/Bulb");
    CHECK(bulb && bulb->shape == LightShape::Sphere && bulb->radius == 2.0 &&
              GfIsClose(bulb->toWorld.Transform(GfVec3d(1, 0, 0)), GfVec3d(12, 0, 0), 1e-9),
          "a sphere light: its radius in its own units, its transform with the scale");
    CHECK(shape("/Point") == int(LightShape::Point), "a sphere light treated as a point is one");
    const LightDesc* disk = find(lights, "/Disk");
    CHECK(disk && disk->shape == LightShape::Disk && disk->radius == 3.0, "a disk light");
    const LightDesc* rect = find(lights, "/Rect");
    CHECK(rect && rect->shape == LightShape::Rect && rect->width == 4.0 && rect->height == 2.0, "a rect light");
    const LightDesc* tube = find(lights, "/Tube");
    CHECK(tube && tube->shape == LightShape::Cylinder && tube->length == 6.0 && tube->radius == 0.5, "a cylinder light");
    const LightDesc* line = find(lights, "/Line");
    CHECK(line && line->shape == LightShape::Line && line->length == 6.0, "a cylinder light treated as a line is one");
    const LightDesc* dome = find(lights, "/Dome");
    CHECK(dome && dome->shape == LightShape::Dome && dome->guideRadius == 50.0 && dome->pole == GfVec3d(0, 1, 0),
          "a dome light: its pole is its y");
    const LightDesc* sceneDome = find(lights, "/SceneDome");
    const LightDesc* yDome = find(lights, "/YDome");
    CHECK(sceneDome && sceneDome->shape == LightShape::Dome && sceneDome->pole == GfVec3d(0, 0, 1),
          "the newer dome light: its pole is the stage's up axis");
    CHECK(yDome && yDome->pole == GfVec3d(0, 1, 0), "or the axis it names");
    const LightDesc* portal = find(lights, "/Portal");
    CHECK(portal && portal->shape == LightShape::Portal && portal->width == 2.0 && portal->height == 1.0, "a portal light");
    CHECK(shape("/Plugin") == int(LightShape::Point), "a light with no shape of its own is a point");
    CHECK(shape("/MeshLight") == -1, "a mesh light is its mesh: nothing drawn for it");

    const LightDesc* spot = find(lights, "/Spot");
    CHECK(spot && spot->cone && spot->cone->angle == 30.0 && spot->cone->softness == 0.5, "a spot's cone");
    const LightDesc* wide = find(lights, "/Wide");
    CHECK(wide && !wide->cone, "shaping that cuts nothing off has no cone");
    CHECK(bulb && !bulb->cone, "nor a light without shaping");

    CHECK(shape("/Hidden") == -1 && shape("/Inactive") == -1 && shape("/Guide") == -1, "not the invisible, the inactive, a guide");
    CHECK(find(collectLights(stage, UsdTimeCode::Default(), {UsdGeomTokens->default_, UsdGeomTokens->guide}), "/Guide"),
          "a guide where guides show");
    const LightDesc* off = find(lights, "/Off");
    CHECK(off && off->off, "a light with no intensity is off");
    const LightDesc* warm = find(lights, "/Warm");
    CHECK(warm && warm->color[0] == 1.0f && warm->color[1] < 0.8f && warm->color[2] < warm->color[1],
          "a color temperature colors it, and the brightest channel is 1: %f %f %f", warm ? warm->color[0] : 0,
          warm ? warm->color[1] : 0, warm ? warm->color[2] : 0);
    CHECK(shape("/Instance/Inner") == int(LightShape::Point) || shape("/Instance/Inner") == int(LightShape::Sphere),
          "a light inside an instance");
    CHECK(shape("/Proto/Inner") == -1, "not one in a class");

    const std::optional<LightDesc> one = describeLight(stage->GetPrimAtPath(SdfPath("/Rect")), UsdTimeCode::Default());
    CHECK(one && rect && *one == *rect, "one prim's light is the same");
    CHECK(!describeLight(stage->GetPrimAtPath(SdfPath("/Proto")), UsdTimeCode::Default()) && !describeLight(UsdPrim(), UsdTimeCode::Default()),
          "none for a prim that isn't a light");
}

USDCC_TEST(viewport_lights_gizmos) {
    const UsdStageRefPtr stage = lightStage();
    const std::vector<LightDesc> lights = collectLights(stage, UsdTimeCode::Default());
    LightView view = viewFrom(20);
    const std::vector<LightGizmo> gizmos = buildLightGizmos(lights, view);
    CHECK(gizmos.size() == lights.size(), "a gizmo for each light");

    // Shapes of their own size, in the world.
    const LightGizmo* rect = find(gizmos, "/Rect");
    CHECK(rect && hasEnd(*rect, GfVec3d(2, 6, 0)) && hasEnd(*rect, GfVec3d(-2, 4, 0)) && hasEnd(*rect, GfVec3d(0, 5, -2)),
          "a rect light: its corners, and an arrow down its -z");
    const LightGizmo* bulb = find(gizmos, "/Bulb");
    CHECK(bulb && GfIsClose(reach(*bulb, GfVec3d(10, 0, 0)), 4.0, 1e-9), "a sphere light: its radius times its scale");
    // Its outline: a ring of points on the sphere whose lines of sight touch it.
    const GfVec3d eye(0, 0, 20), middle(10, 0, 0);
    CHECK(bulb && bulb->geometry.lines.size() == 3 * 32 + 48 &&
              std::all_of(bulb->geometry.lines.end() - 48, bulb->geometry.lines.end(), [&](const auto& l) {
                  return GfIsClose((l.a - middle).GetLength(), 4.0, 1e-9) && std::abs(GfDot(l.a - middle, l.a - eye)) < 1e-9;
              }),
          "a sphere light: three circles and its outline from the eye");
    const LightGizmo* tube = find(gizmos, "/Tube");
    CHECK(tube && hasEnd(*tube, GfVec3d(3, 0.5, 0)) && hasEnd(*tube, GfVec3d(-3, 0, -0.5)), "a cylinder light: along its x");
    const LightGizmo* line = find(gizmos, "/Line");
    CHECK(line && line->geometry.lines.size() == 1 && hasEnd(*line, GfVec3d(3, 0, 0)), "a line light: one line");
    const LightGizmo* disk = find(gizmos, "/Disk");
    CHECK(disk && GfIsClose(reach(*disk, GfVec3d(0)), 3.0, 1e-9) && hasEnd(*disk, GfVec3d(0, 0, -3)), "a disk light");
    CHECK(rect && rect->geometry.triangles.empty() && rect->geometry.lines.front().color[3] == 1.0f, "lines only, opaque");

    // Symbols: the same size on the screen from anywhere.
    const LightGizmo* sun = find(gizmos, "/Sun");
    const double close = sun ? reach(*sun, GfVec3d(0)) : 0.0;
    const std::vector<LightGizmo> farGizmos = buildLightGizmos(lights, viewFrom(40));
    const LightGizmo* farSun = find(farGizmos, "/Sun");
    CHECK(sun && farSun && close > 0.0 && GfIsClose(reach(*farSun, GfVec3d(0)), close * 2.0, close * 1e-6),
          "a symbol is twice as large in the world from twice as far");
    CHECK(GfIsClose(view.worldPerPixel(GfVec3d(0)), 2.0 * 20.0 * std::tan(22.5 * M_PI / 180.0) / 800.0, 1e-9),
          "a pixel's size in the world, 20 away");
    const LightGizmo* farRect = find(farGizmos, "/Rect");
    CHECK(farRect && hasEnd(*farRect, GfVec3d(2, 6, 0)), "a shape with a size of its own stays as it is");
    const std::vector<LightGizmo> ortho20 = buildLightGizmos(lights, viewFrom(20, true));
    const std::vector<LightGizmo> ortho40 = buildLightGizmos(lights, viewFrom(40, true));
    // Orthographic, a sphere's outline is the circle across the view's direction.
    const LightGizmo* orthoBulb = find(ortho20, "/Bulb");
    CHECK(orthoBulb && std::all_of(orthoBulb->geometry.lines.end() - 48, orthoBulb->geometry.lines.end(), [&](const auto& l) {
              return std::abs(l.a[2]) < 1e-9 && GfIsClose((l.a - middle).GetLength(), 4.0, 1e-9);
          }),
          "orthographic: a sphere's outline faces the view");
    CHECK(find(ortho20, "/Sun") && find(ortho40, "/Sun") &&
              GfIsClose(reach(*find(ortho20, "/Sun"), GfVec3d(0)), reach(*find(ortho40, "/Sun"), GfVec3d(0)), 1e-9) &&
              GfIsClose(viewFrom(20, true).worldPerPixel(GfVec3d(3, 4, 5)), 20.0 / 800.0, 1e-9),
          "orthographic: the same from any distance");
    // The sun's rays part by its angle; the middle one runs straight down its -z.
    CHECK(sun && std::any_of(sun->geometry.lines.begin(), sun->geometry.lines.end(), [](const auto& l) {
              return GfIsClose(l.a, GfVec3d(0), 1e-9) && std::abs(l.b[0]) < 1e-9 && std::abs(l.b[1]) < 1e-9 && l.b[2] < 0;
          }) && std::any_of(sun->geometry.lines.begin(), sun->geometry.lines.end(), [](const auto& l) {
              const GfVec3d d = (l.b - l.a).GetNormalized();
              return d[2] < 0 && GfIsClose(std::acos(-d[2]) * 180.0 / M_PI, 5.0, 1e-6);
          }),
          "a distant light: a ray along -z, and rays 5 degrees off it");
    const LightGizmo* dome = find(gizmos, "/Dome");
    const LightGizmo* sceneDome = find(gizmos, "/SceneDome");
    const double size = view.symbolPixels * view.worldPerPixel(GfVec3d(0));
    CHECK(dome && hasEnd(*dome, GfVec3d(0, size, 0)) && sceneDome && hasEnd(*sceneDome, GfVec3d(0, 0, size)),
          "a dome light: a tick out along its pole");
    CHECK(dome && std::all_of(dome->geometry.lines.begin(), dome->geometry.lines.end(),
                              [](const auto& l) { return l.a[1] > -1e-9 && l.b[1] > -1e-9; }) &&
              sceneDome && std::all_of(sceneDome->geometry.lines.begin(), sceneDome->geometry.lines.end(),
                                       [](const auto& l) { return l.a[2] > -1e-9 && l.b[2] > -1e-9; }),
          "half a dome: nothing below its rim");

    // A spot's cone: 30 degrees off -z.
    const LightGizmo* spot = find(gizmos, "/Spot");
    const LightGizmo* wide = find(gizmos, "/Wide");
    CHECK(spot && wide && spot->geometry.lines.size() > wide->geometry.lines.size() &&
              std::any_of(spot->geometry.lines.begin(), spot->geometry.lines.end(), [](const auto& l) {
                  if (!GfIsClose(l.a, GfVec3d(0), 1e-9)) return false;
                  const GfVec3d d = l.b.GetNormalized();
                  return GfIsClose(std::acos(-d[2]) * 180.0 / M_PI, 30.0, 1e-6);
              }),
          "a spot's cone, at its angle");

    // Off: fainter. Selected: the selection's color, a prim above it counts.
    const LightGizmo* off = find(gizmos, "/Off");
    CHECK(off && off->geometry.lines.front().color[3] < 1.0f && !off->selected, "a light that's off is fainter");
    view.selection = {SdfPath("/Rect"), SdfPath("/Instance"), SdfPath("/Dome")};
    view.selectionColor = GfVec4f(0.1f, 0.2f, 0.3f, 1.0f);
    const std::vector<LightGizmo> selected = buildLightGizmos(lights, view);
    const LightGizmo* selectedRect = find(selected, "/Rect");
    CHECK(selectedRect && selectedRect->selected && selectedRect->geometry.lines.front().color == view.selectionColor,
          "a selected light in the selection's color");
    CHECK(find(selected, "/Instance/Inner") && find(selected, "/Instance/Inner")->selected, "a light under a selected prim");
    CHECK(find(selected, "/Bulb") && !find(selected, "/Bulb")->selected, "not the others");
    const LightGizmo* selectedDome = find(selected, "/Dome");
    CHECK(dome && selectedDome && selectedDome->geometry.lines.size() > dome->geometry.lines.size() &&
              GfIsClose(reach(*selectedDome, GfVec3d(0)), 50.0, 1e-9) &&
              std::all_of(selectedDome->geometry.lines.begin(), selectedDome->geometry.lines.end(),
                          [](const auto& l) { return l.a[1] > -1e-9 && l.b[1] > -1e-9; }),
          "a selected dome shows its guide radius, as half a dome too");

    // On a light background the lines are dark.
    view.selection.clear();
    view.background = GfVec3f(0.95f);
    const std::vector<LightGizmo> onLight = buildLightGizmos(lights, view);
    CHECK(find(onLight, "/Bulb") && find(onLight, "/Bulb")->geometry.lines.front().color[0] < 0.6f,
          "a white light's lines on a light background are darker");
}

USDCC_TEST(viewport_lights_pick) {
    const SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    layer->ImportFromString(R"(#usda 1.0
def RectLight "Far" {
    float inputs:width = 4
    float inputs:height = 4
}
def RectLight "Near" {
    float inputs:width = 2
    float inputs:height = 2
    double3 xformOp:translate = (0, 0, 5)
    uniform token[] xformOpOrder = ["xformOp:translate"]
}
)");
    const UsdStageRefPtr stage = UsdStage::Open(layer);
    for (const bool orthographic : {false, true}) {
        const LightView view = viewFrom(20, orthographic);
        const std::vector<LightGizmo> gizmos = buildLightGizmos(collectLights(stage, UsdTimeCode::Default()), view);
        const char* kind = orthographic ? "orthographic" : "perspective";

        // Not `near` and `far`: Windows' headers define both as macros.
        const std::optional<LightHit> back = pickLight(gizmos, view, ndcOf(view, GfVec3d(2, 1, 0)), 5.0);
        CHECK(back && back->path == SdfPath("/Far") && GfIsClose(back->depth, 20.0, 1e-6), "%s: on the far light's edge, 20 away", kind);
        const std::optional<LightHit> front = pickLight(gizmos, view, ndcOf(view, GfVec3d(1, 0.5, 5)), 5.0);
        CHECK(front && front->path == SdfPath("/Near") && GfIsClose(front->depth, 15.0, 1e-6), "%s: on the near light's edge, 15 away", kind);
        // Their diagonals cross in the middle of the view: the nearer one is hit.
        const std::optional<LightHit> both = pickLight(gizmos, view, ndcOf(view, GfVec3d(0.5, 0.5, 0)), 5.0);
        CHECK(both && both->path == SdfPath("/Near"), "%s: of two under the cursor, the nearer", kind);
        CHECK(!pickLight(gizmos, view, ndcOf(view, GfVec3d(1.5, 0.4, 0)), 2.0), "%s: between the lines, nothing", kind);
        const GfVec2d beside = ndcOf(view, GfVec3d(2, 1, 0)) + GfVec2d(8.0 / 400.0, 0);  // 8 pixels to the right
        CHECK(!pickLight(gizmos, view, beside, 5.0) && pickLight(gizmos, view, beside, 10.0), "%s: within the tolerance only", kind);
    }
    // Behind the eye: not hit.
    const LightView inFront = viewFrom(-20);  // looks down -z from z = -20: both lights are behind it
    CHECK(!pickLight(buildLightGizmos(collectLights(stage, UsdTimeCode::Default()), inFront), inFront, GfVec2d(0, 0), 50.0),
          "lights behind the eye aren't hit");
}

USDCC_TEST(viewport_lights_bounds) {
    const UsdStageRefPtr stage = lightStage();
    const UsdTimeCode time = UsdTimeCode::Default();
    const std::optional<GfRange3d> rect = lightBounds(stage, {SdfPath("/Rect")}, time);
    CHECK(rect && GfIsClose(rect->GetMin(), GfVec3d(-2, 4, 0), 1e-9) && GfIsClose(rect->GetMax(), GfVec3d(2, 6, 0), 1e-9),
          "a rect light's own box");
    const std::optional<GfRange3d> bulb = lightBounds(stage, {SdfPath("/Bulb")}, time);
    CHECK(bulb && GfIsClose(bulb->GetMin(), GfVec3d(6, -4, -4), 1e-9) && GfIsClose(bulb->GetMax(), GfVec3d(14, 4, 4), 1e-9),
          "a sphere light's, with its scale");
    const std::optional<GfRange3d> sun = lightBounds(stage, {SdfPath("/Sun")}, time);
    CHECK(sun && GfIsClose(sun->GetMin(), GfVec3d(-0.5), 1e-9) && GfIsClose(sun->GetMax(), GfVec3d(0.5), 1e-9),
          "a symbol: half a metre each way");
    const std::optional<GfRange3d> inner = lightBounds(stage, {SdfPath("/Instance")}, time);
    CHECK(inner && !inner->IsEmpty(), "the lights under a prim");
    const std::optional<GfRange3d> two = lightBounds(stage, {SdfPath("/Rect"), SdfPath("/Bulb")}, time);
    CHECK(two && GfIsClose(two->GetMin(), GfVec3d(-2, -4, -4), 1e-9) && GfIsClose(two->GetMax(), GfVec3d(14, 6, 4), 1e-9), "of several");
    CHECK(!lightBounds(stage, {SdfPath("/MeshLight"), SdfPath("/Hidden"), SdfPath("/Gone")}, time) && !lightBounds(stage, {}, time) &&
              !lightBounds(nullptr, {SdfPath("/Rect")}, time),
          "none without a light that's drawn");
}

USDCC_TEST(viewport_lights_cache) {
    const UsdStageRefPtr stage = lightStage();
    LightGizmos cache;
    const UsdTimeCode time = UsdTimeCode::Default();
    const size_t count = cache.lights(stage, time).size();
    CHECK(count == collectLights(stage, time).size() && count > 10, "the stage's lights");

    // An attribute: read again.
    UsdLuxSphereLight bulb(stage->GetPrimAtPath(SdfPath("/Bulb")));
    bulb.GetRadiusAttr().Set(7.0f);
    const LightDesc* edited = find(cache.lights(stage, time), "/Bulb");
    CHECK(edited && edited->radius == 7.0, "an edited attribute");

    // A time: read again, and back.
    bulb.GetRadiusAttr().Set(1.0f, UsdTimeCode(1));
    bulb.GetRadiusAttr().Set(3.0f, UsdTimeCode(3));
    const LightDesc* at2 = find(cache.lights(stage, UsdTimeCode(2)), "/Bulb");
    CHECK(at2 && at2->radius == 2.0, "at another time");
    const LightDesc* at3 = find(cache.lights(stage, UsdTimeCode(3)), "/Bulb");
    CHECK(at3 && at3->radius == 3.0, "and another");

    // Prims come and go, and are hidden.
    UsdLuxSphereLight::Define(stage, SdfPath("/New"));
    CHECK(cache.lights(stage, time).size() == count + 1 && find(cache.lights(stage, time), "/New"), "a new light");
    UsdGeomImageable(stage->GetPrimAtPath(SdfPath("/New"))).MakeInvisible();
    CHECK(cache.lights(stage, time).size() == count, "hidden: not drawn");
    stage->RemovePrim(SdfPath("/New"));
    stage->RemovePrim(SdfPath("/Rect"));
    CHECK(cache.lights(stage, time).size() == count - 1 && !find(cache.lights(stage, time), "/Rect"), "a light removed");
    CHECK(cache.lights(stage, time, {UsdGeomTokens->default_, UsdGeomTokens->guide}).size() == count,
          "other purposes: the guide light too");

    // Another stage, and none.
    const UsdStageRefPtr other = UsdStage::CreateInMemory();
    UsdLuxSphereLight::Define(other, SdfPath("/Only"));
    CHECK(cache.lights(other, time).size() == 1, "another stage's lights");
    CHECK(cache.lights(nullptr, time).empty(), "none without a stage");
}
