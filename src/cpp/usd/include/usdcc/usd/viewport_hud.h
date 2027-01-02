#pragma once

// The viewport's heads-up display (docs/done/VIEWPORT_HUD.md): what it shows where, worked out
// from plain inputs (buildViewportHud()), painted with a QPainter (paintViewportHud()),
// and which of its items is under a point (hudItemAt()). No GL: HydraViewportWindow
// paints the layout into an image and draws that over the frame.

#include "usdcc/usd/scene_counts.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec3d.h>

#include <QColor>
#include <QFont>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

class QPainter;

namespace usdcc::usd {

// What can be clicked or hovered in the HUD.
enum class HudItem {
    None,
    Camera,      // top left: the camera's name; a menu
    Renderer,    // the renderer; the Renderer menu
    Layers,      // the layers over it, while some are on; the Layers menu
    Shading,     // the shading mode; the Shading menu
    Aov,         // the AOV shown, when it isn't color; the AOV menu
    RenderPass,  // the render pass shown, when there is one; the Render Pass menu
    StageSetup,        // the viewport's setup in the stage, while the viewport differs; its menu
    StageSetupSave,    // beside it while the cursor is on it or on these: saves the setup
    StageSetupRevert,  // and sets the viewport up as it was saved
    EditTarget,  // bottom left, when it isn't the root layer; the stage's layers
    AxisPosX,    // the axis triad's ends: the view from that side
    AxisNegX,
    AxisPosY,
    AxisNegY,
    AxisPosZ,
    AxisNegZ,
    AxisCenter,  // the triad's centre: the default view
};

bool isHudAxis(HudItem item);
// The changed setup's label, or one of the two beside it.
bool isHudStageSetup(HudItem item);
// The world direction an axis end points to ((1, 0, 0) for AxisPosX): the camera goes
// there, looking back at its target. Nothing for the others.
std::optional<PXR_NS::GfVec3d> hudAxisDirection(HudItem item);
// What the view from an axis end is called on a stage with that up axis: "Top" for the up
// axis, "Front" for +Z on a Y-up stage and -Y on a Z-up one, and so on; "Default View"
// for the centre.
QString hudAxisViewName(HudItem item, bool zUp);

// "1,204" up to 99,999, then "312K", "2.1M", "1.3B".
QString formatHudCount(std::uint64_t count);
// The frame a viewport shows: "Frame 24", or "Frame 24.5" between two.
QString formatHudFrame(double time);
// A stage's metersPerUnit as a unit: "cm" (0.01), "m", "mm", "km", "in", "ft"; otherwise
// "0.5 m".
QString formatMetersPerUnit(double metersPerUnit);

// Everything the HUD shows; the window fills it in for each frame.
// What Color By shows (docs/done/PRIMVAR_VIEWER.md §17): a ramp with its ends, the colors of
// values, or what the colors mean.
struct HudLegend {
    QString title;  // "Color by dirt"
    bool ramp = false;
    std::vector<QColor> rampStops;
    QString low, high;
    std::vector<std::pair<QColor, QString>> categories;
    QString more;  // "and 12 more"
    QString note;  // "U red, V green"
    // Under the rest: a row for each primvar visualization, with its lines' color.
    std::vector<std::pair<QColor, QString>> visualizations;
    bool operator==(const HudLegend&) const = default;
};

// How far a progressive renderer has got.
struct HudProgress {
    QString name;                       // whose it is; empty for the viewport's own
    std::optional<double> percentDone;  // 0-100, when the renderer says
    QString text;                       // its own words ("95/256"), shown before the percentage
    bool operator==(const HudProgress&) const = default;
};

struct HudInput {
    QSizeF size;  // the window, in logical pixels
    // The app's UI scale (UiScaleController, 1.0 at 100%): every margin, radius, line width
    // and hit area grows with it. The font is scaled by the caller (hudFont()).
    double scale = 1.0;
    QColor background{0x1c, 0x1c, 0x1e};  // the HUD draws light ink on a dark one and dark on a light one
    bool hasStage = false;
    bool paused = false;

    // Top left: how it's drawn.
    bool showCamera = true;
    QString camera;
    QString renderer;
    QStringList layers;  // the names of those that are on, the one at the bottom first
    QString shading;
    QString aov;                   // its label; empty for color
    QString renderPass;            // "Pass: characters"; empty for the full scene
    // The setup in the stage that the viewport differs from (docs/done/VIEWPORT_IN_STAGE.md §4.1).
    // Empty when it doesn't, or has none. Shown whether or not `showCamera` is on.
    QString changedSetup;
    bool shadingAvailable = true;  // greyed when the renderer draws Smooth Shaded only

    // Top right: the axis triad, turning with the camera.
    bool showAxes = true;
    PXR_NS::GfMatrix4d viewMatrix{1.0};
    bool zUp = false;

    // Bottom left.
    QString upAxis;            // "Y" or "Z"
    double metersPerUnit = 0;  // 0: not shown
    QString editTarget;        // its name; empty when it's the root layer

    bool showStats = false;
    std::optional<SceneCounts> stageCounts;      // nothing yet: "Counting..."
    std::optional<SceneCounts> selectionCounts;  // only while something is selected
    std::size_t selectedPrims = 0;
    QString selectionType;  // the type of the one selected prim; empty with more

    // Under everything else (docs/done/VIEWPORT_CAMERA.md §4, §6): the resolution gate, the
    // scene outside it darkened, and safe frames over it. Drawn whether or not the HUD's
    // text is (`hudOn`).
    bool hudOn = true;
    std::optional<QRectF> gate;
    double gateMaskOpacity = 0.7;
    QRectF overlayArea;               // the gate, or the whole window: where the guides go
    std::vector<QRectF> safeFrames;   // action, title
    std::optional<QRectF> aspectGuide;
    bool centerCross = false;

    // Bottom right.
    std::optional<double> frame;  // the time code shown; nothing: not said
    bool showPerformance = false;
    std::optional<double> frameMs;    // the CPU's work on a frame
    std::optional<double> gpuWaitMs;  // what the CPU then waited for the GPU to take it
    std::optional<double> fps;
    bool converging = false;
    std::optional<double> percentDone;  // 0-100, from the renderer when it says
    QString progressText;               // the renderer's own words ("95/256"), shown before the percentage
    std::vector<HudProgress> layerProgress;  // of each layer that still converges

    // Transient.
    QString toolReadout;  // bottom centre, during a gizmo drag
    QString rollover;     // the prim under the cursor, beside it
    QPointF cursor;
    // While something is dragged over the viewport (docs/done/FILE_DROP.md §3.3): what a
    // drop will do, beside the cursor, and where it lands. Shown with the HUD's text off too.
    QString dropNote;
    bool dropRefused = false;
    std::optional<QPointF> dropMarker;  // logical pixels

    HudItem hover = HudItem::None;

    // Under the top left's labels, while the viewport colors by a primvar.
    std::optional<HudLegend> legend;
};

// One piece of text, where it goes, and how.
struct HudText {
    QString text;
    QRectF rect;  // logical pixels
    QColor color;
    HudItem item = HudItem::None;  // clickable when not None
    bool badge = false;            // on a plate of its own (Paused, the readout, the rollover)
    bool plated = false;           // on its corner's plate (HudLayout::plates)
    bool hovered = false;
    bool operator==(const HudText&) const = default;
};

// Where the legend goes: its text's box, on a plate of HudLayout::plates.
struct HudLegendLayout {
    HudLegend legend;
    QRectF content;
    double lineHeight = 0;
    double swatch = 0;
    bool operator==(const HudLegendLayout&) const = default;
};

// One end of the axis triad.
struct HudAxisEnd {
    HudItem item = HudItem::None;
    QPointF end;    // logical pixels
    double depth = 0;  // towards the viewer is larger: drawn last, hit first
    QColor color;
    QString label;  // "X" on the positive end, empty on the negative one
    bool hovered = false;
    bool operator==(const HudAxisEnd&) const = default;
};

struct HudLayout {
    QSizeF size;
    double scale = 1.0;  // HudInput::scale, for hit testing and painting
    QColor ink;     // the color of text that isn't on a plate (the empty viewport's hint)
    QColor shadow;  // behind it, so it reads on anything
    std::vector<HudText> texts;
    // Semi-transparent black, behind each corner's text (top left, bottom left, bottom
    // right, and the view name under the triad), so it reads on anything.
    std::vector<QRectF> plates;
    // Empty when the triad isn't shown. Without the ends that point straight at the viewer
    // or away (in an axis view), which would cover the centre: then 4, not 6.
    std::vector<HudAxisEnd> axes;  // back to front
    QPointF axesCenter;
    double axesRadius = 0;
    bool centerHovered = false;
    // The gate and guides (HudInput's).
    std::optional<QRectF> gate;
    double gateMaskOpacity = 0.0;
    std::vector<QRectF> safeFrames;
    std::optional<QRectF> aspectGuide;
    std::optional<QPointF> centerCross;
    std::optional<HudLegendLayout> legend;
    std::optional<QPointF> dropMarker;  // where a drag's drop lands (HudInput's)

    bool isEmpty() const {
        return texts.empty() && axes.empty() && !gate && safeFrames.empty() && !aspectGuide && !centerCross && !legend &&
               !dropMarker;
    }
    bool operator==(const HudLayout&) const = default;
};

// The radius of the triad's ends and centre, in logical pixels at 100% UI scale.
inline constexpr double kHudAxisEndRadius = 8.0;
inline constexpr double kHudAxisCenterRadius = 5.0;

// `font` at the UI scale `scale` (1.0: as it is), for buildViewportHud() and paintViewportHud().
QFont hudFont(QFont font, double scale);

// Where everything goes, in `font`. Needs a QGuiApplication (for the font's metrics).
HudLayout buildViewportHud(const HudInput& input, const QFont& font);

// The clickable item at `point`, or None: the triad's ends front first, then its centre,
// then the labels.
HudItem hudItemAt(const HudLayout& layout, const QPointF& point);
// Its rect, for a menu to open under it; empty for None and the triad.
QRectF hudItemRect(const HudLayout& layout, HudItem item);

// Paints `layout` in `font`, in logical pixels, on a transparent device.
void paintViewportHud(QPainter& painter, const HudLayout& layout, const QFont& font);

}  // namespace usdcc::usd
