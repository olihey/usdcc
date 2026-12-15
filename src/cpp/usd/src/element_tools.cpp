#include "usdcc/usd/element_tools.h"

#include "usdcc/tools/tool_set.h"
#include "usdcc/usd/primvar_info.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_hud.h"

#include <pxr/base/gf/math.h>
#include <pxr/base/gf/range3d.h>
#include <pxr/base/gf/vec4d.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/curves.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/pointBased.h>
#include <pxr/usd/usdGeom/pointInstancer.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/xformable.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace usdcc::usd {

using namespace PXR_NS;
using usdcc::tools::GizmoGeometry;
using usdcc::tools::OptionValue;
using usdcc::tools::ToolContext;
using usdcc::tools::ToolOption;
using usdcc::tools::ToolResult;

namespace {

// How far a press moves, in UI pixels, before it's a marquee rather than a click.
constexpr double kMarqueeStart = 4.0;
// How near the cursor an element is picked and lit up, in UI pixels: a little more than its dot's
// radius.
constexpr double kPickTolerance = 5.0;
constexpr double kPi = 3.14159265358979323846;
const GfVec4f kMarqueeColor(0.9f, 0.9f, 0.9f, 0.9f);
// What there is to pick, a color for each domain: the picked elements are orange and the hovered
// one light blue (viewport_overlays.cpp).
const GfVec4f kPointsColor(0.95f, 0.35f, 0.85f, 1.0f);
const GfVec4f kEdgesColor(0.35f, 0.9f, 0.4f, 1.0f);
const GfVec4f kFacesColor(0.35f, 0.5f, 1.0f, 1.0f);
const GfVec4f kCornersColor(0.95f, 0.95f, 0.35f, 1.0f);
constexpr float kFaceOutlineAlpha = 0.35f;
// Dots, in UI pixels: smaller than the picked elements'.
constexpr float kShownPointSize = 6.0f;
constexpr float kShownMarkSize = 4.0f;
const GfVec4f kBrushColor(1.0f, 1.0f, 1.0f, 0.85f);
const GfVec4f kBrushInnerColor(1.0f, 1.0f, 1.0f, 0.35f);

double pixelDistance(const ToolContext& ctx, const GfVec2d& a, const GfVec2d& b) {
    return GfVec2d((a[0] - b[0]) * 0.5 * ctx.viewportPixels[0], (a[1] - b[1]) * 0.5 * ctx.viewportPixels[1]).GetLength();
}

// A point at normalized device coordinates, half way into the view's depth.
GfVec3d unproject(const ToolContext& ctx, const GfVec2d& ndc) {
    const GfMatrix4d toWorld = (ctx.viewMatrix * ctx.projMatrix).GetInverse();
    const GfVec4d world = GfVec4d(ndc[0], ndc[1], 0.0, 1.0) * toWorld;
    return world[3] != 0.0 ? GfVec3d(world[0], world[1], world[2]) / world[3] : GfVec3d(world[0], world[1], world[2]);
}

bool isSelected(const ToolContext& ctx, const SdfPath& path) {
    return std::find(ctx.selection.begin(), ctx.selection.end(), path) != ctx.selection.end();
}

std::string plural(std::size_t count, const std::string& domain) {
    // "face corners" and the rest are plural already: one is the singular.
    std::string one = domain;
    if (count == 1 && !one.empty() && one.back() == 's') one.pop_back();
    return std::to_string(count) + " " + one;
}

const std::vector<ToolOption::Choice> kDomainChoices = {
    {"auto", "Auto"},
    {kPointsDomain, "Points"},
    {kEdgesDomain, "Edges"},
    {kFacesDomain, "Faces"},
    {kCornersDomain, "Corners"},
};

}  // namespace

// --- Shared -----------------------------------------------------------------------------------

StageLookup stageLookup(const StageManager* manager) {
    return [manager](const UsdStageRefPtr& usdStage) -> StageRefPtr {
        if (!manager || !usdStage) return nullptr;
        for (const StageRefPtr& stage : manager->stages()) {
            if (stage && stage->usdStage() == usdStage) return stage;
        }
        return nullptr;
    };
}

void addElementTools(usdcc::tools::ToolSet& tools, StageLookup lookup) {
    tools.addBuiltInTool(usdcc::tools::kSelectElementsTool, "Select Elements", "tool-elements", std::make_unique<SelectElementsTool>(lookup));
    tools.addBuiltInTool(usdcc::tools::kPaintTool, "Paint", "tool-paint", std::make_unique<PaintTool>(std::move(lookup)));
}

ElementView elementView(const ToolContext& ctx) {
    ElementView view;
    view.view = ctx.viewMatrix;
    view.projection = ctx.projMatrix;
    view.pixels = ctx.viewportPixels;
    return view;
}

std::string pickDomain(const ElementShape& shape, const std::string& choice, const UsdPrim& prim, const std::string& focus) {
    const std::vector<std::string> domains = shape.domains();
    if (std::find(domains.begin(), domains.end(), choice) != domains.end()) return choice;
    if (!focus.empty() && prim) {
        if (const UsdGeomPrimvar primvar = UsdGeomPrimvarsAPI(prim).FindPrimvarWithInheritance(TfToken(focus))) {
            const std::string domain = domainOfInterpolation(shape, primvar.GetInterpolation());
            if (!domain.empty()) return domain;
        }
    }
    return domains.front();
}

PrimvarElements combineElements(const PrimvarElements& before, const PrimvarElements& picked, bool shift, bool control) {
    const bool same = before.prim == picked.prim && before.domain == picked.domain;
    if (!shift && !control) return picked;
    std::vector<std::size_t> result = same ? before.indices : std::vector<std::size_t>();
    std::sort(result.begin(), result.end());
    for (const std::size_t index : picked.indices) {
        const auto at = std::lower_bound(result.begin(), result.end(), index);
        const bool there = at != result.end() && *at == index;
        if (shift && control) {
            if (there) {
                result.erase(at);
            } else {
                result.insert(at, index);
            }
        } else if (shift) {
            if (!there) result.insert(at, index);
        } else if (there) {
            result.erase(at);
        }
    }
    return {picked.prim, picked.domain, std::move(result)};
}

// --- What there is to pick --------------------------------------------------------------------

bool showElements(GizmoGeometry& geometry, const ElementShape& shape, const std::string& domain, const ElementView& view,
                  const std::vector<std::size_t>& picked, bool throughSurface) {
    const bool dots = domain == kPointsDomain || domain == kInstancesDomain || domain == kCornersDomain;
    // An edge or a face reaches into the view from a middle outside it.
    const double reach = dots ? 1.0 : 4.0;
    const std::vector<std::size_t> shown = elementsInRect(shape, domain, view, GfVec2d(-reach), GfVec2d(reach), throughSurface);
    if (shown.size() > kMaxShownElements) return false;
    const auto isPicked = [&picked](std::size_t element) { return std::binary_search(picked.begin(), picked.end(), element); };
    const auto edgeLine = [&](std::size_t edge, const GfVec4f& color) {
        const auto& [a, b] = shape.edges[edge];
        geometry.lines.push_back({shape.points[std::size_t(a)], shape.points[std::size_t(b)], color});
    };

    if (domain == kFacesDomain) {
        // Each edge once, and none of a picked face's: its own outline is there.
        std::vector<bool> done(shape.edges.size(), false);
        const auto eachEdge = [&](std::size_t face, const auto& use) {
            for (int i = 0; i < shape.faceCounts[face]; ++i) use(shape.cornerEdges[shape.faceStarts[face] + std::size_t(i)]);
        };
        for (const std::size_t face : picked) {
            if (face < shape.faceCounts.size() && shape.faceValid[face]) eachEdge(face, [&](std::size_t edge) { done[edge] = true; });
        }
        const GfVec4f outline(kFacesColor[0], kFacesColor[1], kFacesColor[2], kFaceOutlineAlpha);
        for (const std::size_t face : shown) {
            if (isPicked(face)) continue;
            eachEdge(face, [&](std::size_t edge) {
                if (!done[edge]) edgeLine(edge, outline);
                done[edge] = true;
            });
            if (const std::optional<GfVec3d> middle = shape.centre(domain, face)) geometry.points.push_back({*middle, kFacesColor, kShownMarkSize});
        }
        return true;
    }
    for (const std::size_t element : shown) {
        if (isPicked(element)) continue;
        if (domain == kEdgesDomain) {
            edgeLine(element, kEdgesColor);
        } else if (domain == kCurvesDomain) {
            const std::size_t start = shape.curveStarts[element];
            for (std::size_t i = 1; i < std::size_t(shape.curveCounts[element]); ++i) {
                geometry.lines.push_back({shape.points[start + i - 1], shape.points[start + i], kEdgesColor});
            }
        } else if (const std::optional<GfVec3d> at = shape.centre(domain, element)) {
            const bool corner = domain == kCornersDomain;
            geometry.points.push_back({*at, corner ? kCornersColor : kPointsColor, corner ? kShownMarkSize : kShownPointSize});
        }
    }
    return true;
}

ElementShapeCache::Source ElementShapeCache::sourceOf(const UsdPrim& prim, UsdTimeCode time) {
    Source source;
    source.prim = prim;
    if (const UsdGeomPointInstancer instancer{prim}) {
        instancer.GetPositionsAttr().Get(&source.points, time);
    } else if (const UsdGeomPointBased pointBased{prim}) {
        pointBased.GetPointsAttr().Get(&source.points, time);
    }
    if (const UsdGeomMesh mesh{prim}) {
        mesh.GetFaceVertexCountsAttr().Get(&source.counts, time);
        mesh.GetFaceVertexIndicesAttr().Get(&source.indices, time);
        mesh.GetOrientationAttr().Get(&source.orientation);
    } else if (const UsdGeomCurves curves{prim}) {
        curves.GetCurveVertexCountsAttr().Get(&source.counts, time);
    }
    if (const UsdGeomXformable xformable{prim}) source.toWorld = xformable.ComputeLocalToWorldTransform(time);
    return source;
}

std::vector<const ElementShape*> ElementShapeCache::shapes(const std::vector<UsdPrim>& prims, UsdTimeCode time) {
    std::vector<std::unique_ptr<Entry>> entries;
    std::vector<const ElementShape*> result;
    for (const UsdPrim& prim : prims) {
        Source source = sourceOf(prim, time);
        if (source.points.empty()) continue;
        const auto kept = std::find_if(m_entries.begin(), m_entries.end(), [&](const auto& entry) { return entry && entry->source == source; });
        if (kept != m_entries.end()) {
            entries.push_back(std::move(*kept));
        } else {
            entries.push_back(std::make_unique<Entry>(Entry{std::move(source), elementShape(prim, time)}));
        }
        if (const std::optional<ElementShape>& shape = entries.back()->shape) result.push_back(&*shape);
    }
    m_entries = std::move(entries);
    return result;
}

namespace {
std::vector<UsdPrim> selectedPrims(const ToolContext& ctx) {
    std::vector<UsdPrim> prims;
    for (const SdfPath& path : ctx.selection) {
        if (const UsdPrim prim = ctx.stage->GetPrimAtPath(path)) prims.push_back(prim);
    }
    return prims;
}

// The mesh the ray meets first, or null.
const ElementShape* frontMesh(const std::vector<const ElementShape*>& shapes, const GfRay& ray) {
    const ElementShape* front = nullptr;
    double nearest = std::numeric_limits<double>::max();
    for (const ElementShape* shape : shapes) {
        const std::optional<SurfaceHit> hit = shape->isMesh() ? hitSurface(*shape, ray) : std::nullopt;
        if (hit && hit->distance < nearest) {
            nearest = hit->distance;
            front = shape;
        }
    }
    return front;
}
}  // namespace

// --- Select Elements --------------------------------------------------------------------------

SelectElementsTool::SelectElementsTool(StageLookup lookup) : m_lookup(std::move(lookup)) {}

std::vector<ToolOption> SelectElementsTool::options() const {
    return {
        ToolOption::choice("domain", "Pick", m_domain, kDomainChoices),
        ToolOption::toggle("throughSurface", "Through Surface", m_throughSurface),
    };
}

void SelectElementsTool::setOption(const std::string& id, const OptionValue& value) {
    if (id == "domain" && std::holds_alternative<std::string>(value)) {
        m_domain = std::get<std::string>(value);
        mouseLeave();  // what's hovered is of the other domain
    }
    if (id == "throughSurface" && std::holds_alternative<bool>(value)) m_throughSurface = std::get<bool>(value);
}

ToolResult SelectElementsTool::mousePress(const ToolContext& ctx, const GfVec2d& ndcPos, const GfRay& ray) {
    ToolResult result;
    result.handled = true;
    mouseLeave();  // the pick shows instead
    m_pressed = true;
    m_pressNdc = ndcPos;
    m_marqueeTo.reset();
    m_click.reset();
    m_shift = ctx.shift;
    m_control = ctx.control;
    m_shape.reset();
    m_count = 0;
    const StageRefPtr stage = m_lookup ? m_lookup(ctx.stage) : nullptr;
    if (!stage || !ctx.stage) return result;
    m_before = stage->primvarElements();

    const SdfPath hit = ctx.pickPrim ? ctx.pickPrim(ndcPos) : SdfPath();
    const bool plain = !m_shift && !m_control;
    SdfPath target = isSelected(ctx, hit) ? hit : SdfPath();
    if (target.IsEmpty()) {
        // An element lit up just off a selected prim's outline is picked too, but not one that
        // another prim hides.
        const SdfPath beside = elementUnder(ctx, *stage, ndcPos, ray).prim;
        const std::optional<ElementShape> shape = beside.IsEmpty() ? std::nullopt : elementShape(ctx.stage->GetPrimAtPath(beside), ctx.time);
        if (shape && (hit.IsEmpty() || (shape->isMesh() && !hitSurface(*shape, ray)))) target = beside;
    }
    if (!target.IsEmpty()) {
        const UsdPrim prim = ctx.stage->GetPrimAtPath(target);
        if (std::optional<ElementShape> shape = prim ? elementShape(prim, ctx.time) : std::nullopt) {
            m_shapeDomain = pickDomain(*shape, m_domain, prim, stage->primvarFocus());
            PrimvarElements picked{target, m_shapeDomain, {}};
            if (const auto element = pickElement(*shape, m_shapeDomain, elementView(ctx), ndcPos, ray, kPickTolerance * ctx.uiPixel)) {
                picked.indices.push_back(*element);
            }
            const PrimvarElements combined = combineElements(m_before, picked, m_shift, m_control);
            m_count = combined.indices.size();
            stage->setPrimvarElements(combined);
            m_shape = std::move(shape);
            return result;
        }
    } else if (plain) {
        m_click = hit.IsEmpty() ? std::vector<SdfPath>() : std::vector<SdfPath>{hit};
    } else if (m_shift && !hit.IsEmpty()) {
        m_click = ctx.selection;
        m_click->push_back(hit);
    }
    // Not on a selected prim's elements: a marquee from here picks on the selection's first prim
    // with some.
    if (plain) stage->setPrimvarElements({});
    for (const UsdPrim& prim : selectedPrims(ctx)) {
        if (std::optional<ElementShape> selected = elementShape(prim, ctx.time)) {
            m_shapeDomain = pickDomain(*selected, m_domain, prim, stage->primvarFocus());
            m_shape = std::move(selected);
            break;
        }
    }
    return result;
}

std::optional<std::vector<SdfPath>> SelectElementsTool::clickSelection() const { return m_marqueeTo ? std::nullopt : m_click; }

ToolResult SelectElementsTool::mouseMove(const ToolContext& ctx, const GfVec2d& ndcPos, const GfRay&) {
    ToolResult result;
    result.handled = true;
    if (!m_pressed || !m_shape) return result;
    if (!m_marqueeTo && pixelDistance(ctx, ndcPos, m_pressNdc) < kMarqueeStart * ctx.uiPixel) return result;
    m_marqueeTo = ndcPos;
    const StageRefPtr stage = m_lookup ? m_lookup(ctx.stage) : nullptr;
    if (!stage) return result;
    const GfVec2d low(std::min(ndcPos[0], m_pressNdc[0]), std::min(ndcPos[1], m_pressNdc[1]));
    const GfVec2d high(std::max(ndcPos[0], m_pressNdc[0]), std::max(ndcPos[1], m_pressNdc[1]));
    const PrimvarElements inside{m_shape->prim, m_shapeDomain, elementsInRect(*m_shape, m_shapeDomain, elementView(ctx), low, high, m_throughSurface)};
    const PrimvarElements combined = combineElements(m_before, inside, m_shift, m_control);
    m_count = combined.indices.size();
    stage->setPrimvarElements(combined);
    return result;
}

void SelectElementsTool::mouseRelease() {
    m_pressed = false;
    m_marqueeTo.reset();
    m_click.reset();
    m_shape.reset();
}

PrimvarElements SelectElementsTool::elementUnder(const ToolContext& ctx, const Stage& stage, const GfVec2d& ndc, const GfRay& ray) const {
    const std::vector<const ElementShape*> shapes = m_shown.shapes(selectedPrims(ctx), ctx.time);
    // Which of several meshes is in front: one alone needs no look.
    const ElementShape* front = shapes.size() > 1 ? frontMesh(shapes, ray) : nullptr;
    for (const ElementShape* shape : shapes) {
        if (front && shape != front) continue;
        const std::string domain = pickDomain(*shape, m_domain, ctx.stage->GetPrimAtPath(shape->prim), stage.primvarFocus());
        if (const auto element = pickElement(*shape, domain, elementView(ctx), ndc, ray, kPickTolerance * ctx.uiPixel)) return {shape->prim, domain, {*element}};
    }
    return {};
}

bool SelectElementsTool::mouseHover(const ToolContext& ctx, const GfVec2d& ndcPos, const GfRay& ray) {
    const StageRefPtr stage = m_lookup ? m_lookup(ctx.stage) : nullptr;
    if (!stage || !ctx.stage) return mouseLeave();
    PrimvarElements under = elementUnder(ctx, *stage, ndcPos, ray);
    if (under.empty()) return mouseLeave();
    if (m_hoverStage.lock() != stage) mouseLeave();
    const bool changed = under != stage->primvarElementHover();
    m_hoverStage = stage;
    m_hover = under;
    stage->setPrimvarElementHover(std::move(under));
    return changed;
}

bool SelectElementsTool::mouseLeave() {
    const StageRefPtr stage = m_hoverStage.lock();
    const bool ours = stage && !m_hover.empty() && stage->primvarElementHover() == m_hover;
    m_hoverStage.reset();
    m_hover = {};
    if (ours) stage->setPrimvarElementHover({});
    return ours;
}

GizmoGeometry SelectElementsTool::buildGizmo(const ToolContext& ctx) const {
    GizmoGeometry geometry;
    // The selected prims' elements, so it's plain what a click can pick.
    m_tooMany.clear();
    if (const StageRefPtr stage = m_lookup ? m_lookup(ctx.stage) : nullptr; stage && ctx.stage) {
        for (const ElementShape* shape : m_shown.shapes(selectedPrims(ctx), ctx.time)) {
            const std::string domain = pickDomain(*shape, m_domain, ctx.stage->GetPrimAtPath(shape->prim), stage->primvarFocus());
            std::vector<std::size_t> drawn;  // by the overlay
            for (const PrimvarElements* elements : {&stage->primvarElements(), &stage->primvarElementHover()}) {
                if (elements->prim == shape->prim && elements->domain == domain) {
                    drawn.insert(drawn.end(), elements->indices.begin(), elements->indices.end());
                }
            }
            std::sort(drawn.begin(), drawn.end());
            if (!showElements(geometry, *shape, domain, elementView(ctx), drawn, m_throughSurface)) {
                m_tooMany = domain;
            }
        }
    }
    if (!m_marqueeTo) return geometry;
    const GfVec2d& a = m_pressNdc;
    const GfVec2d& b = *m_marqueeTo;
    const GfVec3d corners[4] = {unproject(ctx, a), unproject(ctx, GfVec2d(b[0], a[1])), unproject(ctx, b), unproject(ctx, GfVec2d(a[0], b[1]))};
    for (int i = 0; i < 4; ++i) geometry.lines.push_back({corners[i], corners[(i + 1) % 4], kMarqueeColor});
    return geometry;
}

std::string SelectElementsTool::readout() const {
    if (!m_pressed && !m_tooMany.empty()) return "Select Elements  Too many " + m_tooMany + " to show: zoom in";
    if (!m_pressed || m_shapeDomain.empty()) return {};
    return "Select Elements  " + plural(m_count, m_shapeDomain);
}

// --- Paint ------------------------------------------------------------------------------------

namespace {
// A brush a twentieth of the prim's size across its bounds, to two digits: 1 for one with none.
double fittingRadius(const ElementShape& shape) {
    GfRange3d bounds;
    for (const GfVec3d& point : shape.points) bounds.UnionWith(point);
    const double radius = bounds.IsEmpty() ? 0.0 : bounds.GetSize().GetLength() * 0.05;
    if (!(radius > 0.0) || !std::isfinite(radius)) return 1.0;
    const double digit = std::pow(10.0, std::floor(std::log10(radius)) - 1.0);
    return std::round(radius / digit) * digit;
}

// What a length in the stage's units is in, as a suffix: " cm", or " units" for a stage that
// doesn't say or has a unit with no name.
std::string unitSuffix(const UsdStageRefPtr& stage) {
    if (stage && UsdGeomStageHasAuthoredMetersPerUnit(stage)) {
        const QString unit = formatMetersPerUnit(UsdGeomGetStageMetersPerUnit(stage));
        if (unit.startsWith(QLatin1String("1 "))) return unit.mid(1).toStdString();
    }
    return " units";
}

// The radius in stage units as an option: steps and decimals for its size.
ToolOption worldRadius(double radius, const std::string& unit) {
    const int magnitude = static_cast<int>(std::floor(std::log10(radius)));
    const int decimals = std::clamp(2 - magnitude, 2, 8);
    return ToolOption::number("radius", "Radius", radius, std::pow(10.0, -decimals), 1e9, 5.0 * std::pow(10.0, magnitude - 1), decimals, unit);
}
}  // namespace

PaintTool::PaintTool(StageLookup lookup) : m_lookup(std::move(lookup)) {}

std::vector<ToolOption> PaintTool::options() const {
    const auto modeId = [this]() -> std::string {
        switch (m_mode) {
            case Mode::Set: return "set";
            case Mode::Add: return "add";
            case Mode::Smooth: return "smooth";
        }
        return "set";
    };
    const auto falloffId = [this]() -> std::string {
        switch (m_falloff) {
            case BrushFalloff::Smooth: return "smooth";
            case BrushFalloff::Linear: return "linear";
            case BrushFalloff::Constant: return "constant";
        }
        return "smooth";
    };
    return {
        ToolOption::choice("mode", "Mode", modeId(), {{"set", "Set"}, {"add", "Add"}, {"smooth", "Smooth"}}),
        ToolOption::number("value", "Value", m_value, -1e9, 1e9, 0.1, 3),
        ToolOption::color("color", "Color", m_color),
        radiusInPixels() ? ToolOption::number("radius", "Radius", m_pixelRadius, 1.0, 1000.0, 5.0, 0, " px") : worldRadius(m_radius, m_unit),
        ToolOption::toggle("screenSpace", "Screen Space", m_screenSpace),
        ToolOption::number("strength", "Strength", m_strength, 0.01, 1.0, 0.05, 2),
        ToolOption::choice("falloff", "Falloff", falloffId(), {{"smooth", "Smooth"}, {"linear", "Linear"}, {"constant", "Constant"}}),
        ToolOption::toggle("throughSurface", "Through Surface", m_throughSurface),
    };
}

void PaintTool::setOption(const std::string& id, const OptionValue& value) {
    if (const auto* text = std::get_if<std::string>(&value)) {
        if (id == "mode") m_mode = *text == "add" ? Mode::Add : *text == "smooth" ? Mode::Smooth
                                                                                  : Mode::Set;
        if (id == "falloff") m_falloff = *text == "linear" ? BrushFalloff::Linear : *text == "constant" ? BrushFalloff::Constant
                                                                                                        : BrushFalloff::Smooth;
    } else if (const auto* number = std::get_if<double>(&value)) {
        if (id == "value") m_value = *number;
        if (id == "radius" && radiusInPixels()) {
            m_pixelRadius = std::clamp(*number, 1.0, 1000.0);
        } else if (id == "radius") {
            m_radius = std::clamp(*number, 1e-8, 1e9);
            m_radiusSet = true;
        }
        if (id == "strength") m_strength = std::clamp(*number, 0.01, 1.0);
    } else if (const auto* on = std::get_if<bool>(&value)) {
        if (id == "throughSurface") m_throughSurface = *on;
        if (id == "screenSpace") {
            m_screenSpace = *on;
            m_optionsChanged = true;  // the radius is the other one
        }
    } else if (const auto* rgb = std::get_if<std::array<double, 3>>(&value)) {
        if (id == "color") m_color = *rgb;
    }
}

void PaintTool::paintNumbers(Mode mode, double weight, const std::vector<double>& target, double* numbers, std::size_t count) {
    for (std::size_t i = 0; i < count && i < target.size(); ++i) {
        if (mode == Mode::Add) {
            numbers[i] += target[i] * weight;
        } else {
            numbers[i] += (target[i] - numbers[i]) * weight;
        }
    }
}

const ElementShape* PaintTool::shapeFor(const ToolContext& ctx, const GfRay& ray, const SdfPath& hit) {
    if (!ctx.stage) return nullptr;
    const std::vector<const ElementShape*> shapes = m_shapes.shapes(selectedPrims(ctx), ctx.time);
    const ElementShape* shape = nullptr;
    if (!hit.IsEmpty()) {
        const auto at = std::find_if(shapes.begin(), shapes.end(), [&hit](const ElementShape* each) { return each->prim == hit; });
        if (at != shapes.end()) shape = *at;
    } else if (!shapes.empty()) {
        shape = shapes.size() > 1 ? frontMesh(shapes, ray) : nullptr;
        if (!shape) shape = shapes.front();
    }
    if (!shape) return nullptr;
    if (const UsdPrim prim = ctx.stage->GetPrimAtPath(shape->prim); prim != m_target) setTarget(prim, *shape);
    return shape;
}

bool PaintTool::reaches(const ToolContext& ctx, const ElementShape& shape, const GfVec2d& ndc, const GfRay& ray) const {
    if (shape.isMesh()) return hitSurface(shape, ray).has_value();
    const ElementView view = elementView(ctx);
    return std::any_of(shape.points.begin(), shape.points.end(), [&](const GfVec3d& point) {
        const std::optional<GfVec2d> at = view.project(point);
        return at && pixelDistance(ctx, *at, ndc) <= m_pixelRadius;
    });
}

void PaintTool::setTarget(const UsdPrim& prim, const ElementShape& shape) {
    m_target = prim;
    m_hasSurface = shape.isMesh();
    m_unit = unitSuffix(prim.GetStage());
    if (!m_radiusSet) m_radius = fittingRadius(shape);
    m_optionsChanged = true;
}

bool PaintTool::takeOptionsChanged() { return std::exchange(m_optionsChanged, false); }

std::optional<PaintTool::Cursor> PaintTool::cursorAt(const ToolContext& ctx, const ElementShape& shape, const GfRay& ray) const {
    const std::optional<SurfaceHit> hit = hitSurface(shape, ray);
    if (!hit) return std::nullopt;
    const double perUnit = elementView(ctx).pixelsPerUnit(hit->point);
    if (perUnit <= 0.0) return std::nullopt;
    // The face's normal: its first three points'.
    const std::size_t start = shape.faceStarts[hit->face];
    const GfVec3d& a = shape.points[std::size_t(shape.faceIndices[start])];
    const GfVec3d& b = shape.points[std::size_t(shape.faceIndices[start + 1])];
    const GfVec3d& c = shape.points[std::size_t(shape.faceIndices[start + 2])];
    GfVec3d normal = GfCross(b - a, c - a);
    if (normal.GetLength() < 1e-12) normal = -ray.GetDirection();
    const double radius = m_screenSpace ? m_pixelRadius / perUnit : m_radius;
    return Cursor{hit->point, normal.GetNormalized(), radius, radius * perUnit};
}

std::vector<std::pair<std::size_t, double>> PaintTool::covered(const ToolContext& ctx, const GfVec2d& ndc, const GfRay& ray) const {
    if (!m_stroke) return {};
    const Stroke& stroke = *m_stroke;
    const ElementView view = elementView(ctx);
    if (stroke.shape.isMesh()) {
        const std::optional<Cursor> cursor = cursorAt(ctx, stroke.shape, ray);
        if (!cursor) return {};
        return brushElements(stroke.shape, stroke.domain, view, cursor->centre, cursor->radius, m_falloff, m_throughSurface);
    }
    // Points and curves have no surface: the brush is a circle on screen.
    std::vector<std::pair<std::size_t, double>> result;
    const std::size_t count = stroke.shape.count(stroke.domain);
    for (std::size_t element = 0; element < count; ++element) {
        const std::optional<GfVec3d> centre = stroke.shape.centre(stroke.domain, element);
        const std::optional<GfVec2d> at = centre ? view.project(*centre) : std::nullopt;
        if (!at) continue;
        const double weight = brushFalloff(m_falloff, pixelDistance(ctx, *at, ndc), m_pixelRadius);
        if (weight > 0.0) result.emplace_back(element, weight);
    }
    return result;
}

std::vector<double> PaintTool::targetFor(std::size_t row) const {
    if (!m_stroke) return {};
    const PrimvarRowNumbers& rows = m_stroke->rows;
    const std::size_t per = rows.perRow;
    if (m_mode == Mode::Smooth) {
        std::vector<double> mean(per, 0.0);
        const std::vector<std::size_t>& around = m_stroke->neighbours[row];
        if (around.empty()) return std::vector<double>(rows.numbers.begin() + std::ptrdiff_t(row * per), rows.numbers.begin() + std::ptrdiff_t((row + 1) * per));
        for (const std::size_t other : around) {
            for (std::size_t i = 0; i < per; ++i) mean[i] += rows.numbers[other * per + i];
        }
        for (double& each : mean) each /= double(around.size());
        return mean;
    }
    // A color for three or four numbers (a fourth, alpha, is left), the value for each otherwise.
    if (per == 3 || per == 4) {
        std::vector<double> target(m_color.begin(), m_color.end());
        if (per == 4) target.push_back(m_mode == Mode::Add ? 0.0 : rows.numbers[row * per + 3]);
        return target;
    }
    return std::vector<double>(per, m_value);
}

void PaintTool::dab(const ToolContext& ctx, const GfVec2d& ndc, const GfRay& ray) {
    if (!m_stroke) return;
    Stroke& stroke = *m_stroke;
    stroke.last = ndc;
    const std::vector<std::pair<std::size_t, double>> under = covered(ctx, ndc, ray);
    if (under.empty()) return;
    // Smooth reads the numbers as they were before this dab, so the order doesn't matter.
    std::vector<std::vector<double>> targets;
    targets.reserve(under.size());
    for (const auto& [row, weight] : under) targets.push_back(targetFor(row));
    std::vector<std::size_t> rows;
    std::vector<double> numbers;
    rows.reserve(under.size());
    numbers.reserve(under.size() * stroke.rows.perRow);
    for (std::size_t i = 0; i < under.size(); ++i) {
        const std::size_t row = under[i].first;
        double* values = stroke.rows.numbers.data() + row * stroke.rows.perRow;
        paintNumbers(m_mode, under[i].second * m_strength, targets[i], values, stroke.rows.perRow);
        rows.push_back(row);
        numbers.insert(numbers.end(), values, values + stroke.rows.perRow);
    }
    const PrimvarEdit edit = setPrimvarRows(stroke.prim, stroke.primvar, rows, numbers);
    if (!edit) {
        m_message = edit.error;
        m_stroke.reset();
        return;
    }
    ++stroke.dabs;
    stroke.touched = std::max(stroke.touched, rows.size());
}

ToolResult PaintTool::mousePress(const ToolContext& ctx, const GfVec2d& ndcPos, const GfRay& ray) {
    ToolResult result;
    result.handled = true;  // a click that paints nothing still doesn't orbit
    m_stroke.reset();
    m_message.clear();
    const StageRefPtr stage = m_lookup ? m_lookup(ctx.stage) : nullptr;
    const SdfPath hit = ctx.pickPrim ? ctx.pickPrim(ndcPos) : SdfPath();
    const ElementShape* shape = stage && (hit.IsEmpty() || isSelected(ctx, hit)) ? shapeFor(ctx, ray, hit) : nullptr;
    // Hydra finds nothing between points that the brush is wide enough for.
    if (shape && hit.IsEmpty() && !reaches(ctx, *shape, ndcPos, ray)) shape = nullptr;
    if (stage && !shape && !isSelected(ctx, hit) && !(hit.IsEmpty() && ctx.selection.empty())) {
        // Not on a selected prim: this click selects what it's on, or nothing, and paints nothing.
        stage->setPrimvarElements({});
        m_cursor.reset();
        result.newSelection = hit.IsEmpty() ? std::vector<SdfPath>() : std::vector<SdfPath>{hit};
        return result;
    }
    if (!shape) {
        m_message = "Select a mesh, points or curves to paint on.";
        return result;
    }
    const std::string primvar = stage->primvarFocus();
    if (primvar.empty()) {
        m_message = "Pick a primvar to paint in the Primvars panel.";
        return result;
    }
    const UsdPrim prim = ctx.stage->GetPrimAtPath(shape->prim);
    const UsdGeomPrimvar found = UsdGeomPrimvarsAPI(prim).GetPrimvar(TfToken(primvar));
    if (!found.HasAuthoredValue()) {
        m_message = prim.GetName().GetString() + " has no " + primvar + " of its own to paint.";
        return result;
    }
    const std::string domain = domainOfInterpolation(*shape, found.GetInterpolation());
    if (domain.empty()) {
        m_message = primvar + " is " + found.GetInterpolation().GetString() + ": there are no elements to paint.";
        return result;
    }
    std::string why;
    std::optional<PrimvarRowNumbers> rows = primvarRowNumbers(prim, primvar, &why);
    if (!rows) {
        m_message = why;
        return result;
    }
    if (rows->rows != shape->count(domain)) {
        m_message = primvar + " has " + std::to_string(rows->rows) + " elements for " + plural(shape->count(domain), domain) + ".";
        return result;
    }
    Stroke stroke{prim, primvar, *shape, domain, std::move(*rows), {}, ndcPos, 0, 0};
    if (m_mode == Mode::Smooth) stroke.neighbours = elementNeighbours(stroke.shape, domain);
    m_stroke = std::move(stroke);
    result.startsEdit = true;
    // The dab itself is in mouseMove(): a press must not edit before the undo step opens.
    m_stroke->last = GfVec2d(1e9, 1e9);
    m_press = Press{ctx, ndcPos, ray};
    m_cursor = cursorAt(ctx, m_stroke->shape, ray);
    return result;
}

ToolResult PaintTool::mouseMove(const ToolContext& ctx, const GfVec2d& ndcPos, const GfRay& ray) {
    ToolResult result;
    result.handled = true;
    if (!m_stroke) {
        mouseHover(ctx, ndcPos, ray);
        return result;
    }
    m_cursor = m_stroke->shape.isMesh() ? cursorAt(ctx, m_stroke->shape, ray) : std::nullopt;
    const double radius = m_cursor ? m_cursor->pixels : m_pixelRadius;
    // Dabs a quarter of the brush apart, so a slow drag doesn't pile them up.
    if (pixelDistance(ctx, ndcPos, m_stroke->last) < std::max(1.0, radius * 0.25)) return result;
    dab(ctx, ndcPos, ray);
    return result;
}

void PaintTool::mouseRelease() {
    // A click that didn't move paints once where it was, inside the stroke's undo step still.
    if (m_stroke && m_stroke->dabs == 0 && m_press) dab(m_press->ctx, m_press->ndc, m_press->ray);
    m_press.reset();
    m_stroke.reset();
    m_message.clear();
}

bool PaintTool::mouseHover(const ToolContext& ctx, const GfVec2d&, const GfRay& ray) {
    const bool had = m_cursor.has_value();
    const ElementShape* shape = shapeFor(ctx, ray);
    m_cursor = shape && shape->isMesh() ? cursorAt(ctx, *shape, ray) : std::nullopt;
    return had || m_cursor.has_value();
}

bool PaintTool::mouseLeave() {
    const bool had = m_cursor.has_value();
    m_cursor.reset();
    return had;
}

GizmoGeometry PaintTool::buildGizmo(const ToolContext&) const {
    GizmoGeometry geometry;
    if (!m_cursor) return geometry;
    // Two directions across the face's plane.
    const GfVec3d& n = m_cursor->normal;
    const GfVec3d other = std::abs(n[0]) < 0.9 ? GfVec3d(1, 0, 0) : GfVec3d(0, 1, 0);
    const GfVec3d u = GfCross(n, other).GetNormalized();
    const GfVec3d v = GfCross(n, u);
    constexpr int kSegments = 48;
    const auto ring = [&](double radius, const GfVec4f& color) {
        for (int i = 0; i < kSegments; ++i) {
            const double a0 = 2.0 * kPi * i / kSegments, a1 = 2.0 * kPi * (i + 1) / kSegments;
            geometry.lines.push_back({m_cursor->centre + (u * std::cos(a0) + v * std::sin(a0)) * radius,
                                      m_cursor->centre + (u * std::cos(a1) + v * std::sin(a1)) * radius, color});
        }
    };
    ring(m_cursor->radius, kBrushColor);
    // Where the falloff is half: an inner ring for Smooth and Linear.
    if (m_falloff != BrushFalloff::Constant) ring(m_cursor->radius * 0.5, kBrushInnerColor);
    geometry.lines.push_back({m_cursor->centre, m_cursor->centre + n * m_cursor->radius * 0.25, kBrushColor});
    return geometry;
}

std::string PaintTool::readout() const {
    if (!m_message.empty()) return "Paint  " + m_message;
    if (!m_stroke) return {};
    std::string what;
    switch (m_mode) {
        case Mode::Set: what = "Set"; break;
        case Mode::Add: what = "Add"; break;
        case Mode::Smooth: what = "Smooth"; break;
    }
    return "Paint  " + m_stroke->primvar + "  " + what + "  " + plural(m_stroke->touched, m_stroke->domain);
}

}  // namespace usdcc::usd
