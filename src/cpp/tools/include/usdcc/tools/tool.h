#pragma once

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/ray.h>
#include <pxr/base/gf/vec2d.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>
#include <pxr/usd/usd/timeCode.h>

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace usdcc::tools {

// The value of one tool option: a bool (Toggle), a double (Number), the id
// of the selected entry (Choice), or red, green and blue from 0 to 1 (Color).
using OptionValue = std::variant<bool, double, std::string, std::array<double, 3>>;

// A user-adjustable setting a Tool exposes (e.g. "Snap", "Space"). Pure data —
// the tool describes what it offers and the UI (the viewport's options bar)
// decides how to show it, so tools stay free of any Qt types, like the rest of
// usdcc_tools. Build instances with the choice()/toggle()/number() helpers.
struct ToolOption {
    enum class Type {
        Choice,  // pick one of `choices` — shown as a segmented control
        Toggle,  // on/off — a checkbox
        Number,  // a double within [min, max] — a spin box
        Color,   // red, green and blue: a swatch that opens a color picker
    };
    struct Choice {
        std::string id;
        std::string label;
    };

    Type type = Type::Toggle;
    std::string id;     // stable key handed back to Tool::setOption()
    std::string label;  // shown beside the control; may be empty
    OptionValue value;  // current value; for Choice, the selected choice's id

    std::vector<Choice> choices;  // Choice only

    // Number only.
    double min = 0.0;
    double max = 1.0;
    double step = 0.1;
    int decimals = 2;
    std::string suffix;

    // Id of a Toggle option that must be on for this one to be usable; empty
    // means always usable. The UI greys this option out otherwise.
    std::string enabledBy;

    static ToolOption choice(std::string id, std::string label, std::string selectedId,
                             std::vector<Choice> choices) {
        ToolOption o;
        o.type = Type::Choice;
        o.id = std::move(id);
        o.label = std::move(label);
        o.value = std::move(selectedId);
        o.choices = std::move(choices);
        return o;
    }
    static ToolOption toggle(std::string id, std::string label, bool on) {
        ToolOption o;
        o.type = Type::Toggle;
        o.id = std::move(id);
        o.label = std::move(label);
        o.value = on;
        return o;
    }
    static ToolOption number(std::string id, std::string label, double value, double min, double max, double step,
                             int decimals, std::string suffix = {}, std::string enabledBy = {}) {
        ToolOption o;
        o.type = Type::Number;
        o.id = std::move(id);
        o.label = std::move(label);
        o.value = value;
        o.min = min;
        o.max = max;
        o.step = step;
        o.decimals = decimals;
        o.suffix = std::move(suffix);
        o.enabledBy = std::move(enabledBy);
        return o;
    }
    static ToolOption color(std::string id, std::string label, std::array<double, 3> rgb) {
        ToolOption o;
        o.type = Type::Color;
        o.id = std::move(id);
        o.label = std::move(label);
        o.value = rgb;
        return o;
    }
};

// World-space gizmo geometry a Tool wants drawn. Kept free of any GL/Qt
// types so usdcc_tools stays plain C++/USD, reusable from a headless context
// and, eventually, from Python (see docs/PLAN.md milestone M9) — the
// viewport, which owns the GL context, turns this into actual draw calls.
struct GizmoGeometry {
    struct Line {
        PXR_NS::GfVec3d a{0.0, 0.0, 0.0};
        PXR_NS::GfVec3d b{0.0, 0.0, 0.0};
        PXR_NS::GfVec4f color{1.0f, 1.0f, 1.0f, 1.0f};
        float width = 1.0f;  // times the gizmos' usual width
    };
    struct Triangle {
        PXR_NS::GfVec3d a;
        PXR_NS::GfVec3d b;
        PXR_NS::GfVec3d c;
        PXR_NS::GfVec4f color;
    };
    // A round dot, as big on screen at any distance.
    struct Point {
        PXR_NS::GfVec3d at{0.0, 0.0, 0.0};
        PXR_NS::GfVec4f color{1.0f, 1.0f, 1.0f, 1.0f};
        float size = 6.0f;  // across, in UI pixels
    };
    std::vector<Line> lines;
    std::vector<Triangle> triangles;
    std::vector<Point> points;
};

// Everything a Tool needs to draw its gizmo and interpret a click/drag,
// supplied fresh by the viewport on every call rather than cached by the
// tool itself — the viewport remains the source of truth for camera state
// and the current selection (see docs/PLAN.md milestone M4).
struct ToolContext {
    PXR_NS::UsdStageRefPtr stage;
    std::vector<PXR_NS::SdfPath> selection;
    PXR_NS::GfMatrix4d viewMatrix{};
    PXR_NS::GfMatrix4d projMatrix{};
    PXR_NS::GfVec3d cameraPos{};

    // Casts a pick ray through the given normalized device coordinates
    // ([-1,1] on both axes) and returns the closest prim's path, or an empty
    // path if nothing was hit. Backed by
    // HydraViewportWindow's pick through Hydra (viewport_hydra.h).
    std::function<PXR_NS::SdfPath(const PXR_NS::GfVec2d& ndcPos)> pickPrim;

    // The transform op the user chose for the selected prim (e.g.
    // "xformOp:scale:second"), or empty for Auto: each transform tool then acts
    // on the first op of its own type. See docs/done/ATTRIBUTE_EDITOR.md §7.
    PXR_NS::TfToken targetOpName;

    // The time the stage is shown at (Stage::timeCode()): where a gizmo sits on an
    // animated prim. Default for a context nothing gave one.
    PXR_NS::UsdTimeCode time = PXR_NS::UsdTimeCode::Default();
    // Auto-key (docs/done/ANIMATION.md §4.5): a drag on a prim that isn't animated keys it at
    // `time` rather than setting its default. An animated one is keyed either way.
    bool autoKey = false;

    // The modifier keys held when the mouse was pressed. SelectTool (and the
    // transform tools, which select like it) reads them: Shift adds the picked
    // prim to the selection, Ctrl removes it, both toggle it. Ctrl is Cmd on macOS.
    bool shift = false;
    bool control = false;

    // The viewport's size in device pixels: how far apart on screen two points are, for a
    // pick's tolerance or a brush's radius.
    PXR_NS::GfVec2d viewportPixels{1.0, 1.0};
    // Device pixels in a UI pixel: the screen's scale and the app's.
    double uiPixel = 1.0;
};

// Outcome of a mouse event handled by a Tool.
struct ToolResult {
    // If true, the viewport suppresses its own camera-orbit/pan handling for
    // this event (see HydraViewportWindow::mousePressEvent).
    bool handled = false;
    // Set to replace the current selection (SelectTool and its subclasses).
    std::optional<std::vector<PXR_NS::SdfPath>> newSelection;
    // Set by a mousePress() that started a drag which will edit the stage (a
    // gizmo handle was grabbed). The viewport then opens an undo session that
    // lasts until mouseRelease(), so the whole drag becomes one undo step. A
    // press that sets this must not have edited anything itself yet.
    bool startsEdit = false;
};

// Base class for viewport-driven editing tools (see docs/PLAN.md section 4
// and milestone M5): SelectTool, MoveTool, RotateTool, ScaleTool. A Tool
// holds only whatever state describes an in-progress drag, reset once
// mouseRelease() is called.
class Tool {
public:
    virtual ~Tool() = default;

    virtual std::string name() const = 0;

    // The settings this tool exposes, with their current values, in display
    // order. Empty if it has none. The viewport's options bar rebuilds itself
    // from this whenever the active tool changes.
    virtual std::vector<ToolOption> options() const { return {}; }

    // Applies a new value for the option with the given id. An unknown id, or
    // a value of the wrong type for that option, is ignored.
    virtual void setOption(const std::string& id, const OptionValue& value) {
        (void)id;
        (void)value;
    }

    // World-space geometry to draw for the current selection; empty if this
    // tool has no visible gizmo (SelectTool) or nothing is selected.
    virtual GizmoGeometry buildGizmo(const ToolContext& ctx) const {
        (void)ctx;
        return {};
    }

    virtual ToolResult mousePress(const ToolContext& ctx, const PXR_NS::GfVec2d& ndcPos, const PXR_NS::GfRay& ray) {
        (void)ctx;
        (void)ndcPos;
        (void)ray;
        return {};
    }
    virtual ToolResult mouseMove(const ToolContext& ctx, const PXR_NS::GfVec2d& ndcPos, const PXR_NS::GfRay& ray) {
        (void)ctx;
        (void)ndcPos;
        (void)ray;
        return {};
    }
    virtual void mouseRelease() {}
    // The selection a press made by being a click and not a drag, which only the release tells.
    // The viewport asks before mouseRelease(); a drag that's cancelled isn't asked.
    virtual std::optional<std::vector<PXR_NS::SdfPath>> clickSelection() const { return std::nullopt; }

    // The cursor moved over the viewport with no button held, or left it, as it does for a tool
    // that another takes over from. True to draw again: a brush's outline follows the cursor.
    virtual bool mouseHover(const ToolContext& ctx, const PXR_NS::GfVec2d& ndcPos, const PXR_NS::GfRay& ray) {
        (void)ctx;
        (void)ndcPos;
        (void)ray;
        return false;
    }
    virtual bool mouseLeave() { return false; }

    // Whether options() changed by itself since the last call, as a brush's size does with what
    // it's over. The options bar then shows them again (ToolSet::refreshOptions()).
    virtual bool takeOptionsChanged() { return false; }

    // What the drag under way has done so far, for the viewport HUD to show
    // (docs/done/VIEWPORT_HUD.md §2.5), e.g. "Move  ΔX 1.25  ΔY 0  ΔZ 0". Empty when the
    // tool has nothing to say, mostly because no drag is under way. UTF-8.
    virtual std::string readout() const { return {}; }
};

// `value` with up to `decimals` decimals, trailing zeros dropped ("1.25", "0", "-3").
std::string formatReadoutNumber(double value, int decimals = 3);

}  // namespace usdcc::tools
