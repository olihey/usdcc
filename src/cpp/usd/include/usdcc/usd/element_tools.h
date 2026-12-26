#pragma once

// The viewport tools that work on a prim's elements (docs/done/PRIMVAR_VIEWER.md §21, §22): Select
// Elements picks points, edges, faces or face corners into the stage's primvar elements, by a click
// or a marquee; Paint brushes values onto the primvar in focus. Both pick on the CPU through
// element_picking.h, so they work with every renderer.

#include "usdcc/core/export.h"

#include "usdcc/tools/tool.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/usd/element_picking.h"
#include "usdcc/usd/primvar_edit.h"
#include "usdcc/usd/stage.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/types.h>
#include <pxr/usd/usd/prim.h>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd {

class StageManager;

// The app's Stage of a USD stage, for its primvar focus and elements; null for none.
using StageLookup = std::function<StageRefPtr(const PXR_NS::UsdStageRefPtr&)>;
USDCC_USD_UI_API StageLookup stageLookup(const StageManager* manager);

// Adds Select Elements and Paint to the tool rail, after the transform tools.
USDCC_USD_UI_API void addElementTools(usdcc::tools::ToolSet& tools, StageLookup lookup);

// What the viewport passes to a tool as the camera's view, for element_picking.h.
USDCC_USD_UI_API ElementView elementView(const usdcc::tools::ToolContext& ctx);

// The domain an element tool picks on `prim`: `choice` ("points", "edges", "faces", "face
// corners") where the prim has it, else the one the primvar in focus is over, else the prim's
// first (points, or an instancer's instances).
USDCC_USD_UI_API std::string pickDomain(const ElementShape& shape, const std::string& choice, const PXR_NS::UsdPrim& prim,
                                        const std::string& focus);

// Picked elements and new ones together as a click's modifier keys say, as SelectTool does prims:
// none replaces, Shift adds, Ctrl removes, both toggle. `before` counts only on the same prim and
// domain.
USDCC_USD_UI_API PrimvarElements combineElements(const PrimvarElements& before, const PrimvarElements& picked, bool shift,
                                                 bool control);

// The most elements of a prim shown at once as what there is to pick.
inline constexpr std::size_t kMaxShownElements = 50000;
// Adds what there is to pick to `geometry`: the elements of `domain` in the view, in the domain's
// own color, which is neither the picked elements' nor the hovered one's. Points, corners and
// instances are dots, edges and curves their lines, faces a dot in the middle and a faint outline.
// Those in `picked` (sorted: the picked and the hovered) are left out: the Primvar Elements overlay
// draws them. Unless
// `throughSurface`, only what a marquee would pick, on faces that face the camera. False, adding
// nothing, for more than `kMaxShownElements` of them.
USDCC_USD_UI_API bool showElements(usdcc::tools::GizmoGeometry& geometry, const ElementShape& shape, const std::string& domain,
                                   const ElementView& view, const std::vector<std::size_t>& picked, bool throughSurface);

// The shapes of a few prims kept between frames: one is made again only when the prim's points,
// topology or place changed.
class ElementShapeCache {
public:
    // Not copied: an exported tool holding one would otherwise have MSVC write a copy of the
    // entries, which are unique.
    ElementShapeCache() = default;
    ElementShapeCache(const ElementShapeCache&) = delete;
    ElementShapeCache& operator=(const ElementShapeCache&) = delete;
    ElementShapeCache(ElementShapeCache&&) = default;
    ElementShapeCache& operator=(ElementShapeCache&&) = default;

    // The shapes of those of `prims` that have elements, in their order; the others' are dropped.
    std::vector<const ElementShape*> shapes(const std::vector<PXR_NS::UsdPrim>& prims, PXR_NS::UsdTimeCode time);

private:
    // What a shape is made from. Arrays a stage hands out share their data, so comparing
    // unchanged ones is quick.
    struct Source {
        PXR_NS::UsdPrim prim;
        PXR_NS::VtVec3fArray points;
        PXR_NS::VtIntArray counts;
        PXR_NS::VtIntArray indices;
        PXR_NS::TfToken orientation;
        PXR_NS::GfMatrix4d toWorld{1.0};
        bool operator==(const Source&) const = default;
    };
    struct Entry {
        Source source;
        std::optional<ElementShape> shape;
    };
    static Source sourceOf(const PXR_NS::UsdPrim& prim, PXR_NS::UsdTimeCode time);
    std::vector<std::unique_ptr<Entry>> m_entries;
};

class USDCC_USD_UI_API SelectElementsTool : public usdcc::tools::Tool {
public:
    explicit SelectElementsTool(StageLookup lookup);

    std::string name() const override { return "Select Elements"; }
    std::vector<usdcc::tools::ToolOption> options() const override;
    void setOption(const std::string& id, const usdcc::tools::OptionValue& value) override;
    usdcc::tools::GizmoGeometry buildGizmo(const usdcc::tools::ToolContext& ctx) const override;
    usdcc::tools::ToolResult mousePress(const usdcc::tools::ToolContext& ctx, const PXR_NS::GfVec2d& ndcPos,
                                        const PXR_NS::GfRay& ray) override;
    usdcc::tools::ToolResult mouseMove(const usdcc::tools::ToolContext& ctx, const PXR_NS::GfVec2d& ndcPos,
                                       const PXR_NS::GfRay& ray) override;
    void mouseRelease() override;
    std::optional<std::vector<PXR_NS::SdfPath>> clickSelection() const override;
    bool mouseHover(const usdcc::tools::ToolContext& ctx, const PXR_NS::GfVec2d& ndcPos, const PXR_NS::GfRay& ray) override;
    bool mouseLeave() override;
    std::string readout() const override;

private:
    // The element of the selected prims a click at `ndc` would pick, without asking Hydra what's
    // there: on the mesh the ray meets first, else the first prim with one near the cursor.
    PrimvarElements elementUnder(const usdcc::tools::ToolContext& ctx, const Stage& stage, const PXR_NS::GfVec2d& ndc,
                                 const PXR_NS::GfRay& ray) const;

    StageLookup m_lookup;
    std::string m_domain = "auto";
    bool m_throughSurface = false;

    // The press under way: the elements before it, and the prim a marquee picks on.
    PrimvarElements m_before;
    std::optional<ElementShape> m_shape;
    std::string m_shapeDomain;
    bool m_shift = false;
    bool m_control = false;
    bool m_pressed = false;
    PXR_NS::GfVec2d m_pressNdc{0.0, 0.0};
    std::optional<PXR_NS::GfVec2d> m_marqueeTo;  // set once the drag is a marquee
    // What's selected if the press turns out a click: it wasn't on a selected prim.
    std::optional<std::vector<PXR_NS::SdfPath>> m_click;
    std::size_t m_count = 0;

    // The stage's hovered element as this tool set it, to take back only its own.
    std::weak_ptr<Stage> m_hoverStage;
    PrimvarElements m_hover;

    // The selected prims' shapes, for drawing and hovering, and the domain with too many elements
    // in view to show.
    mutable ElementShapeCache m_shown;
    mutable std::string m_tooMany;
};

class USDCC_USD_UI_API PaintTool : public usdcc::tools::Tool {
public:
    explicit PaintTool(StageLookup lookup);

    std::string name() const override { return "Paint"; }
    std::vector<usdcc::tools::ToolOption> options() const override;
    void setOption(const std::string& id, const usdcc::tools::OptionValue& value) override;
    usdcc::tools::GizmoGeometry buildGizmo(const usdcc::tools::ToolContext& ctx) const override;
    usdcc::tools::ToolResult mousePress(const usdcc::tools::ToolContext& ctx, const PXR_NS::GfVec2d& ndcPos,
                                        const PXR_NS::GfRay& ray) override;
    usdcc::tools::ToolResult mouseMove(const usdcc::tools::ToolContext& ctx, const PXR_NS::GfVec2d& ndcPos,
                                       const PXR_NS::GfRay& ray) override;
    void mouseRelease() override;
    bool mouseHover(const usdcc::tools::ToolContext& ctx, const PXR_NS::GfVec2d& ndcPos, const PXR_NS::GfRay& ray) override;
    bool mouseLeave() override;
    bool takeOptionsChanged() override;
    std::string readout() const override;

    enum class Mode {
        Set,     // towards the value or color
        Add,     // the value or color added, a dab at a time
        Smooth,  // towards the neighbours' mean
    };

    // What one dab does to an element's numbers, `weight` in (0, 1]: `target` for Set and Add,
    // the neighbours' mean for Smooth. Its size is the element's.
    static void paintNumbers(Mode mode, double weight, const std::vector<double>& target, double* numbers, std::size_t count);

private:
    struct Stroke {
        PXR_NS::UsdPrim prim;
        std::string primvar;
        ElementShape shape;
        std::string domain;
        PrimvarRowNumbers rows;
        std::vector<std::vector<std::size_t>> neighbours;  // Smooth's
        PXR_NS::GfVec2d last{0.0, 0.0};
        std::size_t dabs = 0;
        std::size_t touched = 0;
    };
    // Where the brush is drawn: on the surface, across the face's plane.
    struct Cursor {
        PXR_NS::GfVec3d centre;
        PXR_NS::GfVec3d normal;
        double radius = 0.0;  // in the world, as everything the brush covers is
        double pixels = 0.0;  // on screen
    };

    // The selected prim to paint on, with its shape: the one at `hit`, or with none given the mesh
    // the ray meets first, else the first with elements.
    const ElementShape* shapeFor(const usdcc::tools::ToolContext& ctx, const PXR_NS::GfRay& ray, const PXR_NS::SdfPath& hit = {});
    // Whether the brush at `ndc` is over the shape: on a mesh's surface, or with a point or a
    // curve in its circle.
    bool reaches(const usdcc::tools::ToolContext& ctx, const ElementShape& shape, const PXR_NS::GfVec2d& ndc, const PXR_NS::GfRay& ray) const;
    // Another prim to paint on: the radius fits it until the user sets one.
    void setTarget(const PXR_NS::UsdPrim& prim, const ElementShape& shape);
    bool radiusInPixels() const { return m_screenSpace || !m_hasSurface; }
    std::optional<Cursor> cursorAt(const usdcc::tools::ToolContext& ctx, const ElementShape& shape, const PXR_NS::GfRay& ray) const;
    // The elements under the brush at `ndc`, each with its weight before strength.
    std::vector<std::pair<std::size_t, double>> covered(const usdcc::tools::ToolContext& ctx, const PXR_NS::GfVec2d& ndc,
                                                        const PXR_NS::GfRay& ray) const;
    void dab(const usdcc::tools::ToolContext& ctx, const PXR_NS::GfVec2d& ndc, const PXR_NS::GfRay& ray);
    std::vector<double> targetFor(std::size_t row) const;

    StageLookup m_lookup;
    Mode m_mode = Mode::Set;
    double m_value = 1.0;
    std::array<double, 3> m_color{1.0, 0.0, 0.0};
    // In stage units, unless m_screenSpace is on or there's no surface: then m_pixelRadius.
    double m_radius = 1.0;
    bool m_radiusSet = false;  // by the user: no longer from the prim's size
    double m_pixelRadius = 40.0;
    bool m_screenSpace = false;
    double m_strength = 0.5;
    BrushFalloff m_falloff = BrushFalloff::Smooth;
    bool m_throughSurface = false;

    // The press that began the stroke, for a click that never moves.
    struct Press {
        usdcc::tools::ToolContext ctx;
        PXR_NS::GfVec2d ndc;
        PXR_NS::GfRay ray;
    };
    std::optional<Press> m_press;
    std::optional<Stroke> m_stroke;
    std::string m_message;  // why a stroke didn't start or stopped
    ElementShapeCache m_shapes;
    // The prim m_radius, m_unit and m_hasSurface are for.
    PXR_NS::UsdPrim m_target;
    std::string m_unit = " units";
    bool m_hasSurface = true;
    bool m_optionsChanged = false;
    std::optional<Cursor> m_cursor;
};

}  // namespace usdcc::usd
