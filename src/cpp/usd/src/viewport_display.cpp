#include "usdcc/usd/viewport_display.h"

#include "usdcc/core/settings.h"
#include "usdcc/usd/playblast.h"
#include "usdcc/usd/camera_framing.h"
#include "usdcc/ui/app_settings.h"

#include "usdcc/core/log.h"

#include <pxr/base/tf/getenv.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace usdcc::usd {

namespace {
// Each value's range: the Settings dialog's spin boxes keep to it, and a session's value
// outside it is ignored.
constexpr double kMinGridSize = 0.01;
constexpr double kMaxGridSize = 1000000.0;
constexpr double kMinGridStep = 0.001;
constexpr double kMaxGridStep = 100000.0;

bool positive(double value, double minimum, double maximum) { return value >= minimum && value <= maximum; }

constexpr SelectionStyle kSelectionStyles[] = {SelectionStyle::Solid, SelectionStyle::Outline, SelectionStyle::Wireframe};

using Options = HydraViewportWindow::DisplayOptions;
using Overrides = ViewportDisplayOverrides;

// The on/off options: their session name, override and value, and their setting, for
// those that have one.
struct Switch {
    const char* name;
    std::optional<bool> Overrides::* override;
    bool Options::* option;
    const char* key;  // nullptr: no Settings default
};
constexpr Switch kSwitches[] = {
    {"hvtOutline", &Overrides::hvtOutline, &Options::hvtOutline, kViewportHvtOutlineKey},
    {"hoverHighlight", &Overrides::hoverHighlight, &Options::hoverHighlight, kViewportHoverHighlightKey},
    {"showGuides", &Overrides::showGuides, &Options::showGuides, kViewportShowGuidesKey},
    {"showProxy", &Overrides::showProxy, &Options::showProxy, kViewportShowProxyKey},
    {"showRender", &Overrides::showRender, &Options::showRender, kViewportShowRenderKey},
    {"sceneMaterials", &Overrides::sceneMaterials, &Options::sceneMaterials, nullptr},
    {"cullBackfaces", &Overrides::cullBackfaces, &Options::cullBackfaces, kViewportCullBackfacesKey},
    {"domeLightTextures", &Overrides::domeLightTextures, &Options::domeLightTextures, nullptr},
    {"ambientOcclusion", &Overrides::ambientOcclusion, &Options::ambientOcclusion, kViewportAmbientOcclusionKey},
    {"fxaa", &Overrides::fxaa, &Options::fxaa, kViewportFxaaKey},
    {"sceneLights", &Overrides::sceneLights, &Options::sceneLights, kViewportSceneLightsKey},
    {"cameraLight", &Overrides::cameraLight, &Options::cameraLight, kViewportCameraLightKey},
    {"domeLight", &Overrides::domeLight, &Options::domeLight, kViewportDomeLightKey},
    {"hud", &Overrides::hud, &Options::hud, kViewportHudKey},
    {"hudCamera", &Overrides::hudCamera, &Options::hudCamera, kViewportHudCameraKey},
    {"hudAxes", &Overrides::hudAxes, &Options::hudAxes, kViewportHudAxesKey},
    {"hudStats", &Overrides::hudStats, &Options::hudStats, kViewportHudStatsKey},
    {"hudPerformance", &Overrides::hudPerformance, &Options::hudPerformance, kViewportHudPerformanceKey},
    {"hudToolReadout", &Overrides::hudToolReadout, &Options::hudToolReadout, kViewportHudToolReadoutKey},
    {"hudRollover", &Overrides::hudRollover, &Options::hudRollover, kViewportHudRolloverKey},
    {"showColliders", &Overrides::showColliders, &Options::showColliders, kViewportShowCollidersKey},
    {"renderOutsideGate", &Overrides::renderOutsideGate, &Options::renderOutsideGate, kViewportRenderOutsideGateKey},
    {"capResolution", &Overrides::capResolution, &Options::capResolution, kViewportCapResolutionKey},
    {"safeAction", &Overrides::safeAction, &Options::safeAction, kViewportSafeActionKey},
    {"safeTitle", &Overrides::safeTitle, &Options::safeTitle, kViewportSafeTitleKey},
    {"safeCenter", &Overrides::safeCenter, &Options::safeCenter, kViewportSafeCenterKey},
};

// The numbers of the gate and safe frames: their session name, override, value, setting and range.
struct Number {
    const char* name;
    std::optional<double> Overrides::* override;
    double Options::* option;
    const char* key;
    double minimum;
    double maximum;
};
constexpr Number kNumbers[] = {
    {"gateMaskOpacity", &Overrides::gateMaskOpacity, &Options::gateMaskOpacity, kViewportGateMaskOpacityKey, 0.0, 1.0},
    {"safeActionPercent", &Overrides::safeActionPercent, &Options::safeActionPercent, kViewportSafeActionPercentKey, 1.0, 100.0},
    {"safeTitlePercent", &Overrides::safeTitlePercent, &Options::safeTitlePercent, kViewportSafeTitlePercentKey, 1.0, 100.0},
    {"safeAspect", &Overrides::safeAspect, &Options::safeAspect, kViewportSafeAspectKey, 0.0, 10.0},
};

// A resolution as Viewport/resolution has it: "fill", "renderSettings" or "WxH".
std::optional<std::string> cameraNavigationName(const QString& text) {
    for (const char* name : kCameraNavigations) {
        if (text.compare(QLatin1String(name), Qt::CaseInsensitive) == 0) return std::string(name);
    }
    return std::nullopt;
}

bool validResolution(const std::string& text) {
    return text == kFillViewport || text == kRenderSettingsResolution || parseResolution(text).has_value();
}

// A name or label back to its value, ignoring case.
template <typename T, size_t N>
std::optional<T> fromName(const QString& name, const T (&values)[N], const char* (*nameOf)(T), QString (*labelOf)(T)) {
    for (T value : values) {
        if (name.compare(QLatin1String(nameOf(value)), Qt::CaseInsensitive) == 0 ||
            name.compare(labelOf(value), Qt::CaseInsensitive) == 0) {
            return value;
        }
    }
    return std::nullopt;
}
}  // namespace

QString cameraNavigationLabel(const std::string& name) {
    QString label = QString::fromStdString(name);
    if (!label.isEmpty()) label[0] = label[0].toUpper();
    return label;
}

bool isViewportDisplayKey(const std::string& key) {
    for (const char* known : {kViewportShowGridKey, kViewportGridSizeKey, kViewportGridStepKey, kViewportBackgroundKey,
                              kViewportSelectionStyleKey, kViewportSelectionColorKey, kViewportSelectionWidthKey, kViewportLeadColorKey,
                              kViewportComplexityKey, kViewportResolutionKey, kViewportRenderScaleKey,
                              kViewportCameraNavigationKey, kViewportLightGizmosKey, kViewportCameraGizmosKey}) {
        if (key == known) return true;
    }
    for (const Number& number : kNumbers) {
        if (key == number.key) return true;
    }
    for (const Switch& toggle : kSwitches) {
        if (toggle.key && key == toggle.key) return true;
    }
    return false;
}

const char* shadingModeName(ShadingMode shading) {
    switch (shading) {
        case ShadingMode::FlatShaded: return "flat";
        case ShadingMode::WireframeOnShaded: return "wireframeOnShaded";
        case ShadingMode::Wireframe: return "wireframe";
        case ShadingMode::HiddenLine: return "hiddenLine";
        case ShadingMode::SmoothShaded: break;
    }
    return "smooth";
}

QString shadingModeLabel(ShadingMode shading) {
    switch (shading) {
        case ShadingMode::FlatShaded: return QStringLiteral("Flat Shaded");
        case ShadingMode::WireframeOnShaded: return QStringLiteral("Wireframe on Shaded");
        case ShadingMode::Wireframe: return QStringLiteral("Wireframe");
        case ShadingMode::HiddenLine: return QStringLiteral("Hidden Line");
        case ShadingMode::SmoothShaded: break;
    }
    return QStringLiteral("Smooth Shaded");
}

std::optional<ShadingMode> shadingModeFromName(const QString& name) {
    return fromName(name, kShadingModes, &shadingModeName, &shadingModeLabel);
}

QString aovLabel(const std::string& aov) {
    if (aov == "color") return QStringLiteral("Color");
    if (aov == "depth") return QStringLiteral("Depth");
    if (aov == "normal") return QStringLiteral("Normal");
    if (aov == "Neye") return QStringLiteral("Eye Normal");
    if (aov == "primId") return QStringLiteral("Prim ID");
    if (aov == "primvars:st") return QStringLiteral("UV (st)");
    return QString::fromStdString(aov);
}

const char* complexityName(Complexity complexity) {
    switch (complexity) {
        case Complexity::Medium: return "medium";
        case Complexity::High: return "high";
        case Complexity::VeryHigh: return "veryHigh";
        case Complexity::Low: break;
    }
    return "low";
}

QString complexityLabel(Complexity complexity) {
    switch (complexity) {
        case Complexity::Medium: return QStringLiteral("Medium");
        case Complexity::High: return QStringLiteral("High");
        case Complexity::VeryHigh: return QStringLiteral("Very High");
        case Complexity::Low: break;
    }
    return QStringLiteral("Low");
}

std::optional<Complexity> complexityFromName(const QString& name) {
    return fromName(name, kComplexities, &complexityName, &complexityLabel);
}

const char* gizmoDisplayName(GizmoDisplay display) {
    switch (display) {
        case GizmoDisplay::Off: return "off";
        case GizmoDisplay::Selected: return "selected";
        case GizmoDisplay::On: break;
    }
    return "on";
}

QString gizmoDisplayLabel(GizmoDisplay display) {
    switch (display) {
        case GizmoDisplay::Off: return QStringLiteral("Off");
        case GizmoDisplay::Selected: return QStringLiteral("Selected Only");
        case GizmoDisplay::On: break;
    }
    return QStringLiteral("On");
}

std::optional<GizmoDisplay> gizmoDisplayFromName(const QString& name) {
    return fromName(name, kGizmoDisplays, &gizmoDisplayName, &gizmoDisplayLabel);
}

const char* selectionStyleName(SelectionStyle style) {
    switch (style) {
        case SelectionStyle::Outline: return "outline";
        case SelectionStyle::Wireframe: return "wireframe";
        case SelectionStyle::Solid: break;
    }
    return "solid";
}

std::optional<SelectionStyle> selectionStyleFromName(const QString& name) {
    for (SelectionStyle style : kSelectionStyles) {
        if (name.compare(QLatin1String(selectionStyleName(style)), Qt::CaseInsensitive) == 0) return style;
    }
    return std::nullopt;
}

QString selectionStyleLabel(SelectionStyle style) {
    switch (style) {
        case SelectionStyle::Outline: return QStringLiteral("Outline");
        case SelectionStyle::Wireframe: return QStringLiteral("Wireframe");
        case SelectionStyle::Solid: break;
    }
    return QStringLiteral("Solid");
}

namespace {

const PXR_NS::TfToken kStormRenderer("HdStormRendererPlugin");

PXR_NS::HfPluginDescVector renderDelegates() {
    PXR_NS::HfPluginDescVector delegates;
    PXR_NS::HdRendererPluginRegistry::GetInstance().GetPluginDescs(&delegates);
    return delegates;
}

}  // namespace

void defineViewportRendererSetting() {
    std::vector<std::string> names;
    std::string storm;
    for (const PXR_NS::HfPluginDesc& delegate : renderDelegates()) {
        if (std::find(names.begin(), names.end(), delegate.displayName) == names.end()) {
            names.push_back(delegate.displayName);
        }
        if (delegate.id == kStormRenderer) storm = delegate.displayName;
    }
    if (names.empty()) return;  // no Hydra render delegates at all: nothing to choose
    usdcc::core::Settings::instance().define({
        .key = kViewportRendererKey,
        .category = "Viewport",
        .group = "Renderer",
        .label = "Default renderer",
        .description = "The renderer new viewports start with. A viewport can switch to another (its Renderer "
                       "menu), and a saved layout's viewports keep theirs. If this one can't run, or its pack "
                       "is removed, viewports start with Storm. The HD_DEFAULT_RENDERER environment variable, "
                       "when set, comes before this.",
        .type = usdcc::core::SettingType::Choice,
        .defaultValue = storm.empty() ? names.front() : storm,
        .choices = names,
    });
}

PXR_NS::TfToken environmentViewportRenderer() {
    // As OpenUSD reads it: a display name or an id.
    const std::string environment = PXR_NS::TfGetenv("HD_DEFAULT_RENDERER", "");
    if (environment.empty()) return {};
    for (const PXR_NS::HfPluginDesc& delegate : renderDelegates()) {
        if (delegate.displayName == environment || delegate.id == environment) return delegate.id;
    }
    return {};
}

PXR_NS::TfToken defaultViewportRenderer() {
    const PXR_NS::HfPluginDescVector delegates = renderDelegates();
    // HD_DEFAULT_RENDERER first. One OpenUSD doesn't know leaves the setting to decide.
    if (const PXR_NS::TfToken renderer = environmentViewportRenderer(); !renderer.IsEmpty()) return renderer;
    if (const std::string environment = PXR_NS::TfGetenv("HD_DEFAULT_RENDERER", ""); !environment.empty()) {
        USDCC_LOG_WARNING("usdcc.viewport",
                          "HD_DEFAULT_RENDERER names no renderer OpenUSD knows ({}): "
                          "Settings > Viewport's is used",
                          environment);
    }
    const std::string name = usdcc::core::Settings::instance().get<std::string>(kViewportRendererKey);
    if (!name.empty()) {
        for (const PXR_NS::HfPluginDesc& delegate : delegates) {
            if (delegate.displayName == name) return delegate.id;
        }
    }
    return kStormRenderer;
}

void defineViewportDisplaySettings() {
    using usdcc::core::SettingType;
    auto& settings = usdcc::core::Settings::instance();
    const HydraViewportWindow::DisplayOptions builtIn;
    settings.define({
        .key = kViewportShowGridKey,
        .category = "Viewport",
        .group = "Grid",
        .label = "Show grid",
        .description = "Draw a grid on the ground plane in new viewports. A viewport can turn it on or off for itself "
                       "(its options menu, Display...).",
        .type = SettingType::Bool,
        .defaultValue = builtIn.showGrid,
    });
    settings.define({
        .key = kViewportGridSizeKey,
        .category = "Viewport",
        .group = "Grid",
        .label = "Grid size",
        .description = "How wide the grid is, in scene units, centred on the origin.",
        .type = SettingType::Float,
        .defaultValue = builtIn.gridSize,
        .minimum = kMinGridSize,
        .maximum = kMaxGridSize,
    });
    settings.define({
        .key = kViewportGridStepKey,
        .category = "Viewport",
        .group = "Grid",
        .label = "Grid step",
        .description = "The distance between grid lines, in scene units. Every tenth line is drawn brighter. A step "
                       "too fine for the size is coarsened so that at most 1001 lines are drawn each way.",
        .type = SettingType::Float,
        .defaultValue = builtIn.gridStep,
        .minimum = kMinGridStep,
        .maximum = kMaxGridStep,
    });
    settings.define({
        .key = kViewportBackgroundKey,
        .category = "Viewport",
        .group = "Background",
        .label = "Background color",
        .description = "The color behind the stage in the Hydra viewport.",
        .type = SettingType::Color,
        .defaultValue = builtIn.background.name().toStdString(),
    });
    std::vector<std::string> styles;
    for (SelectionStyle style : kSelectionStyles) styles.push_back(selectionStyleLabel(style).toStdString());
    settings.define({
        .key = kViewportSelectionStyleKey,
        .category = "Viewport",
        .group = "Selection",
        .label = "Selection style",
        .description = "How the viewport shows what's selected: filled with the selection color (Solid), a line "
                       "around it (Outline), or its edges (Wireframe). A viewport can choose its own (its options "
                       "menu, Selection).",
        .type = SettingType::Choice,
        .defaultValue = selectionStyleLabel(builtIn.selectionStyle).toStdString(),
        .choices = styles,
    });
    settings.define({
        .key = kViewportSelectionColorKey,
        .category = "Viewport",
        .group = "Selection",
        .label = "Selection color",
        .description = "The color the selection is drawn in, in every style.",
        .type = SettingType::Color,
        .defaultValue = builtIn.selectionColor.name().toStdString(),
    });
    settings.define({
        .key = kViewportSelectionWidthKey,
        .category = "Viewport",
        .group = "Selection",
        .label = "Selection line width",
        .description = "How wide the Outline and Wireframe styles draw the line around the selection, in pixels "
                       "at 100% UI scale. Wireframe's edges are always 1 pixel.",
        .type = SettingType::Int,
        .defaultValue = builtIn.selectionWidth,
        .minimum = kMinSelectionWidth,
        .maximum = kMaxSelectionWidth,
    });
    settings.define({
        .key = kViewportHvtOutlineKey,
        .category = "Viewport",
        .group = "Selection",
        .label = "Outline drawn by HVT (preview)",
        .description = "Draw the Outline style with the Hydra Viewport Toolbox's outline, inside Hydra's frame, "
                       "instead of usdcc's own. Storm only; Wireframe and other renderers keep usdcc's. It "
                       "outlines each selected prim and instance on its own, at full strength where hidden, "
                       "and is at most about 2 pixels wide.",
        .type = SettingType::Bool,
        .defaultValue = builtIn.hvtOutline,
    });
    settings.define({
        .key = kViewportLeadColorKey,
        .category = "Viewport",
        .group = "Selection",
        .label = "Lead selection color",
        .description = "With the outline drawn by HVT: the color of the last prim selected, when two or more are, "
                       "so it stands out from the rest.",
        .type = SettingType::Color,
        .defaultValue = builtIn.leadColor.name().toStdString(),
    });
    settings.define({
        .key = kViewportHoverHighlightKey,
        .category = "Viewport",
        .group = "Selection",
        .label = "Outline the prim under the cursor",
        .description = "With the outline drawn by HVT: outline the prim a click would select when the cursor rests "
                       "on it, faintly, or brighter if it's selected.",
        .type = SettingType::Bool,
        .defaultValue = builtIn.hoverHighlight,
    });

    settings.define({
        .key = kViewportStageSetupKey,
        .category = "Viewport",
        .group = "Stage",
        .label = "The stage's viewport setup",
        .description = "A stage can name a viewport setup to open with: a camera, a renderer, layers and their "
                       "settings (a viewport's options menu, Stage Setup). Apply sets up the first viewport that "
                       "shows the stage, Ask asks first, and Ignore leaves it to the menu.",
        .type = SettingType::Choice,
        .defaultValue = std::string(kStageSetupApply),
        .choices = {kStageSetupApply, kStageSetupAsk, kStageSetupIgnore},
    });
    settings.define({
        .key = kViewportStageSetupOnSaveKey,
        .category = "Viewport",
        .group = "Stage",
        .label = "Save the viewport setup with the stage",
        .description = "Whether saving a stage also saves the changes of a viewport to its setup in the stage (a "
                       "viewport's options menu, Stage Setup). A stage without a setup gets one, of the viewport used "
                       "last. Never leaves it to the menu, and Ask asks at each save.",
        .type = SettingType::Choice,
        .defaultValue = std::string(kStageSetupOnSaveNever),
        .choices = {kStageSetupOnSaveNever, kStageSetupOnSaveAsk, kStageSetupOnSaveAlways},
    });

    // How Hydra draws the stage (docs/done/VIEWPORT_DISPLAY.md).
    std::vector<std::string> complexities;
    for (Complexity complexity : kComplexities) complexities.push_back(complexityLabel(complexity).toStdString());
    settings.define({
        .key = kViewportComplexityKey,
        .category = "Viewport",
        .group = "Display",
        .label = "Complexity",
        .description = "How finely subdivision surfaces are refined. Higher is smoother and slower. A viewport can "
                       "choose its own (its options menu, Complexity).",
        .type = SettingType::Choice,
        .defaultValue = complexityLabel(builtIn.complexity).toStdString(),
        .choices = complexities,
    });
    settings.define({
        .key = kViewportShowGuidesKey,
        .category = "Viewport",
        .group = "Display",
        .label = "Show guides",
        .description = "Draw geometry whose purpose is guide, such as a rig's controls.",
        .type = SettingType::Bool,
        .defaultValue = builtIn.showGuides,
    });
    settings.define({
        .key = kViewportShowProxyKey,
        .category = "Viewport",
        .group = "Display",
        .label = "Show proxy",
        .description = "Draw geometry whose purpose is proxy: the light stand-ins for render geometry.",
        .type = SettingType::Bool,
        .defaultValue = builtIn.showProxy,
    });
    settings.define({
        .key = kViewportShowRenderKey,
        .category = "Viewport",
        .group = "Display",
        .label = "Show render",
        .description = "Draw geometry whose purpose is render: the full geometry a proxy stands in for.",
        .type = SettingType::Bool,
        .defaultValue = builtIn.showRender,
    });
    settings.define({
        .key = kViewportCullBackfacesKey,
        .category = "Viewport",
        .group = "Display",
        .label = "Cull backfaces",
        .description = "Leave out the back of faces, except on double-sided geometry. Shows flipped normals.",
        .type = SettingType::Bool,
        .defaultValue = builtIn.cullBackfaces,
    });
    settings.define({
        .key = kViewportAmbientOcclusionKey,
        .category = "Viewport",
        .group = "Display",
        .label = "Ambient occlusion",
        .description = "Darken the stage where surfaces meet and in creases, as little light reaches there. "
                       "Computed from the frame's depth, in the shaded modes. Costs a little speed.",
        .type = SettingType::Bool,
        .defaultValue = builtIn.ambientOcclusion,
    });
    settings.define({
        .key = kViewportFxaaKey,
        .category = "Viewport",
        .group = "Display",
        .label = "Anti-aliasing (FXAA)",
        .description = "Smooth the stage's jagged edges after it's drawn. Fast, and softens fine detail a little. "
                       "The grid, gizmos and selection outline are drawn after it and keep their own edges.",
        .type = SettingType::Bool,
        .defaultValue = builtIn.fxaa,
    });
    settings.define({
        .key = kViewportShowCollidersKey,
        .category = "Viewport",
        .group = "Display",
        .label = "Show colliders",
        .description = "Draw the stage's physics colliders and joint frames as wireframes, where the simulation "
                       "has them (docs/done/PHYSICS.md).",
        .type = SettingType::Bool,
        .defaultValue = builtIn.showColliders,
    });
    std::vector<std::string> gizmoDisplays;
    for (GizmoDisplay display : kGizmoDisplays) gizmoDisplays.push_back(gizmoDisplayLabel(display).toStdString());
    settings.define({
        .key = kViewportCameraGizmosKey,
        .category = "Viewport",
        .group = "Display",
        .label = "Camera gizmos",
        .description = "Draw the stage's cameras as wireframes: a body and the frustum each sees through, from its focal "
                       "length and apertures. Click one to select it. Not the camera a viewport looks through. Selected "
                       "Only draws a camera only while it's selected.",
        .type = SettingType::Choice,
        .defaultValue = gizmoDisplayLabel(builtIn.cameraGizmos).toStdString(),
        .choices = gizmoDisplays,
    });
    settings.define({
        .key = kViewportSceneLightsKey,
        .category = "Viewport",
        .group = "Lights",
        .label = "Scene lights",
        .description = "Light the stage with its own lights.",
        .type = SettingType::Bool,
        .defaultValue = builtIn.sceneLights,
    });
    settings.define({
        .key = kViewportCameraLightKey,
        .category = "Viewport",
        .group = "Lights",
        .label = "Camera light",
        .description = "A light at the camera, besides the stage's own. Storm only.",
        .type = SettingType::Bool,
        .defaultValue = builtIn.cameraLight,
    });
    settings.define({
        .key = kViewportDomeLightKey,
        .category = "Viewport",
        .group = "Lights",
        .label = "Dome light",
        .description = "Hydra's default dome light, besides the stage's own lights.",
        .type = SettingType::Bool,
        .defaultValue = builtIn.domeLight,
    });
    settings.define({
        .key = kShowAllGizmosShortcutKey,
        .category = "Shortcuts",
        .group = "Viewport",
        .label = "Show all gizmos (hold)",
        .description = "While held down in a viewport, show every light and camera gizmo, also those that Light and "
                       "Camera Gizmos leave out.",
        .type = SettingType::Shortcut,
        .defaultValue = std::string("G"),
    });
    settings.define({
        .key = kViewportLightGizmosKey,
        .category = "Viewport",
        .group = "Lights",
        .label = "Light gizmos",
        .description = "Draw the stage's lights as wireframes built from their attributes: a rect light's width and "
                       "height, a spot's cone, a symbol for a distant or dome light. Click one to select it. Selected "
                       "Only draws a light only while it's selected.",
        .type = SettingType::Choice,
        .defaultValue = gizmoDisplayLabel(builtIn.lightGizmos).toStdString(),
        .choices = gizmoDisplays,
    });

    // The heads-up display (docs/done/VIEWPORT_HUD.md).
    const struct {
        const char* key;
        const char* label;
        const char* description;
        bool value;
    } hudSwitches[] = {
        {kViewportHudKey, "Show HUD",
         "Show information over the viewport: the up axis and units, the edit target when it isn't the root layer, "
         "and the parts below that are on. A viewport can turn it on or off for itself (its options menu, HUD).",
         builtIn.hud},
        {kViewportHudCameraKey, "Camera and renderer",
         "Top left: the camera, the renderer and the shading mode. Click one to change it.", builtIn.hudCamera},
        {kViewportHudAxesKey, "Axes",
         "Top right: the world axes as the camera sees them. Click an axis to look along it, the centre for the "
         "default view.",
         builtIn.hudAxes},
        {kViewportHudStatsKey, "Scene counts",
         "Bottom left: the prims, meshes, faces and points the viewport draws, of the stage and of the selection. "
         "Counting a big stage takes a moment.",
         builtIn.hudStats},
        {kViewportHudPerformanceKey, "Performance",
         "Bottom right: how long the CPU works on a frame and then waits for the GPU while the view moves, the "
         "frames per second, and how far a progressive renderer has converged.",
         builtIn.hudPerformance},
        {kViewportHudToolReadoutKey, "Tool readout",
         "Beside the cursor while dragging a Move, Rotate or Scale gizmo: how far it has moved, turned or scaled.",
         builtIn.hudToolReadout},
        {kViewportHudRolloverKey, "Prim under cursor",
         "Beside the cursor when it rests: the path and type of the prim under it.", builtIn.hudRollover},
    };
    // The resolution gate and safe frames (docs/done/VIEWPORT_CAMERA.md §4, §6, §7).
    settings.define({
        .key = kViewportResolutionKey,
        .category = "Viewport",
        .group = "Camera",
        .label = "Resolution gate",
        .description = "The image's size in a viewport: fill (the viewport's own), renderSettings (the stage's "
                       "render settings' resolution), or a size such as 1920x1080. The image is rendered at that size and "
                       "fitted in the viewport. "
                       "A viewport can choose its own (its options menu, Resolution).",
        .type = SettingType::String,
        .defaultValue = builtIn.resolution,
    });
    settings.define({
        .key = kViewportCameraNavigationKey,
        .category = "Viewport",
        .group = "Camera",
        .label = "Through a stage camera",
        .description = "What a tumble, pan or dolly does while a viewport looks through one of the stage's cameras: "
                       "Detach leaves it for the viewport's own camera, starting where it was; Drive moves the camera "
                       "itself (one undo step a drag, refused with the reason when it can't be moved); Locked does "
                       "nothing. A viewport can choose its own (its Camera menu).",
        .type = SettingType::Choice,
        .defaultValue = std::string("Detach"),
        .choices = {"Detach", "Drive", "Locked"},
    });
    settings.define({
        .key = kViewportRenderScaleKey,
        .category = "Viewport",
        .group = "Camera",
        .label = "Render scale (%)",
        .description = "Hydra renders at this share of the resolution, or of the viewport's pixels, scaled up: faster for a slow renderer "
                       "or a big screen. The grid, the selection outline and the gizmos stay sharp. A viewport can "
                       "choose its own (its options menu, Render Scale).",
        .type = SettingType::Choice,
        .defaultValue = std::to_string(builtIn.renderScale),
        .choices = {"100", "75", "50", "25"},
    });
    settings.define({
        .key = kViewportRenderOutsideGateKey,
        .category = "Viewport",
        .group = "Camera",
        .label = "Render outside the gate",
        .description = "Whether the scene around the resolution gate is rendered too, darkened by the gate mask. Off, "
                       "only the gate is: faster, most of all with a path tracer, and a playblast has the gate alone. "
                       "A viewport can choose its own (its options menu, Resolution).",
        .type = SettingType::Bool,
        .defaultValue = builtIn.renderOutsideGate,
    });
    settings.define({
        .key = kViewportCapResolutionKey,
        .category = "Viewport",
        .group = "Camera",
        .label = "Cap the resolution at screen size",
        .description = "Whether a resolution larger than its gate on screen is rendered with the gate's own pixels: faster. "
                       "Off, it's rendered in full and scaled down. A smaller one is rendered as it is either way, and a "
                       "playblast always has the full size. A viewport can choose its own (its options menu, Resolution).",
        .type = SettingType::Bool,
        .defaultValue = builtIn.capResolution,
    });
    settings.define({
        .key = kViewportGateMaskOpacityKey,
        .category = "Viewport",
        .group = "Camera",
        .label = "Gate mask opacity",
        .description = "How dark the viewport is outside the resolution gate: 0 not at all, 1 black.",
        .type = SettingType::Float,
        .defaultValue = builtIn.gateMaskOpacity,
        .minimum = 0.0,
        .maximum = 1.0,
    });
    const struct {
        const char* key;
        const char* label;
        const char* description;
        bool value;
    } safeSwitches[] = {
        {kViewportSafeActionKey, "Action safe", "A frame inside the gate: what must be seen on any screen.",
         builtIn.safeAction},
        {kViewportSafeTitleKey, "Title safe", "A frame inside the gate for text: inside action safe.", builtIn.safeTitle},
        {kViewportSafeCenterKey, "Centre cross", "A small cross at the gate's centre.", builtIn.safeCenter},
    };
    for (const auto& safeSwitch : safeSwitches) {
        settings.define({
            .key = safeSwitch.key,
            .category = "Viewport",
            .group = "Safe Frames",
            .label = safeSwitch.label,
            .description = safeSwitch.description,
            .type = SettingType::Bool,
            .defaultValue = safeSwitch.value,
        });
    }
    settings.define({
        .key = kViewportSafeActionPercentKey,
        .category = "Viewport",
        .group = "Safe Frames",
        .label = "Action safe (%)",
        .description = "Action safe's width and height, as a percentage of the gate's: 93 by SMPTE ST 2046-1, 90 "
                       "in older practice.",
        .type = SettingType::Float,
        .defaultValue = builtIn.safeActionPercent,
        .minimum = 1.0,
        .maximum = 100.0,
    });
    settings.define({
        .key = kViewportSafeTitlePercentKey,
        .category = "Viewport",
        .group = "Safe Frames",
        .label = "Title safe (%)",
        .description = "Title safe's width and height, as a percentage of the gate's: 90 by SMPTE ST 2046-1, 80 in "
                       "older practice.",
        .type = SettingType::Float,
        .defaultValue = builtIn.safeTitlePercent,
        .minimum = 1.0,
        .maximum = 100.0,
    });
    settings.define({
        .key = kViewportSafeAspectKey,
        .category = "Viewport",
        .group = "Safe Frames",
        .label = "Aspect guide",
        .description = "Lines showing another shape inside the gate, as width over height (2.39, 1.85, 1.78, 1.33, "
                       "1); 0 for none.",
        .type = SettingType::Float,
        .defaultValue = builtIn.safeAspect,
        .minimum = 0.0,
        .maximum = 10.0,
    });
    settings.define({
        .key = kFfmpegFolderKey,
        .category = "Viewport",
        .group = "Playblast",
        .label = "FFmpeg folder",
        .description = "The folder that holds ffmpeg, which writes a playblast's HEVC, AV1, ProRes, DNxHR and FFV1 videos. "
                       "Empty, or without one in it: the ffmpeg on the PATH, or where package managers put it.",
        .type = SettingType::Folder,
        .defaultValue = std::string(),
    });
    for (const auto& hudSwitch : hudSwitches) {
        settings.define({
            .key = hudSwitch.key,
            .category = "Viewport",
            .group = "HUD",
            .label = hudSwitch.label,
            .description = hudSwitch.description,
            .type = SettingType::Bool,
            .defaultValue = hudSwitch.value,
        });
    }
}

HydraViewportWindow::DisplayOptions defaultViewportDisplay() {
    // So a viewport made without main.cpp's call (tests) has them.
    if (!usdcc::core::Settings::instance().contains(kViewportHudRolloverKey)) defineViewportDisplaySettings();
    const auto& settings = usdcc::core::Settings::instance();
    HydraViewportWindow::DisplayOptions options;
    options.showGrid = settings.get<bool>(kViewportShowGridKey);
    options.gridSize = settings.get<double>(kViewportGridSizeKey);
    options.gridStep = settings.get<double>(kViewportGridStepKey);
    const QColor background = usdcc::ui::settingColor(kViewportBackgroundKey);
    if (background.isValid()) options.background = background;
    if (const auto style = selectionStyleFromName(QString::fromStdString(settings.get<std::string>(kViewportSelectionStyleKey)))) {
        options.selectionStyle = *style;
    }
    const QColor selection = usdcc::ui::settingColor(kViewportSelectionColorKey);
    if (selection.isValid()) options.selectionColor = selection;
    const QColor lead = usdcc::ui::settingColor(kViewportLeadColorKey);
    if (lead.isValid()) options.leadColor = lead;
    options.selectionWidth = std::clamp(settings.get<int>(kViewportSelectionWidthKey), kMinSelectionWidth, kMaxSelectionWidth);
    if (const auto complexity = complexityFromName(QString::fromStdString(settings.get<std::string>(kViewportComplexityKey)))) {
        options.complexity = *complexity;
    }
    if (const auto lights = gizmoDisplayFromName(QString::fromStdString(settings.get<std::string>(kViewportLightGizmosKey)))) {
        options.lightGizmos = *lights;
    }
    if (const auto cameras = gizmoDisplayFromName(QString::fromStdString(settings.get<std::string>(kViewportCameraGizmosKey)))) {
        options.cameraGizmos = *cameras;
    }
    for (const Switch& toggle : kSwitches) {
        if (toggle.key) options.*toggle.option = settings.get<bool>(toggle.key);
    }
    for (const Number& number : kNumbers) {
        options.*number.option = std::clamp(settings.get<double>(number.key), number.minimum, number.maximum);
    }
    const std::string resolution = settings.get<std::string>(kViewportResolutionKey);
    if (validResolution(resolution)) options.resolution = resolution;
    bool scaleOk = false;
    if (const int scale = QString::fromStdString(settings.get<std::string>(kViewportRenderScaleKey)).toInt(&scaleOk);
        scaleOk && isRenderScale(scale)) {
        options.renderScale = scale;
    }
    if (const auto navigation = cameraNavigationName(QString::fromStdString(settings.get<std::string>(kViewportCameraNavigationKey)))) {
        options.cameraNavigation = *navigation;
    }
    return options;
}

HydraViewportWindow::DisplayOptions ViewportDisplayOverrides::applyTo(HydraViewportWindow::DisplayOptions defaults) const {
    if (showGrid) defaults.showGrid = *showGrid;
    if (gridSize) defaults.gridSize = *gridSize;
    if (gridStep) defaults.gridStep = *gridStep;
    if (background) defaults.background = *background;
    if (selectionStyle) defaults.selectionStyle = *selectionStyle;
    if (selectionColor) defaults.selectionColor = *selectionColor;
    if (selectionWidth) defaults.selectionWidth = *selectionWidth;
    if (leadColor) defaults.leadColor = *leadColor;
    if (shading) defaults.shading = *shading;
    if (aov) defaults.aov = *aov;
    if (complexity) defaults.complexity = *complexity;
    if (lightGizmos) defaults.lightGizmos = *lightGizmos;
    if (cameraGizmos) defaults.cameraGizmos = *cameraGizmos;
    if (colorView) defaults.colorView = *colorView;
    if (resolution) defaults.resolution = *resolution;
    if (renderScale) defaults.renderScale = *renderScale;
    if (cameraNavigation) defaults.cameraNavigation = *cameraNavigation;
    for (const Switch& toggle : kSwitches) {
        if (const std::optional<bool>& value = this->*toggle.override) defaults.*toggle.option = *value;
    }
    for (const Number& number : kNumbers) {
        if (const std::optional<double>& value = this->*number.override) defaults.*number.option = *value;
    }
    return defaults;
}

QJsonObject ViewportDisplayOverrides::toJson() const {
    QJsonObject json;
    if (showGrid) json.insert(QStringLiteral("showGrid"), *showGrid);
    if (gridSize) json.insert(QStringLiteral("gridSize"), *gridSize);
    if (gridStep) json.insert(QStringLiteral("gridStep"), *gridStep);
    if (background) json.insert(QStringLiteral("background"), background->name());
    if (selectionStyle) json.insert(QStringLiteral("selectionStyle"), QLatin1String(selectionStyleName(*selectionStyle)));
    if (selectionColor) json.insert(QStringLiteral("selectionColor"), selectionColor->name());
    if (selectionWidth) json.insert(QStringLiteral("selectionWidth"), *selectionWidth);
    if (leadColor) json.insert(QStringLiteral("leadColor"), leadColor->name());
    if (shading) json.insert(QStringLiteral("shading"), QLatin1String(shadingModeName(*shading)));
    if (aov) json.insert(QStringLiteral("aov"), QString::fromStdString(*aov));
    if (complexity) json.insert(QStringLiteral("complexity"), QLatin1String(complexityName(*complexity)));
    if (lightGizmos) json.insert(QStringLiteral("lightGizmos"), QLatin1String(gizmoDisplayName(*lightGizmos)));
    if (cameraGizmos) json.insert(QStringLiteral("cameraGizmos"), QLatin1String(gizmoDisplayName(*cameraGizmos)));
    if (colorView) json.insert(QStringLiteral("colorView"), QString::fromStdString(*colorView));
    if (resolution) json.insert(QStringLiteral("resolution"), QString::fromStdString(*resolution));
    if (renderScale) json.insert(QStringLiteral("renderScale"), *renderScale);
    if (cameraNavigation) json.insert(QStringLiteral("cameraNavigation"), QString::fromStdString(*cameraNavigation));
    for (const Switch& toggle : kSwitches) {
        if (const std::optional<bool>& value = this->*toggle.override) json.insert(QLatin1String(toggle.name), *value);
    }
    for (const Number& number : kNumbers) {
        if (const std::optional<double>& value = this->*number.override) json.insert(QLatin1String(number.name), *value);
    }
    return json;
}

ViewportDisplayOverrides ViewportDisplayOverrides::fromJson(const QJsonObject& json) {
    ViewportDisplayOverrides overrides;
    if (const QJsonValue v = json.value(QStringLiteral("showGrid")); v.isBool()) overrides.showGrid = v.toBool();
    if (const QJsonValue v = json.value(QStringLiteral("gridSize")); v.isDouble() && positive(v.toDouble(), kMinGridSize, kMaxGridSize)) {
        overrides.gridSize = v.toDouble();
    }
    if (const QJsonValue v = json.value(QStringLiteral("gridStep")); v.isDouble() && positive(v.toDouble(), kMinGridStep, kMaxGridStep)) {
        overrides.gridStep = v.toDouble();
    }
    if (const QJsonValue v = json.value(QStringLiteral("background")); v.isString()) {
        const QColor color = QColor::fromString(v.toString());
        if (color.isValid()) overrides.background = color;
    }
    if (const QJsonValue v = json.value(QStringLiteral("selectionStyle")); v.isString()) {
        overrides.selectionStyle = selectionStyleFromName(v.toString());
    }
    if (const QJsonValue v = json.value(QStringLiteral("selectionColor")); v.isString()) {
        const QColor color = QColor::fromString(v.toString());
        if (color.isValid()) overrides.selectionColor = color;
    }
    if (const QJsonValue v = json.value(QStringLiteral("leadColor")); v.isString()) {
        const QColor color = QColor::fromString(v.toString());
        if (color.isValid()) overrides.leadColor = color;
    }
    if (const QJsonValue v = json.value(QStringLiteral("selectionWidth")); v.isDouble()) {
        const double width = v.toDouble();
        if (width == std::floor(width) && width >= kMinSelectionWidth && width <= kMaxSelectionWidth) {
            overrides.selectionWidth = static_cast<int>(width);
        }
    }
    if (const QJsonValue v = json.value(QStringLiteral("shading")); v.isString()) {
        overrides.shading = shadingModeFromName(v.toString());
    }
    if (const QJsonValue v = json.value(QStringLiteral("aov")); v.isString()) {
        const std::string name = v.toString().toStdString();
        if (!name.empty() && name != "color") overrides.aov = name;
    }
    if (const QJsonValue v = json.value(QStringLiteral("complexity")); v.isString()) {
        overrides.complexity = complexityFromName(v.toString());
    }
    if (const QJsonValue v = json.value(QStringLiteral("lightGizmos")); v.isString()) {
        overrides.lightGizmos = gizmoDisplayFromName(v.toString());
    }
    if (const QJsonValue v = json.value(QStringLiteral("cameraGizmos")); v.isString()) {
        overrides.cameraGizmos = gizmoDisplayFromName(v.toString());
    }
    if (const QJsonValue v = json.value(QStringLiteral("colorView")); v.isString() && !v.toString().isEmpty()) {
        overrides.colorView = v.toString().toStdString();
    }
    for (const Switch& toggle : kSwitches) {
        if (const QJsonValue v = json.value(QLatin1String(toggle.name)); v.isBool()) overrides.*toggle.override = v.toBool();
    }
    for (const Number& number : kNumbers) {
        if (const QJsonValue v = json.value(QLatin1String(number.name));
            v.isDouble() && v.toDouble() >= number.minimum && v.toDouble() <= number.maximum) {
            overrides.*number.override = v.toDouble();
        }
    }
    if (const QJsonValue v = json.value(QStringLiteral("resolution")); v.isString() && validResolution(v.toString().toStdString())) {
        overrides.resolution = v.toString().toStdString();
    }
    if (const QJsonValue v = json.value(QStringLiteral("renderScale")); v.isDouble() && isRenderScale(v.toInt())) {
        overrides.renderScale = v.toInt();
    }
    if (const QJsonValue v = json.value(QStringLiteral("cameraNavigation")); v.isString()) {
        overrides.cameraNavigation = cameraNavigationName(v.toString());
    }
    return overrides;
}

}  // namespace usdcc::usd
