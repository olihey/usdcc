// The viewport's grid and background (docs/done/VIEWPORT_GRID.md) and selection style
// (docs/done/VIEWPORT_SELECTION.md): the Settings > Viewport defaults, a viewport's own
// overrides of them (kept when a default changes, followed otherwise), the options menu
// and the Display dialog, and the overrides
// carried by a duplicate and a session. The viewports are never shown, so nothing here
// needs a GL context. Runs in usdcc_ui_tests (offscreen).
#include <pxr/base/tf/setenv.h>
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/core/settings.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/color_management.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_display.h"
#include "usdcc/usd/viewport_render_params.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMenu>
#include <QComboBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolButton>

#include <pxr/usd/usdGeom/tokens.h>

#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using usdcc::core::Settings;
using usdcc::usd::SelectionStyle;
using usdcc::usd::ViewportDisplayOverrides;
using usdcc::usd::ViewportViewPanel;

namespace {
QAction* menuAction(QMenu& menu, const QString& name) {
    for (QAction* action : menu.actions()) {
        if (action->objectName() == name) return action;
    }
    return nullptr;
}
}  // namespace

USDCC_TEST(viewport_renderer_setting) {
    TestSettings testSettings;
    Settings& settings = Settings::instance();
    const PXR_NS::TfToken storm("HdStormRendererPlugin");
    CHECK(usdcc::usd::defaultViewportRenderer() == storm, "Storm before the setting is defined");
    usdcc::usd::defineViewportRendererSetting();
    const usdcc::core::SettingDefinition* definition = settings.definition(usdcc::usd::kViewportRendererKey);
    CHECK(definition && definition->category == "Viewport", "defined on the Viewport page");
    if (!definition) return;
    CHECK(usdcc::usd::defaultViewportRenderer() == storm, "Storm by default");
    CHECK(!settings.setValue(usdcc::usd::kViewportRendererKey, std::string("No Such Renderer")),
          "a renderer OpenUSD doesn't know isn't a choice");
    // Another delegate, where the tests have one (Embree, a pack's).
    for (const std::string& name : definition->choices) {
        if (name == std::get<std::string>(definition->defaultValue)) continue;
        CHECK(settings.setValue(usdcc::usd::kViewportRendererKey, name), "another delegate");
        CHECK(usdcc::usd::defaultViewportRenderer() != storm, "new viewports start with it");
        // HD_DEFAULT_RENDERER comes before the setting, by id or by display name.
        const std::string stormName = std::get<std::string>(definition->defaultValue);
        PXR_NS::TfSetenv("HD_DEFAULT_RENDERER", "HdStormRendererPlugin");
        CHECK(usdcc::usd::defaultViewportRenderer() == storm, "HD_DEFAULT_RENDERER's id over the setting");
        PXR_NS::TfSetenv("HD_DEFAULT_RENDERER", stormName);
        CHECK(usdcc::usd::defaultViewportRenderer() == storm, "HD_DEFAULT_RENDERER's display name over the setting");
        PXR_NS::TfSetenv("HD_DEFAULT_RENDERER", "No Such Renderer");
        CHECK(usdcc::usd::defaultViewportRenderer() != storm, "one it doesn't know leaves the setting");
        PXR_NS::TfUnsetenv("HD_DEFAULT_RENDERER");
        break;
    }
}

USDCC_TEST(viewport_display_settings) {
    TestSettings testSettings;
    usdcc::usd::defineViewportDisplaySettings();
    Settings& settings = Settings::instance();
    CHECK(settings.contains(usdcc::usd::kViewportShowGridKey) && settings.contains(usdcc::usd::kViewportGridSizeKey) &&
              settings.contains(usdcc::usd::kViewportGridStepKey) && settings.contains(usdcc::usd::kViewportBackgroundKey),
          "the four settings are defined");
    CHECK(settings.definition(usdcc::usd::kViewportBackgroundKey)->category == "Viewport", "on the Viewport page");
    const auto defaults = usdcc::usd::defaultViewportDisplay();
    CHECK(defaults == usdcc::usd::HydraViewportWindow::DisplayOptions{}, "the built-in defaults: grid on, 20 by 1, #1c1c1e");
    CHECK(!settings.setValue(usdcc::usd::kViewportGridStepKey, 0.0), "a step of 0 doesn't fit");
    CHECK(settings.setValue(usdcc::usd::kViewportBackgroundKey, std::string("#336699")), "a color");
    CHECK(usdcc::usd::defaultViewportDisplay().background == QColor(0x33, 0x66, 0x99), "the default follows its setting");

    // The selection's three.
    CHECK(settings.contains(usdcc::usd::kViewportSelectionStyleKey) && settings.contains(usdcc::usd::kViewportSelectionColorKey) &&
              settings.contains(usdcc::usd::kViewportSelectionWidthKey),
          "the selection settings are defined");
    CHECK(defaults.selectionStyle == SelectionStyle::Outline && defaults.selectionColor == QColor("#ffa600") &&
              defaults.selectionWidth == 2,
          "Outline, orange, 2px by default");
    CHECK(settings.definition(usdcc::usd::kViewportSelectionStyleKey)->defaultValue ==
              usdcc::core::SettingValue(std::string("Outline")),
          "and the setting's default is Outline");
    CHECK(settings.definition(usdcc::usd::kViewportSelectionStyleKey)->choices ==
              std::vector<std::string>({"Solid", "Outline", "Wireframe"}),
          "the style's choices");
    CHECK(settings.setValue(usdcc::usd::kViewportSelectionStyleKey, std::string("Wireframe")), "a style");
    CHECK(!settings.setValue(usdcc::usd::kViewportSelectionStyleKey, std::string("Dotted")), "not a style");
    CHECK(!settings.setValue(usdcc::usd::kViewportSelectionWidthKey, 9), "a width over 8 doesn't fit");
    CHECK(settings.setValue(usdcc::usd::kViewportSelectionWidthKey, 5), "a width");
    CHECK(settings.setValue(usdcc::usd::kViewportSelectionColorKey, std::string("#33ccff")), "a selection color");
    const auto selection = usdcc::usd::defaultViewportDisplay();
    CHECK(selection.selectionStyle == SelectionStyle::Wireframe && selection.selectionWidth == 5 &&
              selection.selectionColor == QColor("#33ccff"),
          "the defaults follow their settings");
}

USDCC_TEST(viewport_selection_style_names) {
    for (SelectionStyle style : {SelectionStyle::Solid, SelectionStyle::Outline, SelectionStyle::Wireframe}) {
        CHECK(usdcc::usd::selectionStyleFromName(QString::fromLatin1(usdcc::usd::selectionStyleName(style))) == style,
              "%s round trips", usdcc::usd::selectionStyleName(style));
        CHECK(usdcc::usd::selectionStyleFromName(usdcc::usd::selectionStyleLabel(style)) == style,
              "and its label (the setting's value) reads back");
    }
    CHECK(!usdcc::usd::selectionStyleFromName(QStringLiteral("dotted")), "not a style");
}

USDCC_TEST(viewport_display_overrides_json) {
    ViewportDisplayOverrides overrides;
    CHECK(overrides.isEmpty() && overrides.toJson().isEmpty(), "none: nothing saved");
    overrides.gridStep = 0.5;
    overrides.background = QColor(Qt::white);
    const QJsonObject json = overrides.toJson();
    CHECK(json.size() == 2 && json.value("background").toString() == "#ffffff", "only what's set");
    CHECK(ViewportDisplayOverrides::fromJson(json) == overrides, "round trip");
    const ViewportDisplayOverrides bad = ViewportDisplayOverrides::fromJson(
        QJsonObject{{"showGrid", "yes"}, {"gridSize", -3.0}, {"gridStep", 0.0}, {"background", "not a color"}});
    CHECK(bad.isEmpty(), "what doesn't fit is ignored");
    usdcc::usd::HydraViewportWindow::DisplayOptions defaults;
    const auto applied = overrides.applyTo(defaults);
    CHECK(applied.gridStep == 0.5 && applied.background == QColor(Qt::white) && applied.gridSize == defaults.gridSize &&
              applied.showGrid == defaults.showGrid,
          "applied over the defaults");

    // The selection's.
    ViewportDisplayOverrides selection;
    selection.selectionStyle = SelectionStyle::Outline;
    selection.selectionColor = QColor("#33ccff");
    selection.selectionWidth = 3;
    CHECK(!selection.isEmpty(), "selection overrides aren't none");
    const QJsonObject selectionJson = selection.toJson();
    CHECK(selectionJson.value("selectionStyle").toString() == "outline" && selectionJson.value("selectionColor").toString() == "#33ccff" &&
              selectionJson.value("selectionWidth").toInt() == 3,
          "saved as named");
    CHECK(ViewportDisplayOverrides::fromJson(selectionJson) == selection, "selection round trip");
    const ViewportDisplayOverrides badSelection = ViewportDisplayOverrides::fromJson(
        QJsonObject{{"selectionStyle", "dotted"}, {"selectionColor", "nope"}, {"selectionWidth", 9}});
    CHECK(badSelection.isEmpty(), "a style, color or width that doesn't fit is ignored");
    CHECK(ViewportDisplayOverrides::fromJson(QJsonObject{{"selectionWidth", 2.5}}).isEmpty(), "a width is whole");
    const auto selectionApplied = selection.applyTo(defaults);
    CHECK(selectionApplied.selectionStyle == SelectionStyle::Outline && selectionApplied.selectionWidth == 3 &&
              selectionApplied.background == defaults.background,
          "selection applied over the defaults");
}

USDCC_TEST(viewport_display_panel) {
    TestSettings testSettings;
    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       dir.filePath(QStringLiteral("ui.ini")));
    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    Settings& settings = Settings::instance();
    auto* window = panel->hydraWindow();

    CHECK(panel->displayOverrides().isEmpty(), "a new viewport overrides nothing");
    CHECK(window->displayOptions() == usdcc::usd::defaultViewportDisplay(), "and shows the defaults");

    // Not overridden: follows the setting.
    settings.setValue(usdcc::usd::kViewportGridSizeKey, 50.0);
    settings.setValue(usdcc::usd::kViewportBackgroundKey, std::string("#202830"));
    CHECK(window->displayOptions().gridSize == 50.0 && window->displayOptions().background == QColor("#202830"),
          "a changed default reaches the viewport");

    // Overridden: kept, whatever the setting becomes.
    int changes = 0;
    QObject::connect(panel.get(), &ViewportViewPanel::displayChanged, [&changes]() { ++changes; });
    ViewportDisplayOverrides overrides;
    overrides.gridSize = 5.0;
    overrides.background = QColor("#ff0000");
    panel->setDisplayOverrides(overrides);
    CHECK(changes == 1, "displayChanged() fired: %d", changes);
    settings.setValue(usdcc::usd::kViewportGridSizeKey, 70.0);
    settings.setValue(usdcc::usd::kViewportGridStepKey, 2.0);
    CHECK(window->displayOptions().gridSize == 5.0 && window->displayOptions().background == QColor("#ff0000"),
          "an override stays");
    CHECK(window->displayOptions().gridStep == 2.0, "the step, not overridden, follows");

    // The options menu (populateOptionsMenu() is protected: reached through a subclass).
    struct Opener : ViewportViewPanel {
        static void populate(ViewportViewPanel* p, QMenu* m) { (p->*(&Opener::populateOptionsMenu))(m); }
    };
    {
        QMenu menu;
        Opener::populate(panel.get(), &menu);
        QAction* showGrid = menuAction(menu, "showGridAction");
        QAction* defaults = menuAction(menu, "displayDefaultsAction");
        CHECK(showGrid && showGrid->isCheckable() && showGrid->isChecked(), "Show Grid, ticked");
        CHECK(defaults && defaults->isEnabled(), "Use Settings Defaults, there's something to drop");
        if (showGrid) showGrid->trigger();
        CHECK(panel->displayOverrides().showGrid == false && !window->displayOptions().showGrid, "Show Grid turns it off here");
        settings.setValue(usdcc::usd::kViewportShowGridKey, true);
        CHECK(!window->displayOptions().showGrid, "and it stays off");

        // The Selection submenu: radio entries, Outline (the default) ticked, a choice overrides.
        QMenu* selection = menu.findChild<QMenu*>("selectionStyleMenu");
        CHECK(selection && selection->actions().size() == 3, "a Selection submenu with three styles");
        QAction* solid = menuAction(*selection, "selectionStyle_solid");
        QAction* outline = menuAction(*selection, "selectionStyle_outline");
        CHECK(outline && outline->isChecked() && solid && !solid->isChecked(), "Outline ticked");
        if (solid) solid->trigger();
        CHECK(panel->displayOverrides().selectionStyle == SelectionStyle::Solid &&
                  window->displayOptions().selectionStyle == SelectionStyle::Solid,
              "Solid chosen here");
        settings.setValue(usdcc::usd::kViewportSelectionStyleKey, std::string("Wireframe"));
        CHECK(window->displayOptions().selectionStyle == SelectionStyle::Solid, "and it stays");
        settings.setValue(usdcc::usd::kViewportSelectionColorKey, std::string("#00ff00"));
        CHECK(window->displayOptions().selectionColor == QColor("#00ff00"), "the color, not overridden, follows");
    }

    // Duplicate and session carry the overrides.
    std::unique_ptr<usdcc::ui::ViewPanel> copy(panel->duplicate());
    auto* viewportCopy = static_cast<ViewportViewPanel*>(copy.get());
    CHECK(viewportCopy->displayOverrides() == panel->displayOverrides(), "the duplicate has the same overrides");
    CHECK(viewportCopy->hydraWindow()->displayOptions() == window->displayOptions(), "and shows the same");
    const QJsonObject state = panel->saveSessionState();
    CHECK(state.contains("display"), "the session has them");
    auto restored = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    restored->restoreSessionState(state);
    CHECK(restored->displayOverrides() == panel->displayOverrides(), "a restored viewport has them back");
    restored->restoreSessionState(QJsonObject{});
    CHECK(restored->displayOverrides().isEmpty(), "an older session without them: none");

    // The dialog: an edit overrides; Default drops it.
    QDialog* dialog = panel->showDisplayDialog();
    CHECK(dialog && dialog == panel->showDisplayDialog(), "one dialog per viewport");
    auto* step = dialog->findChild<QDoubleSpinBox*>("displayGridStep");
    auto* resetStep = dialog->findChild<QToolButton*>("resetGridStep");
    auto* resetSize = dialog->findChild<QToolButton*>("resetGridSize");
    auto* showGrid = dialog->findChild<QCheckBox*>("displayShowGrid");
    CHECK(step && resetStep && resetSize && showGrid, "the dialog's editors");
    {
        // Enter in a spin box must not reach a button: no default, none that becomes one.
        bool anyDefault = false;
        for (QPushButton* button : dialog->findChildren<QPushButton*>()) {
            anyDefault = anyDefault || button->isDefault() || button->autoDefault();
        }
        CHECK(!anyDefault, "no default button: Enter doesn't open the color picker");
        if (step && !anyDefault) {  // with a default button, Enter would block in the picker's exec()
            const bool wasVisible = dialog->isVisible();
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(step, &enter);
            CHECK(dialog->isVisible() == wasVisible, "Enter in Grid step leaves the dialog as it was");
        }
    }
    if (step && resetStep && resetSize && showGrid) {
        CHECK(step->value() == 2.0 && !resetStep->isEnabled() && resetSize->isEnabled() && !showGrid->isChecked(),
              "it shows the viewport's values, Default where overridden");
        step->setValue(0.25);
        CHECK(panel->displayOverrides().gridStep == 0.25 && window->displayOptions().gridStep == 0.25, "an edit overrides");
        CHECK(resetStep->isEnabled(), "Reset enables");
        resetSize->click();
        CHECK(!panel->displayOverrides().gridSize && window->displayOptions().gridSize == 70.0,
              "Default drops the override: the setting's 70 again");
        panel->setDisplayOverrides({});
        CHECK(showGrid->isChecked() && step->value() == 2.0, "the dialog follows a change made elsewhere");
    }
    auto* style = dialog->findChild<QComboBox*>("displaySelectionStyle");
    auto* width = dialog->findChild<QSpinBox*>("displaySelectionWidth");
    auto* resetStyle = dialog->findChild<QToolButton*>("resetSelectionStyle");
    auto* resetWidth = dialog->findChild<QToolButton*>("resetSelectionWidth");
    CHECK(style && width && resetStyle && resetWidth && dialog->findChild<QPushButton*>("displaySelectionColor"),
          "the selection rows");
    if (style && width && resetStyle && resetWidth) {
        CHECK(style->currentText() == "Wireframe" && !resetStyle->isEnabled() && width->isEnabled(),
              "the setting's style, not overridden; the width is used");
        style->setCurrentIndex(style->findText("Solid"));
        CHECK(panel->displayOverrides().selectionStyle == SelectionStyle::Solid && resetStyle->isEnabled(), "a style overrides");
        CHECK(!width->isEnabled(), "Solid has no lines: no width");
        style->setCurrentIndex(style->findText("Outline"));
        width->setValue(6);
        CHECK(panel->displayOverrides().selectionWidth == 6 && window->displayOptions().selectionWidth == 6 && resetWidth->isEnabled(),
              "a width overrides");
        resetWidth->click();
        CHECK(!panel->displayOverrides().selectionWidth && width->value() == 2, "Default: the setting's width again");
        resetStyle->click();
        CHECK(!panel->displayOverrides().selectionStyle && style->currentText() == "Wireframe", "Default: the setting's style");
    }
    CHECK(dialog->windowTitle().startsWith("Viewport Display"), "the dialog is Display now");
    dialog->close();
}

// How Hydra draws the stage (docs/done/VIEWPORT_DISPLAY.md): shading, complexity, purposes,
// materials, culling, dome light textures and lights.
USDCC_TEST(viewport_draw_settings) {
    TestSettings testSettings;
    usdcc::usd::defineViewportDisplaySettings();
    Settings& settings = Settings::instance();
    for (const char* key : {usdcc::usd::kViewportComplexityKey, usdcc::usd::kViewportShowGuidesKey,
                            usdcc::usd::kViewportShowProxyKey, usdcc::usd::kViewportShowRenderKey,
                            usdcc::usd::kViewportCullBackfacesKey, usdcc::usd::kViewportSceneLightsKey,
                            usdcc::usd::kViewportCameraLightKey, usdcc::usd::kViewportDomeLightKey,
                            usdcc::usd::kViewportLightGizmosKey, usdcc::usd::kViewportCameraGizmosKey}) {
        CHECK(settings.contains(key) && usdcc::usd::isViewportDisplayKey(key), "%s is a viewport setting", key);
    }
    CHECK(!settings.contains("Viewport/shading") && !settings.contains("Viewport/sceneMaterials") &&
              !settings.contains("Viewport/domeLightTextures"),
          "shading, scene materials and dome textures have no Settings default");
    CHECK(!usdcc::usd::isViewportDisplayKey("Viewport/other"), "another key isn't one");
    CHECK(settings.definition(usdcc::usd::kViewportComplexityKey)->choices ==
              std::vector<std::string>({"Low", "Medium", "High", "Very High"}),
          "the complexities");

    const auto builtIn = usdcc::usd::defaultViewportDisplay();
    CHECK(builtIn.shading == usdcc::usd::ShadingMode::SmoothShaded && builtIn.complexity == usdcc::usd::Complexity::Low &&
              !builtIn.showGuides && builtIn.showProxy && !builtIn.showRender && builtIn.sceneMaterials &&
              !builtIn.cullBackfaces && builtIn.domeLightTextures && builtIn.sceneLights && builtIn.cameraLight &&
              !builtIn.domeLight,
          "usdview's defaults: smooth, low, proxy only, materials, scene and camera lights");
    CHECK(builtIn.lightGizmos == usdcc::usd::GizmoDisplay::On && builtIn.cameraGizmos == usdcc::usd::GizmoDisplay::On,
          "the lights' and cameras' gizmos are all drawn unless set otherwise");
    CHECK(settings.definition(usdcc::usd::kViewportLightGizmosKey)->choices ==
              std::vector<std::string>({"Off", "Selected Only", "On"}),
          "the gizmos' choices");

    settings.setValue(usdcc::usd::kViewportComplexityKey, std::string("Very High"));
    settings.setValue(usdcc::usd::kViewportShowRenderKey, true);
    settings.setValue(usdcc::usd::kViewportShowProxyKey, false);
    settings.setValue(usdcc::usd::kViewportCullBackfacesKey, true);
    settings.setValue(usdcc::usd::kViewportCameraLightKey, false);
    settings.setValue(usdcc::usd::kViewportDomeLightKey, true);
    settings.setValue(usdcc::usd::kViewportLightGizmosKey, std::string("Off"));
    settings.setValue(usdcc::usd::kViewportCameraGizmosKey, std::string("Selected Only"));
    const auto set = usdcc::usd::defaultViewportDisplay();
    CHECK(set.complexity == usdcc::usd::Complexity::VeryHigh && set.showRender && !set.showProxy && set.cullBackfaces &&
              !set.cameraLight && set.domeLight && set.lightGizmos == usdcc::usd::GizmoDisplay::Off &&
              set.cameraGizmos == usdcc::usd::GizmoDisplay::Selected,
          "the defaults follow their settings");
}

USDCC_TEST(viewport_shading_and_complexity_names) {
    for (usdcc::usd::ShadingMode shading : usdcc::usd::kShadingModes) {
        CHECK(usdcc::usd::shadingModeFromName(QString::fromLatin1(usdcc::usd::shadingModeName(shading))) == shading,
              "%s round trips", usdcc::usd::shadingModeName(shading));
        CHECK(usdcc::usd::shadingModeFromName(usdcc::usd::shadingModeLabel(shading)) == shading, "and its label");
    }
    for (usdcc::usd::Complexity complexity : usdcc::usd::kComplexities) {
        CHECK(usdcc::usd::complexityFromName(QString::fromLatin1(usdcc::usd::complexityName(complexity))) == complexity,
              "%s round trips", usdcc::usd::complexityName(complexity));
        CHECK(usdcc::usd::complexityFromName(usdcc::usd::complexityLabel(complexity)) == complexity, "and its label");
    }
    for (usdcc::usd::GizmoDisplay display : usdcc::usd::kGizmoDisplays) {
        CHECK(usdcc::usd::gizmoDisplayFromName(QString::fromLatin1(usdcc::usd::gizmoDisplayName(display))) == display,
              "%s round trips", usdcc::usd::gizmoDisplayName(display));
        CHECK(usdcc::usd::gizmoDisplayFromName(usdcc::usd::gizmoDisplayLabel(display)) == display, "and its label");
    }
    CHECK(!usdcc::usd::shadingModeFromName("points") && !usdcc::usd::complexityFromName("extreme") &&
              !usdcc::usd::gizmoDisplayFromName("sometimes"),
          "not one");
}

USDCC_TEST(viewport_draw_overrides_json) {
    ViewportDisplayOverrides overrides;
    overrides.shading = usdcc::usd::ShadingMode::HiddenLine;
    overrides.complexity = usdcc::usd::Complexity::High;
    overrides.showGuides = true;
    overrides.sceneMaterials = false;
    overrides.domeLight = true;
    overrides.lightGizmos = usdcc::usd::GizmoDisplay::Selected;
    overrides.cameraGizmos = usdcc::usd::GizmoDisplay::Off;
    const QJsonObject json = overrides.toJson();
    CHECK(json.size() == 7 && json.value("shading").toString() == "hiddenLine" &&
              json.value("complexity").toString() == "high" && json.value("showGuides").toBool() &&
              !json.value("sceneMaterials").toBool(true) && json.value("domeLight").toBool() &&
              json.value("lightGizmos").toString() == "selected" && json.value("cameraGizmos").toString() == "off",
          "saved as named");
    CHECK(ViewportDisplayOverrides::fromJson(json) == overrides, "round trip");
    const ViewportDisplayOverrides bad = ViewportDisplayOverrides::fromJson(
        QJsonObject{{"shading", "points"}, {"complexity", 3}, {"showGuides", "yes"}, {"cameraLight", 1}, {"lightGizmos", true}, {"cameraGizmos", "sometimes"}});
    CHECK(bad.isEmpty(), "what doesn't fit is ignored");
    const auto applied = overrides.applyTo({});
    CHECK(applied.shading == usdcc::usd::ShadingMode::HiddenLine && applied.complexity == usdcc::usd::Complexity::High &&
              applied.showGuides && !applied.sceneMaterials && applied.domeLight && applied.showProxy && applied.cameraLight &&
              applied.lightGizmos == usdcc::usd::GizmoDisplay::Selected && applied.cameraGizmos == usdcc::usd::GizmoDisplay::Off,
          "applied over the defaults, the rest kept");
}

USDCC_TEST(viewport_render_params) {
    using usdcc::usd::ShadingMode;
    usdcc::usd::HydraViewportWindow::DisplayOptions display;
    display.shading = ShadingMode::FlatShaded;
    display.complexity = usdcc::usd::Complexity::Medium;
    display.showGuides = true;
    display.showProxy = false;
    display.showRender = true;
    display.sceneMaterials = false;
    display.cullBackfaces = true;
    display.sceneLights = false;
    const auto params = usdcc::usd::viewportRenderParams(display, display.shading);
    CHECK(params.drawMode == PXR_NS::UsdImagingGLDrawMode::DRAW_SHADED_FLAT, "the draw mode");
    CHECK(std::abs(params.complexity - 1.1f) < 1e-6f, "Medium is 1.1");
    CHECK(params.showGuides && !params.showProxy && params.showRender, "the purposes");
    CHECK(!params.enableSceneMaterials && !params.enableSceneLights, "materials and scene lights off");
    CHECK(params.cullStyle == PXR_NS::UsdImagingGLCullStyle::CULL_STYLE_BACK_UNLESS_DOUBLE_SIDED, "culling");
    CHECK(usdcc::usd::drawModeFor(ShadingMode::HiddenLine) == PXR_NS::UsdImagingGLDrawMode::DRAW_WIREFRAME &&
              usdcc::usd::drawModeFor(ShadingMode::WireframeOnShaded) ==
                  PXR_NS::UsdImagingGLDrawMode::DRAW_WIREFRAME_ON_SURFACE,
          "the line modes' draw modes");
    CHECK(usdcc::usd::effectiveShading(display, PXR_NS::TfToken("HdStormRendererPlugin")) == ShadingMode::FlatShaded &&
              usdcc::usd::effectiveShading(display, PXR_NS::TfToken()) == ShadingMode::FlatShaded,
          "Storm (and no renderer yet) draws the mode");
    CHECK(usdcc::usd::effectiveShading(display, PXR_NS::TfToken("HdEmbreeRendererPlugin")) == ShadingMode::SmoothShaded,
          "another renderer is smooth shaded");
    CHECK(usdcc::usd::viewportPurposes(display) == PXR_NS::TfTokenVector({PXR_NS::UsdGeomTokens->default_,
                                                                          PXR_NS::UsdGeomTokens->guide,
                                                                          PXR_NS::UsdGeomTokens->render}),
          "the purposes for bounds");
}

USDCC_TEST(viewport_draw_panel) {
    TestSettings testSettings;
    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       dir.filePath(QStringLiteral("ui.ini")));
    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    Settings& settings = Settings::instance();
    auto* window = panel->hydraWindow();

    // A setting reaches a viewport that doesn't override it.
    settings.setValue(usdcc::usd::kViewportShowGuidesKey, true);
    settings.setValue(usdcc::usd::kViewportComplexityKey, std::string("High"));
    CHECK(window->displayOptions().showGuides && window->displayOptions().complexity == usdcc::usd::Complexity::High,
          "purposes and complexity follow Settings");

    struct Opener : ViewportViewPanel {
        static void populate(ViewportViewPanel* p, QMenu* m) { (p->*(&Opener::populateOptionsMenu))(m); }
    };
    {
        QMenu menu;
        Opener::populate(panel.get(), &menu);
        QMenu* shading = menu.findChild<QMenu*>("shadingMenu");
        CHECK(shading && shading->actions().size() == 5 && shading->isEnabled(), "Shading: five modes, Storm draws them");
        QAction* smooth = shading ? menuAction(*shading, "shading_smooth") : nullptr;
        QAction* hidden = shading ? menuAction(*shading, "shading_hiddenLine") : nullptr;
        CHECK(smooth && smooth->isChecked() && hidden && !hidden->isChecked(), "Smooth Shaded ticked");
        if (hidden) hidden->trigger();
        CHECK(panel->displayOverrides().shading == usdcc::usd::ShadingMode::HiddenLine &&
                  window->displayOptions().shading == usdcc::usd::ShadingMode::HiddenLine,
              "Hidden Line chosen here");

        QMenu* complexity = menu.findChild<QMenu*>("complexityMenu");
        QAction* high = complexity ? menuAction(*complexity, "complexity_high") : nullptr;
        QAction* low = complexity ? menuAction(*complexity, "complexity_low") : nullptr;
        CHECK(complexity && complexity->actions().size() == 4 && high && high->isChecked(),
              "Complexity: the setting's High");
        if (low) low->trigger();
        CHECK(panel->displayOverrides().complexity == usdcc::usd::Complexity::Low, "Low chosen here");

        QMenu* purposes = menu.findChild<QMenu*>("purposesMenu");
        QAction* guides = purposes ? menuAction(*purposes, "showGuidesAction") : nullptr;
        QAction* proxy = purposes ? menuAction(*purposes, "showProxyAction") : nullptr;
        CHECK(guides && guides->isChecked() && proxy && proxy->isChecked() && menuAction(*purposes, "showRenderAction"),
              "Purposes: Guide (the setting's) and Proxy ticked");
        if (guides) guides->trigger();
        CHECK(panel->displayOverrides().showGuides == false && !window->displayOptions().showGuides, "guides off here");

        QMenu* lights = menu.findChild<QMenu*>("lightsMenu");
        QAction* dome = lights ? menuAction(*lights, "domeLightAction") : nullptr;
        QAction* scene = lights ? menuAction(*lights, "sceneLightsAction") : nullptr;
        QAction* camera = lights ? menuAction(*lights, "cameraLightAction") : nullptr;
        // The three lights of the frame, a separator, and the stage's lights drawn as gizmos:
        // Off, Selected Only, On.
        QMenu* lightGizmos = lights ? lights->findChild<QMenu*>("lightGizmosMenu") : nullptr;
        QAction* lightsOn = lightGizmos ? menuAction(*lightGizmos, "lightGizmos_on") : nullptr;
        QAction* lightsSelected = lightGizmos ? menuAction(*lightGizmos, "lightGizmos_selected") : nullptr;
        CHECK(lights && lights->actions().size() == 5 && dome && !dome->isChecked() && scene && scene->isChecked() &&
                  camera && camera->isChecked() && lightGizmos && lightGizmos->actions().size() == 3 && lightsOn &&
                  lightsOn->isChecked() && menuAction(*lightGizmos, "lightGizmos_off"),
              "Lights: scene and camera on, dome off, the gizmos On");
        if (dome) dome->trigger();
        CHECK(window->displayOptions().domeLight, "the dome light on here");
        if (lightsSelected) lightsSelected->trigger();
        CHECK(panel->displayOverrides().lightGizmos == usdcc::usd::GizmoDisplay::Selected &&
                  window->displayOptions().lightGizmos == usdcc::usd::GizmoDisplay::Selected,
              "the lights' gizmos only when selected here");

        QMenu* cameraGizmos = menu.findChild<QMenu*>("cameraGizmosMenu");
        QAction* camerasOn = cameraGizmos ? menuAction(*cameraGizmos, "cameraGizmos_on") : nullptr;
        QAction* camerasOff = cameraGizmos ? menuAction(*cameraGizmos, "cameraGizmos_off") : nullptr;
        CHECK(camerasOn && camerasOn->isChecked() && camerasOff && !camerasOff->isChecked(), "Camera Gizmos: On");
        if (camerasOff) camerasOff->trigger();
        CHECK(panel->displayOverrides().cameraGizmos == usdcc::usd::GizmoDisplay::Off &&
                  window->displayOptions().cameraGizmos == usdcc::usd::GizmoDisplay::Off,
              "the cameras' gizmos off here");

        QAction* materials = menuAction(menu, "sceneMaterialsAction");
        QAction* cull = menuAction(menu, "cullBackfacesAction");
        QAction* textures = menuAction(menu, "domeLightTexturesAction");
        CHECK(materials && materials->isChecked() && cull && !cull->isChecked() && textures && textures->isChecked(),
              "the three switches");
        if (materials) materials->trigger();
        if (textures) textures->trigger();
        CHECK(!window->displayOptions().sceneMaterials && !window->isDomeLightVisible(), "materials and dome maps off here");
    }

    // Another renderer: no shading modes.
    window->setRendererPlugin(PXR_NS::TfToken("HdEmbreeRendererPlugin"));
    {
        QMenu menu;
        Opener::populate(panel.get(), &menu);
        QMenu* shading = menu.findChild<QMenu*>("shadingMenu");
        CHECK(shading && !shading->isEnabled(), "Shading greyed out for Embree");
    }
    window->setRendererPlugin(PXR_NS::TfToken("HdStormRendererPlugin"));

    // Duplicate and session.
    std::unique_ptr<usdcc::ui::ViewPanel> copy(panel->duplicate());
    CHECK(static_cast<ViewportViewPanel*>(copy.get())->displayOverrides() == panel->displayOverrides(),
          "the duplicate has them");
    auto restored = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    restored->restoreSessionState(panel->saveSessionState());
    CHECK(restored->displayOverrides() == panel->displayOverrides(), "and a restored session");

    // The dialog's rows.
    QDialog* dialog = panel->showDisplayDialog();
    auto* shading = dialog->findChild<QComboBox*>("displayShading");
    auto* resetShading = dialog->findChild<QToolButton*>("resetShading");
    auto* render = dialog->findChild<QCheckBox*>("displayShowRender");
    auto* resetRender = dialog->findChild<QToolButton*>("resetShowRender");
    auto* domeLight = dialog->findChild<QCheckBox*>("displayDomeLight");
    auto* resetDome = dialog->findChild<QToolButton*>("resetDomeLight");
    CHECK(shading && resetShading && render && resetRender && domeLight && resetDome &&
              dialog->findChild<QComboBox*>("displayComplexity") && dialog->findChild<QCheckBox*>("displaySceneMaterials") &&
              dialog->findChild<QCheckBox*>("displayCullBackfaces") && dialog->findChild<QCheckBox*>("displayCameraLight") &&
              dialog->findChild<QComboBox*>("displayLightGizmos") && dialog->findChild<QToolButton*>("resetLightGizmos") &&
              dialog->findChild<QComboBox*>("displayCameraGizmos") && dialog->findChild<QToolButton*>("resetCameraGizmos"),
          "the dialog's draw rows");
    if (shading && resetShading && render && resetRender && domeLight && resetDome) {
        CHECK(shading->currentText() == "Hidden Line" && resetShading->isEnabled(), "the viewport's shading, overridden");
        CHECK(resetShading->toolTip() == "Reset to the built-in value", "shading has no Settings default");
        CHECK(domeLight->isChecked() && resetDome->isEnabled() && !resetRender->isEnabled(), "the dome light, overridden");
        render->setChecked(true);
        CHECK(panel->displayOverrides().showRender == true && window->displayOptions().showRender && resetRender->isEnabled(),
              "a switch overrides");
        shading->setCurrentIndex(shading->findText("Wireframe"));
        CHECK(window->displayOptions().shading == usdcc::usd::ShadingMode::Wireframe, "a choice overrides");
        resetShading->click();
        CHECK(!panel->displayOverrides().shading && shading->currentText() == "Smooth Shaded", "Default: the built-in one");
        resetDome->click();
        CHECK(!domeLight->isChecked(), "Default: the setting's off");
        panel->setDisplayOverrides({});
        CHECK(!render->isChecked() && !resetRender->isEnabled(), "the dialog follows a change made elsewhere");
    }

    // The view transform row (docs/done/COLOR_MANAGEMENT.md §3.3).
    auto* views = dialog->findChild<QComboBox*>("displayColorView");
    auto* resetView = dialog->findChild<QToolButton*>("resetColorView");
    CHECK(views && resetView, "the view transform row");
    if (views && resetView) {
        usdcc::usd::ColorManagement& color = usdcc::usd::ColorManagement::instance();
        color.unload();
        panel->setDisplayOverrides({});
        CHECK(views->count() == 2 && views->currentText() == "sRGB" && !resetView->isEnabled(),
              "no config: sRGB, the default, or Raw: %d %s", views->count(), qPrintable(views->currentText()));
        views->setCurrentIndex(views->findText("Raw"));
        CHECK(panel->displayOverrides().colorView == std::string("Raw") && resetView->isEnabled(), "picking Raw overrides");
        resetView->click();
        CHECK(!panel->displayOverrides().colorView && views->currentText() == "sRGB", "Default drops it");
        if (color.load(usdcc::usd::kDefaultColorConfig)) {
            ViewportDisplayOverrides aces;
            aces.colorView = "ACES 1.0 - SDR Video";
            panel->setDisplayOverrides(aces);
            CHECK(views->findText("Un-tone-mapped") >= 0 && views->findText("Raw") >= 0,
                  "with a config: the display's views");
            CHECK(views->currentText() == "ACES 1.0 - SDR Video" && resetView->isEnabled(),
                  "the viewport's own, overridden: %s", qPrintable(views->currentText()));
            resetView->click();
            CHECK(views->currentText() == "Un-tone-mapped" && !resetView->isEnabled(), "Default: the settings' view: %s",
                  qPrintable(views->currentText()));
            color.unload();
        } else {
            CHECK(false, "the built-in config loads: %s", color.error().c_str());
        }
    }
    dialog->close();
}

// Ambient occlusion and FXAA (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6, phase 2): Settings
// defaults, overrides from the menu and the dialog, sessions. Their frames are checked on a GPU by
// tools/hvt_frames (effects_check.py): this suite has no GL.
USDCC_TEST(viewport_effects_options) {
    TestSettings testSettings;
    usdcc::usd::defineViewportDisplaySettings();
    Settings& settings = Settings::instance();
    for (const char* key : {usdcc::usd::kViewportAmbientOcclusionKey, usdcc::usd::kViewportFxaaKey}) {
        CHECK(settings.contains(key) && usdcc::usd::isViewportDisplayKey(key), "%s is a viewport setting", key);
    }
    const auto builtIn = usdcc::usd::defaultViewportDisplay();
    CHECK(!builtIn.ambientOcclusion && !builtIn.fxaa, "both off unless asked for");
    settings.setValue(usdcc::usd::kViewportFxaaKey, true);
    CHECK(usdcc::usd::defaultViewportDisplay().fxaa && !usdcc::usd::defaultViewportDisplay().ambientOcclusion,
          "the default follows its setting");

    ViewportDisplayOverrides overrides;
    overrides.ambientOcclusion = true;
    overrides.fxaa = false;
    const QJsonObject json = overrides.toJson();
    CHECK(json.size() == 2 && json.value("ambientOcclusion").toBool() && !json.value("fxaa").toBool(true),
          "saved as named");
    CHECK(ViewportDisplayOverrides::fromJson(json) == overrides, "round trip");
    CHECK(ViewportDisplayOverrides::fromJson(QJsonObject{{"ambientOcclusion", "yes"}, {"fxaa", 1}}).isEmpty(),
          "not a bool: ignored");
    const auto applied = overrides.applyTo(usdcc::usd::defaultViewportDisplay());
    CHECK(applied.ambientOcclusion && !applied.fxaa, "an override comes before the setting");

    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       dir.filePath(QStringLiteral("ui.ini")));
    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    auto* window = panel->hydraWindow();
    CHECK(window->displayOptions().fxaa && !window->displayOptions().ambientOcclusion, "a viewport starts with Settings'");

    struct Opener : ViewportViewPanel {
        static void populate(ViewportViewPanel* p, QMenu* m) { (p->*(&Opener::populateOptionsMenu))(m); }
    };
    {
        QMenu menu;
        Opener::populate(panel.get(), &menu);
        QAction* ao = menuAction(menu, "ambientOcclusionAction");
        QAction* fxaa = menuAction(menu, "fxaaAction");
        CHECK(ao && !ao->isChecked() && fxaa && fxaa->isChecked(), "the menu's two switches, as Settings has them");
        if (ao) ao->trigger();
        if (fxaa) fxaa->trigger();
        CHECK(panel->displayOverrides().ambientOcclusion == true && panel->displayOverrides().fxaa == false &&
                  window->displayOptions().ambientOcclusion && !window->displayOptions().fxaa,
              "set here");
    }
    auto restored = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    restored->restoreSessionState(panel->saveSessionState());
    CHECK(restored->displayOverrides() == panel->displayOverrides(), "a restored session has them");

    QDialog* dialog = panel->showDisplayDialog();
    auto* aoBox = dialog->findChild<QCheckBox*>("displayAmbientOcclusion");
    auto* aoReset = dialog->findChild<QToolButton*>("resetAmbientOcclusion");
    auto* fxaaBox = dialog->findChild<QCheckBox*>("displayFxaa");
    auto* fxaaReset = dialog->findChild<QToolButton*>("resetFxaa");
    CHECK(aoBox && aoReset && fxaaBox && fxaaReset, "the dialog's rows");
    if (aoBox && aoReset && fxaaBox && fxaaReset) {
        CHECK(aoBox->isChecked() && aoReset->isEnabled() && !fxaaBox->isChecked() && fxaaReset->isEnabled(),
              "the viewport's own, overridden");
        fxaaReset->click();
        CHECK(!panel->displayOverrides().fxaa && fxaaBox->isChecked() && window->displayOptions().fxaa,
              "Default: the setting's on");
        aoBox->setChecked(false);
        CHECK(panel->displayOverrides().ambientOcclusion == false && !window->displayOptions().ambientOcclusion,
              "a checkbox overrides");
    }
    dialog->close();
}

// The AOV a viewport shows (docs/done/VIEWPORT_DISPLAY.md §8): the menu, the fallback to color for
// a renderer without it, the HUD's label, Duplicate and sessions. The frames themselves are
// checked on a GPU by tests/aov_viewport_check.py: this suite has no GL.
USDCC_TEST(viewport_aov_option) {
    TestSettings testSettings;
    usdcc::usd::defineViewportDisplaySettings();
    CHECK(usdcc::usd::defaultViewportDisplay().aov == "color", "color unless another is picked");
    ViewportDisplayOverrides overrides;
    overrides.aov = "normal";
    const QJsonObject json = overrides.toJson();
    CHECK(json.size() == 1 && json.value("aov").toString() == "normal", "saved by name");
    CHECK(ViewportDisplayOverrides::fromJson(json) == overrides, "round trip");
    CHECK(ViewportDisplayOverrides::fromJson(QJsonObject{{"aov", "color"}}).isEmpty() &&
              ViewportDisplayOverrides::fromJson(QJsonObject{{"aov", ""}}).isEmpty() &&
              ViewportDisplayOverrides::fromJson(QJsonObject{{"aov", 1}}).isEmpty(),
          "color, nothing and a number are no override");
    CHECK(usdcc::usd::aovLabel("Neye") == "Eye Normal" && usdcc::usd::aovLabel("custom") == "custom",
          "a label, else the name");

    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       dir.filePath(QStringLiteral("ui.ini")));
    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    auto* window = panel->hydraWindow();
    struct Opener : ViewportViewPanel {
        static void populate(ViewportViewPanel* p, QMenu* m) { (p->*(&Opener::populateOptionsMenu))(m); }
    };
    {
        QMenu menu;
        Opener::populate(panel.get(), &menu);
        QMenu* aovs = menu.findChild<QMenu*>("aovMenu");
        CHECK(aovs && !aovs->isEnabled(), "nothing to pick before there is a renderer");
    }

    window->setRendererPlugin(PXR_NS::TfToken("HdEmbreeRendererPlugin"));
    {
        QMenu menu;
        Opener::populate(panel.get(), &menu);
        QMenu* aovs = menu.findChild<QMenu*>("aovMenu");
        QAction* color = aovs ? menuAction(*aovs, "aov_color") : nullptr;
        QAction* normal = aovs ? menuAction(*aovs, "aov_normal") : nullptr;
        CHECK(aovs && aovs->isEnabled() && color && color->isChecked() && normal && !normal->isChecked(),
              "Embree's AOVs, color shown");
        CHECK(window->hudInput().aov.isEmpty(), "the HUD doesn't say color");
        if (normal) normal->trigger();
    }
    CHECK(panel->displayOverrides().aov == "normal" && window->shownAov() == "normal", "the normals shown");
    CHECK(window->hudInput().aov == "Normal", "and the HUD says so");

    // Storm has no `normal`: color, with the pick kept for when it's back on Embree.
    window->setRendererPlugin(PXR_NS::TfToken("HdStormRendererPlugin"));
    CHECK(window->shownAov() == "color" && window->hudInput().aov.isEmpty(), "color where the renderer hasn't it");
    {
        QMenu menu;
        panel->populateHudMenu(&menu, usdcc::usd::HudItem::Aov);
        QAction* color = menuAction(menu, "aov_color");
        CHECK(color && color->isChecked() && !menuAction(menu, "aov_normal") && menuAction(menu, "aov_depth"),
              "Storm's AOVs, color checked");
    }
    window->setRendererPlugin(PXR_NS::TfToken("HdEmbreeRendererPlugin"));
    CHECK(window->shownAov() == "normal", "back with the renderer");

    std::unique_ptr<usdcc::ui::ViewPanel> copy(panel->duplicate());
    CHECK(static_cast<ViewportViewPanel*>(copy.get())->displayOverrides().aov == "normal", "the duplicate has it");
    auto restored = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    restored->restoreSessionState(panel->saveSessionState());
    CHECK(restored->displayOverrides().aov == "normal", "and a restored session");

    // The line modes have no surfaces to show an AOV of.
    window->setRendererPlugin(PXR_NS::TfToken("HdStormRendererPlugin"));
    overrides.aov = "depth";
    overrides.shading = usdcc::usd::ShadingMode::HiddenLine;
    panel->setDisplayOverrides(overrides);
    CHECK(window->shownAov() == "depth" && window->hudInput().shading == "Smooth Shaded", "depth of the surfaces");
    {
        QMenu menu;
        panel->populateHudMenu(&menu, usdcc::usd::HudItem::Aov);
        if (QAction* color = menuAction(menu, "aov_color")) color->trigger();
    }
    CHECK(!panel->displayOverrides().aov && window->hudInput().shading == "Hidden Line", "Color takes the override away");
}

// HVT's outline in place of SelectionOverlay (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6, phase
// 3): a setting, off by default, that a viewport follows and a session can keep. Its frames are
// checked on a GPU by tools/hvt_frames (outline_check.py).
USDCC_TEST(viewport_hvt_outline_option) {
    TestSettings testSettings;
    usdcc::usd::defineViewportDisplaySettings();
    Settings& settings = Settings::instance();
    CHECK(settings.contains(usdcc::usd::kViewportHvtOutlineKey) &&
              usdcc::usd::isViewportDisplayKey(usdcc::usd::kViewportHvtOutlineKey),
          "a viewport setting");
    CHECK(!usdcc::usd::defaultViewportDisplay().hvtOutline, "off unless asked for");
    settings.setValue(usdcc::usd::kViewportHvtOutlineKey, true);
    CHECK(usdcc::usd::defaultViewportDisplay().hvtOutline, "the default follows its setting");

    ViewportDisplayOverrides overrides;
    overrides.hvtOutline = false;
    const QJsonObject json = overrides.toJson();
    CHECK(json.size() == 1 && !json.value("hvtOutline").toBool(true), "saved as named");
    CHECK(ViewportDisplayOverrides::fromJson(json) == overrides, "round trip");
    CHECK(!overrides.applyTo(usdcc::usd::defaultViewportDisplay()).hvtOutline, "an override comes before the setting");

    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       dir.filePath(QStringLiteral("ui.ini")));
    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    CHECK(panel->hydraWindow()->displayOptions().hvtOutline, "a viewport starts with Settings'");
    settings.setValue(usdcc::usd::kViewportHvtOutlineKey, false);
    CHECK(!panel->hydraWindow()->displayOptions().hvtOutline, "and follows it");
}

// The lead's color and the hover outline, with HVT's outline
// (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6, phase 4): settings a viewport follows and a
// session can keep; the lead's color has a row in the Display dialog, used only where HVT draws the
// outline. The frames are checked on a GPU.
USDCC_TEST(viewport_hvt_lead_and_hover_options) {
    TestSettings testSettings;
    usdcc::usd::defineViewportDisplaySettings();
    Settings& settings = Settings::instance();
    for (const char* key : {usdcc::usd::kViewportLeadColorKey, usdcc::usd::kViewportHoverHighlightKey}) {
        CHECK(settings.contains(key) && usdcc::usd::isViewportDisplayKey(key), "a viewport setting: %s", key);
    }
    const usdcc::usd::HydraViewportWindow::DisplayOptions builtIn;
    CHECK(usdcc::usd::defaultViewportDisplay().leadColor == builtIn.leadColor, "the lead's colour, built in");
    CHECK(!usdcc::usd::defaultViewportDisplay().hoverHighlight, "no hover outline unless asked for");
    settings.setValue(usdcc::usd::kViewportLeadColorKey, std::string("#00ff00"));
    settings.setValue(usdcc::usd::kViewportHoverHighlightKey, true);
    CHECK(usdcc::usd::defaultViewportDisplay().leadColor == QColor(0, 255, 0) &&
              usdcc::usd::defaultViewportDisplay().hoverHighlight,
          "the defaults follow their settings");

    ViewportDisplayOverrides overrides;
    overrides.leadColor = QColor(0x12, 0x34, 0x56);
    overrides.hoverHighlight = false;
    const QJsonObject json = overrides.toJson();
    CHECK(json.size() == 2 && json.value("leadColor").toString() == "#123456" && !json.value("hoverHighlight").toBool(true),
          "saved as named");
    CHECK(ViewportDisplayOverrides::fromJson(json) == overrides, "round trip");
    CHECK(!ViewportDisplayOverrides::fromJson(QJsonObject{{"leadColor", "not a colour"}}).leadColor, "a bad colour is ignored");
    const usdcc::usd::HydraViewportWindow::DisplayOptions applied = overrides.applyTo(usdcc::usd::defaultViewportDisplay());
    CHECK(applied.leadColor == QColor(0x12, 0x34, 0x56) && !applied.hoverHighlight, "overrides come before the settings");

    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       dir.filePath(QStringLiteral("ui.ini")));
    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    usdcc::usd::HydraViewportWindow* window = panel->hydraWindow();
    CHECK(window->displayOptions().hoverHighlight && window->displayOptions().leadColor == QColor(0, 255, 0),
          "a viewport starts with Settings'");
    settings.setValue(usdcc::usd::kViewportHoverHighlightKey, false);
    CHECK(!window->displayOptions().hoverHighlight, "and follows them");

    QDialog* dialog = panel->showDisplayDialog();
    auto* lead = dialog ? dialog->findChild<QPushButton*>("displayLeadColor") : nullptr;
    auto* resetLead = dialog ? dialog->findChild<QToolButton*>("resetLeadColor") : nullptr;
    CHECK(lead && resetLead, "the lead colour's row");
    if (lead && resetLead) {
        settings.setValue(usdcc::usd::kViewportHvtOutlineKey, false);
        CHECK(!lead->isEnabled(), "without HVT's outline the lead has no colour of its own");
        settings.setValue(usdcc::usd::kViewportHvtOutlineKey, true);
        settings.setValue(usdcc::usd::kViewportSelectionStyleKey, std::string("Outline"));
        CHECK(lead->isEnabled() && lead->text() == "#00ff00" && !resetLead->isEnabled(), "with it, the setting's colour");
        ViewportDisplayOverrides own = panel->displayOverrides();
        own.leadColor = QColor(0xff, 0, 0);
        panel->setDisplayOverrides(own);
        CHECK(lead->text() == "#ff0000" && resetLead->isEnabled() && window->displayOptions().leadColor == QColor(0xff, 0, 0),
              "an override shows, and can be reset");
        resetLead->click();
        CHECK(!panel->displayOverrides().leadColor && window->displayOptions().leadColor == QColor(0, 255, 0),
              "Reset drops it");
    }
    if (dialog) dialog->close();
}

// The resolution gate and safe frames as overrides (docs/done/VIEWPORT_CAMERA.md §7).
USDCC_TEST(viewport_gate_overrides) {
    ViewportDisplayOverrides overrides;
    overrides.resolution = "1920x1080";
    overrides.gateMaskOpacity = 0.4;
    overrides.safeAction = true;
    overrides.safeTitlePercent = 80.0;
    overrides.safeAspect = 2.39;
    const QJsonObject json = overrides.toJson();
    CHECK(json.value("resolution").toString() == "1920x1080" && json.value("safeAction").toBool() &&
              json.value("safeAspect").toDouble() == 2.39,
          "saved by name");
    CHECK(ViewportDisplayOverrides::fromJson(json) == overrides, "round trip");
    CHECK(ViewportDisplayOverrides::fromJson(QJsonObject{{"resolution", "big"}, {"gateMaskOpacity", 2.0}, {"safeActionPercent", 0.0}})
              .isEmpty(),
          "a resolution, opacity or percentage that doesn't fit is ignored");
    CHECK(ViewportDisplayOverrides::fromJson(QJsonObject{{"resolution", "renderSettings"}}).resolution == "renderSettings",
          "Render Settings is one");
    CHECK(ViewportDisplayOverrides::fromJson(QJsonObject{{"renderScale", 50}}).renderScale == 50 &&
              !ViewportDisplayOverrides::fromJson(QJsonObject{{"renderScale", 60}}).renderScale,
          "a render scale of 100, 75, 50 or 25");
    usdcc::usd::HydraViewportWindow::DisplayOptions defaults;
    CHECK(defaults.resolution == "fill" && !defaults.safeAction && defaults.safeActionPercent == 93.0 &&
              defaults.safeTitlePercent == 90.0,
          "Fill Viewport and no safe frames by default, SMPTE's percentages");
    const auto applied = overrides.applyTo(defaults);
    CHECK(applied.resolution == "1920x1080" && applied.gateMaskOpacity == 0.4 && applied.safeAction &&
              applied.safeTitlePercent == 80.0 && !applied.safeTitle,
          "applied over the defaults");
}

// Whether the scene around the gate is rendered (docs/done/VIEWPORT_CAMERA.md §4): not by
// default, as Settings says, or as a viewport's Resolution menu does.
USDCC_TEST(viewport_render_outside_gate) {
    TestSettings testSettings;
    usdcc::usd::defineViewportDisplaySettings();
    Settings& settings = Settings::instance();
    settings.resetCategory("Viewport");
    CHECK(!usdcc::usd::defaultViewportDisplay().renderOutsideGate, "off by default");
    CHECK(usdcc::usd::isViewportDisplayKey(usdcc::usd::kViewportRenderOutsideGateKey), "a viewport follows the setting");

    ViewportDisplayOverrides overrides;
    overrides.renderOutsideGate = true;
    CHECK(overrides.toJson().value("renderOutsideGate").toBool() && ViewportDisplayOverrides::fromJson(overrides.toJson()) == overrides,
          "a session has it");

    usdcc::usd::StageManager stages;
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, std::make_shared<usdcc::tools::ToolSet>(), nullptr);
    usdcc::usd::HydraViewportWindow* window = panel->hydraWindow();
    struct Opener : ViewportViewPanel {
        static void populate(ViewportViewPanel* p, QMenu* m) { (p->*(&Opener::populateOptionsMenu))(m); }
    };
    {
        QMenu menu;
        Opener::populate(panel.get(), &menu);
        QMenu* resolution = menu.findChild<QMenu*>("resolutionMenu");
        QAction* outside = resolution ? menuAction(*resolution, "renderOutsideGate") : nullptr;
        CHECK(outside && !outside->isEnabled() && !outside->isChecked(), "Fill Viewport: there is no outside");
    }
    settings.setValue(usdcc::usd::kViewportResolutionKey, std::string("1080x1080"));
    settings.setValue(usdcc::usd::kViewportRenderOutsideGateKey, true);
    CHECK(window->displayOptions().renderOutsideGate, "the setting reaches the viewport");
    QMenu menu;
    Opener::populate(panel.get(), &menu);
    QMenu* resolution = menu.findChild<QMenu*>("resolutionMenu");
    QAction* outside = resolution ? menuAction(*resolution, "renderOutsideGate") : nullptr;
    CHECK(outside && outside->isEnabled() && outside->isChecked(), "with a gate, as the setting is");
    if (outside) outside->trigger();
    CHECK(panel->displayOverrides().renderOutsideGate == false && !window->displayOptions().renderOutsideGate, "off here");
    settings.resetCategory("Viewport");
}

// The cap on a resolution larger than its gate on screen, and Custom...
// (docs/done/VIEWPORT_CAMERA.md §4): a width and a height, with Tab between them.
USDCC_TEST(viewport_custom_resolution) {
    TestSettings testSettings;
    usdcc::usd::defineViewportDisplaySettings();
    Settings::instance().resetCategory("Viewport");
    CHECK(!usdcc::usd::defaultViewportDisplay().capResolution, "in full by default");
    CHECK(usdcc::usd::isViewportDisplayKey(usdcc::usd::kViewportCapResolutionKey), "a viewport follows the setting");

    usdcc::usd::StageManager stages;
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, std::make_shared<usdcc::tools::ToolSet>(), nullptr);
    struct Opener : ViewportViewPanel {
        static void populate(ViewportViewPanel* p, QMenu* m) { (p->*(&Opener::populateOptionsMenu))(m); }
    };
    // Picks Custom..., and does `type` in its dialog.
    const auto custom = [&](const std::function<void(QDialog&, QSpinBox&, QSpinBox&)>& type) {
        QMenu menu;
        Opener::populate(panel.get(), &menu);
        QMenu* resolution = menu.findChild<QMenu*>("resolutionMenu");
        QAction* action = resolution ? menuAction(*resolution, "resolution_custom") : nullptr;
        bool shown = false;
        QTimer::singleShot(0, qApp, [&]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            auto* width = dialog ? dialog->findChild<QSpinBox*>("resolutionWidth") : nullptr;
            auto* height = dialog ? dialog->findChild<QSpinBox*>("resolutionHeight") : nullptr;
            shown = width && height;
            // Until it has the keyboard, a field Tab goes to isn't told, and selects nothing.
            if (shown) CHECK(QTest::qWaitForWindowActive(dialog), "the dialog has the keyboard");
            if (shown) type(*dialog, *width, *height);
            if (dialog && dialog->isVisible()) dialog->reject();
        });
        if (action) action->trigger();
        CHECK(shown, "Custom... opens its dialog");
    };
    const auto key = [](QDialog& dialog, int code, const QString& text = {}) {
        QWidget* to = dialog.focusWidget();
        if (!to) return;
        QKeyEvent press(QEvent::KeyPress, code, Qt::NoModifier, text), release(QEvent::KeyRelease, code, Qt::NoModifier, text);
        QApplication::sendEvent(to, &press);
        QApplication::sendEvent(to, &release);
    };
    const auto digits = [&key](QDialog& dialog, const QString& number) {
        for (const QChar typed : number) key(dialog, typed.unicode(), typed);
    };

    custom([&](QDialog& dialog, QSpinBox& width, QSpinBox& height) {
        CHECK(width.value() == 1920 && height.value() == 1080, "from 1920 by 1080 with Fill Viewport");
        CHECK(dialog.focusWidget() == &width, "starting in the width");
        digits(dialog, QStringLiteral("640"));
        key(dialog, Qt::Key_Tab);
        CHECK(dialog.focusWidget() == &height, "Tab goes to the height");
        digits(dialog, QStringLiteral("480"));
        CHECK(width.value() == 640 && height.value() == 480, "each typed over: %d by %d", width.value(), height.value());
        key(dialog, Qt::Key_Backtab);
        CHECK(dialog.focusWidget() == &width, "and Shift+Tab back");
        dialog.accept();
    });
    CHECK(panel->displayOverrides().resolution == "640x480", "OK sets it");
    custom([&](QDialog&, QSpinBox& width, QSpinBox& height) {
        CHECK(width.value() == 640 && height.value() == 480, "opens with the one there is");
        width.setValue(800);
    });
    CHECK(panel->displayOverrides().resolution == "640x480", "Cancel leaves it");
    custom([&](QDialog& dialog, QSpinBox&, QSpinBox&) {
        digits(dialog, QStringLiteral("8"));
        dialog.accept();
    });
    CHECK(panel->displayOverrides().resolution == "16x480", "one too small is the smallest: %s",
          panel->displayOverrides().resolution.value_or("").c_str());

    QMenu menu;
    Opener::populate(panel.get(), &menu);
    QMenu* resolution = menu.findChild<QMenu*>("resolutionMenu");
    QAction* cap = resolution ? menuAction(*resolution, "capResolution") : nullptr;
    CHECK(cap && cap->isEnabled() && !cap->isChecked(), "Cap at Screen Size, off");
    if (cap) cap->trigger();
    const ViewportDisplayOverrides capped = panel->displayOverrides();
    CHECK(capped.capResolution == true && panel->hydraWindow()->displayOptions().capResolution, "on here");
    CHECK(ViewportDisplayOverrides::fromJson(capped.toJson()) == capped, "a session has it");
}

// Held down in a viewport, Shortcuts/viewport.showAllGizmos shows every light and camera gizmo
// in every viewport (docs/done/VIEWPORT_LIGHTS.md §5): from its press to its release, not its
// repeats, and not past the viewport holding it losing the keyboard or closing.
USDCC_TEST(viewport_show_all_gizmos_key) {
    TestSettings testSettings;
    usdcc::usd::defineViewportDisplaySettings();
    Settings& settings = Settings::instance();
    CHECK(settings.contains(usdcc::usd::kShowAllGizmosShortcutKey) &&
              settings.get<std::string>(usdcc::usd::kShowAllGizmosShortcutKey) == "G",
          "G by default");
    usdcc::usd::StageManager stages;
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, std::make_shared<usdcc::tools::ToolSet>(), nullptr);
    auto* window = panel->hydraWindow();
    const auto send = [window](QEvent::Type type, int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier, bool repeat = false) {
        QKeyEvent event(type, key, modifiers, QString(), repeat);
        QCoreApplication::sendEvent(window, &event);
        return event.isAccepted();
    };
    CHECK(!window->showsAllGizmos(), "not until it's held");
    CHECK(send(QEvent::KeyPress, Qt::Key_G) && window->showsAllGizmos(), "pressed: all of them");
    send(QEvent::KeyRelease, Qt::Key_G, Qt::NoModifier, true);
    send(QEvent::KeyPress, Qt::Key_G, Qt::NoModifier, true);
    CHECK(window->showsAllGizmos(), "still, through the key's repeats");
    send(QEvent::KeyRelease, Qt::Key_G);
    CHECK(!window->showsAllGizmos(), "released: as the options say again");
    send(QEvent::KeyPress, Qt::Key_H);
    send(QEvent::KeyPress, Qt::Key_G, Qt::ShiftModifier);
    CHECK(!window->showsAllGizmos(), "not another key, nor the key with a modifier it hasn't");
    send(QEvent::KeyPress, Qt::Key_G);
    QFocusEvent lost(QEvent::FocusOut);
    QCoreApplication::sendEvent(window, &lost);
    CHECK(!window->showsAllGizmos(), "the viewport losing the keyboard ends it");

    // One hold for every viewport: held in one, they all show every gizmo.
    {
        auto other = std::make_unique<ViewportViewPanel>(&stages, nullptr, std::make_shared<usdcc::tools::ToolSet>(), nullptr);
        auto* otherWindow = other->hydraWindow();
        send(QEvent::KeyPress, Qt::Key_G);
        CHECK(window->showsAllGizmos() && otherWindow->showsAllGizmos(), "held in one: every viewport");
        QKeyEvent otherRelease(QEvent::KeyRelease, Qt::Key_G, Qt::NoModifier);
        QCoreApplication::sendEvent(otherWindow, &otherRelease);
        QFocusEvent otherLost(QEvent::FocusOut);
        QCoreApplication::sendEvent(otherWindow, &otherLost);
        CHECK(otherWindow->showsAllGizmos(), "a viewport not holding it doesn't end it");
        send(QEvent::KeyRelease, Qt::Key_G);
        CHECK(!window->showsAllGizmos() && !otherWindow->showsAllGizmos(), "released: in every viewport");
        QKeyEvent otherPress(QEvent::KeyPress, Qt::Key_G, Qt::NoModifier);
        QCoreApplication::sendEvent(otherWindow, &otherPress);
        CHECK(window->showsAllGizmos(), "held in the other: this one too");
    }
    CHECK(!window->showsAllGizmos(), "the viewport holding it closed: ends it");

    settings.setValue(usdcc::usd::kShowAllGizmosShortcutKey, std::string("Alt+K"));
    send(QEvent::KeyPress, Qt::Key_G);
    CHECK(!window->showsAllGizmos(), "another key set: not G");
    send(QEvent::KeyPress, Qt::Key_K, Qt::AltModifier);
    CHECK(window->showsAllGizmos(), "the key it's set to");
    send(QEvent::KeyRelease, Qt::Key_K);
    CHECK(!window->showsAllGizmos(), "its release ends it, the modifier let go of first or not");
    settings.setValue(usdcc::usd::kShowAllGizmosShortcutKey, std::string());
    CHECK(!send(QEvent::KeyPress, Qt::Key_G) && !window->showsAllGizmos(), "unset: no key does it");
}
