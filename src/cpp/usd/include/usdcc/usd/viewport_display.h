#pragma once

// The viewport's grid and background (docs/done/VIEWPORT_GRID.md), its selection style
// (docs/done/VIEWPORT_SELECTION.md), and how Hydra draws the stage: shading, complexity,
// purposes, materials, culling and lights (docs/done/VIEWPORT_DISPLAY.md). The app-wide
// defaults in Settings > Viewport, and what one viewport panel overrides of them.

#include "usdcc/usd/hydra_viewport_window.h"

#include <QColor>
#include <QJsonObject>

#include <optional>
#include <string>

namespace usdcc::usd {

// The defaults' Settings keys (docs/done/SETTINGS.md §4).
inline constexpr const char* kViewportRendererKey = "Viewport/renderer";
inline constexpr const char* kViewportShowGridKey = "Viewport/showGrid";
inline constexpr const char* kViewportGridSizeKey = "Viewport/gridSize";
inline constexpr const char* kViewportGridStepKey = "Viewport/gridStep";
inline constexpr const char* kViewportBackgroundKey = "Viewport/backgroundColor";
inline constexpr const char* kViewportSelectionStyleKey = "Viewport/selectionStyle";
inline constexpr const char* kViewportSelectionColorKey = "Viewport/selectionColor";
inline constexpr const char* kViewportSelectionWidthKey = "Viewport/selectionWidth";
inline constexpr const char* kViewportHvtOutlineKey = "Viewport/hvtOutline";
inline constexpr const char* kViewportLeadColorKey = "Viewport/leadColor";
inline constexpr const char* kViewportHoverHighlightKey = "Viewport/hoverHighlight";
inline constexpr const char* kViewportComplexityKey = "Viewport/complexity";
inline constexpr const char* kViewportShowGuidesKey = "Viewport/showGuides";
inline constexpr const char* kViewportShowProxyKey = "Viewport/showProxy";
inline constexpr const char* kViewportShowRenderKey = "Viewport/showRender";
inline constexpr const char* kViewportCullBackfacesKey = "Viewport/cullBackfaces";
inline constexpr const char* kViewportAmbientOcclusionKey = "Viewport/ambientOcclusion";
inline constexpr const char* kViewportFxaaKey = "Viewport/fxaa";
inline constexpr const char* kViewportShowCollidersKey = "Viewport/showColliders";
inline constexpr const char* kViewportLightGizmosKey = "Viewport/lightGizmos";
inline constexpr const char* kViewportCameraGizmosKey = "Viewport/cameraGizmos";
// Held down in a viewport, every light and camera gizmo shows, whatever the two above say.
inline constexpr const char* kShowAllGizmosShortcutKey = "Shortcuts/viewport.showAllGizmos";
inline constexpr const char* kViewportSceneLightsKey = "Viewport/sceneLights";
inline constexpr const char* kViewportCameraLightKey = "Viewport/cameraLight";
inline constexpr const char* kViewportDomeLightKey = "Viewport/domeLight";
// The HUD's (docs/done/VIEWPORT_HUD.md §5).
inline constexpr const char* kViewportHudKey = "Viewport/hud";
inline constexpr const char* kViewportHudCameraKey = "Viewport/hudCamera";
inline constexpr const char* kViewportHudAxesKey = "Viewport/hudAxes";
inline constexpr const char* kViewportHudStatsKey = "Viewport/hudStats";
inline constexpr const char* kViewportHudPerformanceKey = "Viewport/hudPerformance";
inline constexpr const char* kViewportHudToolReadoutKey = "Viewport/hudToolReadout";
inline constexpr const char* kViewportHudRolloverKey = "Viewport/hudRollover";

// The resolution gate and safe frames' (docs/done/VIEWPORT_CAMERA.md §7).
inline constexpr const char* kViewportResolutionKey = "Viewport/resolution";
inline constexpr const char* kViewportRenderOutsideGateKey = "Viewport/renderOutsideGate";
inline constexpr const char* kViewportCapResolutionKey = "Viewport/capResolution";
inline constexpr const char* kViewportGateMaskOpacityKey = "Viewport/gateMaskOpacity";
inline constexpr const char* kViewportSafeActionKey = "Viewport/safeAction";
inline constexpr const char* kViewportSafeActionPercentKey = "Viewport/safeActionPercent";
inline constexpr const char* kViewportSafeTitleKey = "Viewport/safeTitle";
inline constexpr const char* kViewportSafeTitlePercentKey = "Viewport/safeTitlePercent";
inline constexpr const char* kViewportSafeCenterKey = "Viewport/safeCenter";
inline constexpr const char* kViewportSafeAspectKey = "Viewport/safeAspect";
inline constexpr const char* kViewportRenderScaleKey = "Viewport/renderScale";
inline constexpr const char* kViewportCameraNavigationKey = "Viewport/cameraNavigation";
// What becomes of the viewport setup a stage opens with (docs/done/VIEWPORT_IN_STAGE.md §5):
// one of the three below.
inline constexpr const char* kViewportStageSetupKey = "Viewport/stageSetup";
inline constexpr const char* kStageSetupApply = "Apply";
inline constexpr const char* kStageSetupAsk = "Ask";
inline constexpr const char* kStageSetupIgnore = "Ignore";
// Whether saving a stage saves the viewport's setup in it too (§4.2): one of the three below.
inline constexpr const char* kViewportStageSetupOnSaveKey = "Viewport/stageSetupOnSave";
inline constexpr const char* kStageSetupOnSaveNever = "Never";
inline constexpr const char* kStageSetupOnSaveAsk = "Ask";
inline constexpr const char* kStageSetupOnSaveAlways = "Always";
// "detach", "drive", "locked"; and their labels, "Detach", "Drive", "Locked".
inline constexpr const char* kCameraNavigations[] = {"detach", "drive", "locked"};
QString cameraNavigationLabel(const std::string& name);

// Whether `key` is one of the settings above: a viewport follows them as they change.
bool isViewportDisplayKey(const std::string& key);

// The selection line width's range, in UI pixels.
inline constexpr int kMinSelectionWidth = 1;
inline constexpr int kMaxSelectionWidth = 8;

// A style's name: "solid", "outline", "wireframe" (sessions), and back; nothing for
// another name.
const char* selectionStyleName(SelectionStyle style);
std::optional<SelectionStyle> selectionStyleFromName(const QString& name);
// What a viewport's options and dialog call it: "Solid", "Outline", "Wireframe" (also
// the Settings choice's values).
QString selectionStyleLabel(SelectionStyle style);

// The same for the shading modes: "smooth", "flat", "wireframeOnShaded", "wireframe",
// "hiddenLine" (sessions); "Smooth Shaded", "Flat Shaded", "Wireframe on Shaded",
// "Wireframe", "Hidden Line" (the menu and dialog).
inline constexpr ShadingMode kShadingModes[] = {ShadingMode::SmoothShaded, ShadingMode::FlatShaded,
                                                ShadingMode::WireframeOnShaded, ShadingMode::Wireframe,
                                                ShadingMode::HiddenLine};
const char* shadingModeName(ShadingMode shading);
std::optional<ShadingMode> shadingModeFromName(const QString& name);
QString shadingModeLabel(ShadingMode shading);
// What an AOV is called in the app: "Depth" for "depth", "Eye Normal" for "Neye"; its name if
// it has no label.
QString aovLabel(const std::string& aov);

// And the complexities: "low", "medium", "high", "veryHigh"; "Low", "Medium", "High",
// "Very High" (also the Settings choice's values).
inline constexpr Complexity kComplexities[] = {Complexity::Low, Complexity::Medium, Complexity::High,
                                               Complexity::VeryHigh};
const char* complexityName(Complexity complexity);
std::optional<Complexity> complexityFromName(const QString& name);
QString complexityLabel(Complexity complexity);

// And which gizmos are drawn: "off", "selected", "on"; "Off", "Selected Only", "On" (also the
// Settings choice's values).
inline constexpr GizmoDisplay kGizmoDisplays[] = {GizmoDisplay::Off, GizmoDisplay::Selected, GizmoDisplay::On};
const char* gizmoDisplayName(GizmoDisplay display);
std::optional<GizmoDisplay> gizmoDisplayFromName(const QString& name);
QString gizmoDisplayLabel(GizmoDisplay display);

// Defines the settings; safe to call again (a definition again keeps the value).
// main.cpp calls it at start so the Settings dialog has them before a viewport opens.
void defineViewportDisplaySettings();

// Settings > Viewport > Renderer: which render delegate new viewports start with, by its
// display name, Storm's by default. Its choices are the delegates OpenUSD knows, so
// main.cpp defines it once the plugins (the packs' renderers among them) are registered.
void defineViewportRendererSetting();
// The delegate HD_DEFAULT_RENDERER names (a display name or an id, as OpenUSD reads it),
// else the one that setting names, else Storm (a pack that has gone, or the setting not
// defined yet).
PXR_NS::TfToken defaultViewportRenderer();
// The delegate HD_DEFAULT_RENDERER names; empty when it isn't set, or names none there is.
PXR_NS::TfToken environmentViewportRenderer();

// What a viewport without overrides shows: the settings' values.
HydraViewportWindow::DisplayOptions defaultViewportDisplay();

// What one viewport sets for itself. Each value is either set, and kept whatever the
// default becomes, or not, and follows its setting as it changes.
struct ViewportDisplayOverrides {
    std::optional<bool> showGrid;
    std::optional<double> gridSize;
    std::optional<double> gridStep;
    std::optional<QColor> background;
    std::optional<SelectionStyle> selectionStyle;
    std::optional<QColor> selectionColor;
    std::optional<int> selectionWidth;
    std::optional<bool> hvtOutline;
    std::optional<QColor> leadColor;
    std::optional<bool> hoverHighlight;
    // Shading, the AOV, scene materials and dome light textures have no Settings default:
    // without an override a viewport shows the built-in one (Smooth Shaded, color, materials
    // and maps on).
    std::optional<ShadingMode> shading;
    std::optional<std::string> aov;  // never "" or "color": that is no override
    std::optional<Complexity> complexity;
    std::optional<bool> showGuides;
    std::optional<bool> showProxy;
    std::optional<bool> showRender;
    std::optional<bool> sceneMaterials;
    std::optional<bool> cullBackfaces;
    std::optional<bool> domeLightTextures;
    std::optional<bool> ambientOcclusion;
    std::optional<bool> fxaa;
    std::optional<std::string> colorView;  // never "": that is no override
    std::optional<bool> sceneLights;
    std::optional<bool> cameraLight;
    std::optional<bool> domeLight;
    std::optional<bool> hud;
    std::optional<bool> hudCamera;
    std::optional<bool> hudAxes;
    std::optional<bool> hudStats;
    std::optional<bool> hudPerformance;
    std::optional<bool> hudToolReadout;
    std::optional<bool> hudRollover;
    std::optional<bool> showColliders;
    std::optional<GizmoDisplay> lightGizmos;
    std::optional<GizmoDisplay> cameraGizmos;
    std::optional<std::string> resolution;  // "fill", "renderSettings" or "WxH"
    std::optional<bool> renderOutsideGate;
    std::optional<bool> capResolution;
    std::optional<double> gateMaskOpacity;
    std::optional<bool> safeAction;
    std::optional<double> safeActionPercent;
    std::optional<bool> safeTitle;
    std::optional<double> safeTitlePercent;
    std::optional<bool> safeCenter;
    std::optional<double> safeAspect;
    std::optional<int> renderScale;  // 100, 75, 50 or 25
    std::optional<std::string> cameraNavigation;  // "detach", "drive", "locked"

    bool isEmpty() const { return *this == ViewportDisplayOverrides{}; }
    bool operator==(const ViewportDisplayOverrides&) const = default;

    // `defaults` with these values in place of theirs.
    HydraViewportWindow::DisplayOptions applyTo(HydraViewportWindow::DisplayOptions defaults) const;

    // For a session (docs/done/SESSIONS.md §2.4): only the values that are set, as
    // {"showGrid": bool, "gridSize": number, "gridStep": number, "background": "#rrggbb",
    //  "selectionStyle": "outline", "selectionColor": "#rrggbb", "selectionWidth": int,
    //  "leadColor": "#rrggbb", "shading": "hiddenLine", "aov": "depth",
    //  "complexity": "high", and the switches as bools: "hvtOutline", "hoverHighlight",
    //  "showGuides", "showProxy", "showRender", "sceneMaterials", "cullBackfaces",
    //  "domeLightTextures", "ambientOcclusion", "fxaa", "sceneLights", "cameraLight", "domeLight", "hud", "hudCamera",
    //  "hudAxes", "hudStats", "hudPerformance", "hudToolReadout", "hudRollover", "showColliders",
    //  "lightGizmos", "cameraGizmos": "off", "selected" or "on",
    //  "colorView": the OCIO view's name, "resolution": "fill"/"renderSettings"/"WxH",
    //  "gateMaskOpacity": 0-1, "renderOutsideGate", "capResolution", "safeAction", "safeTitle",
    //  "safeCenter": bools,
    //  "safeActionPercent", "safeTitlePercent": 1-100, "safeAspect": 0 or more,
    //  "renderScale": 100, 75, 50 or 25, "cameraNavigation": "detach"/"drive"/"locked"}.
    QJsonObject toJson() const;
    // Ignores what doesn't fit: a size or step that isn't positive, a color that isn't one,
    // a style, shading or complexity that isn't one, a width outside 1-8, a switch that
    // isn't a bool, a color view or an AOV that isn't a non-empty string. A view the config
    // doesn't have is kept: the viewport shows Settings' view until a config has it. So is an
    // AOV the renderer doesn't have: the viewport shows color.
    static ViewportDisplayOverrides fromJson(const QJsonObject& json);
};

}  // namespace usdcc::usd
