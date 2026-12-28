#include "usdcc/usd/viewport_view_panel.h"
#include "usdcc/ui/theme.h"

#include "usdcc/core/log.h"
#include "usdcc/core/toast.h"
#include "usdcc/ui/panel_icon_button.h"
#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/render/render_pass.h"
#include "usdcc/usd/playblast.h"
#include "usdcc/usd/stage_sound.h"
#include "usdcc/core/settings.h"
#include "usdcc/ui/app_settings.h"
#include "usdcc/usd/color_management.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/file_drop.h"
#include "usdcc/usd/prim_drop.h"
#include "usdcc/usd/camera_framing.h"
#include "usdcc/usd/camera_gizmos.h"
#include "usdcc/usd/layer_stack.h"
#include "usdcc/usd/light_gizmos.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/prim_clipboard.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/renderer_settings.h"
#include "render/setting_sections.h"
#include "viewport_layers_dialog.h"
#include "usdcc/ui/category_section.h"
#include "usdcc/usd/scene_bounds.h"
#include "usdcc/usd/stage_camera.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/primvar_info.h"
#include "usdcc/usd/viewport_overlays.h"
#include "usdcc/usd/viewport_visualizers.h"
#include "usdcc/usd/viewport_render_params.h"

#include <pxr/imaging/hd/tokens.h>
#include <pxr/base/gf/range1f.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <DockManager.h>

#include <QJsonArray>

#include <map>
#include <set>
#include <QAction>
#include <QActionGroup>
#include <QActionGroup>
#include <QCursor>
#include <QInputDialog>
#include <QRegularExpression>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QMimeData>
#include <QSettings>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyle>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QProgressDialog>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace usdcc::usd {

namespace {
// Every viewport, closed ones too, oldest first.
std::vector<ViewportViewPanel*>& viewportList() {
    static std::vector<ViewportViewPanel*> viewports;
    return viewports;
}
int s_lastViewportId = 0;  // ViewportViewPanel::id()
// Those clicked, the last one at the back (see activeViewport() and rendererFor()).
std::vector<ViewportViewPanel*>& clickOrder() {
    static std::vector<ViewportViewPanel*> viewports;
    return viewports;
}

QIcon colorSwatch(const QColor& color) {
    QPixmap pixmap(28, 14);
    pixmap.fill(color);
    QPainter painter(&pixmap);
    painter.setPen(usdcc::ui::theme::color(usdcc::ui::theme::Token::Overlay, 60));
    painter.drawRect(pixmap.rect().adjusted(0, 0, -1, -1));
    return QIcon(pixmap);
}

// A row's Reset button: always there, so a row keeps its width as values change, and
// enabled only while there is an override to drop. A square, as the panels' icon buttons are.
QToolButton* makeResetButton(QWidget* parent, const QString& name, const QString& toolTip) {
    auto* reset = new usdcc::ui::PanelIconButton(QStringLiteral(":/usdcc/theme/reset.png"), toolTip, parent);
    reset->setObjectName(name);
    reset->setEnabled(false);
    return reset;
}

// The Display dialog (grid, background, selection, and how Hydra draws): this viewport's values, each with a
// Reset button, enabled while the viewport overrides it, that drops the override. Edits
// apply at once.
QDialog* makeDisplayDialog(ViewportViewPanel* panel) {
    auto* dialog = new QDialog(panel);
    dialog->setObjectName(QStringLiteral("viewportDisplayDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QObject::tr("Viewport Display - %1").arg(panel->windowTitle()));

    auto* layout = new QVBoxLayout(dialog);
    auto* grid = new QGridLayout();
    layout->addLayout(grid);

    auto* showGrid = new QCheckBox(QObject::tr("Show grid"), dialog);
    showGrid->setObjectName(QStringLiteral("displayShowGrid"));
    auto* size = new QDoubleSpinBox(dialog);
    size->setObjectName(QStringLiteral("displayGridSize"));
    size->setRange(0.01, 1000000.0);
    size->setDecimals(3);
    auto* step = new QDoubleSpinBox(dialog);
    step->setObjectName(QStringLiteral("displayGridStep"));
    step->setRange(0.001, 100000.0);
    step->setDecimals(3);
    for (QDoubleSpinBox* spin : {size, step}) spin->setKeyboardTracking(false);  // a value per edit, not per key
    auto* background = new QPushButton(dialog);
    background->setObjectName(QStringLiteral("displayBackground"));
    background->setIconSize(QSize(28, 14));
    // Enter in a spin box only commits its value: not the dialog's default button, so it
    // doesn't open the picker (or, below, close the dialog).
    background->setAutoDefault(false);
    auto* selectionStyle = new QComboBox(dialog);
    selectionStyle->setObjectName(QStringLiteral("displaySelectionStyle"));
    for (SelectionStyle style : {SelectionStyle::Solid, SelectionStyle::Outline, SelectionStyle::Wireframe}) {
        selectionStyle->addItem(QObject::tr(qPrintable(selectionStyleLabel(style))), static_cast<int>(style));
    }
    auto* selectionColor = new QPushButton(dialog);
    selectionColor->setObjectName(QStringLiteral("displaySelectionColor"));
    selectionColor->setIconSize(QSize(28, 14));
    selectionColor->setAutoDefault(false);
    // The lead's color: with HVT's outline only (Settings > Viewport > Selection).
    auto* leadColor = new QPushButton(dialog);
    leadColor->setObjectName(QStringLiteral("displayLeadColor"));
    leadColor->setIconSize(QSize(28, 14));
    leadColor->setAutoDefault(false);
    auto* selectionWidth = new QSpinBox(dialog);
    selectionWidth->setObjectName(QStringLiteral("displaySelectionWidth"));
    selectionWidth->setRange(kMinSelectionWidth, kMaxSelectionWidth);
    selectionWidth->setSuffix(QObject::tr(" px"));
    selectionWidth->setKeyboardTracking(false);

    auto addRow = [dialog, grid](int row, const QString& label, QWidget* editor, const char* name) {
        if (!label.isEmpty()) grid->addWidget(new QLabel(label, dialog), row, 0);
        grid->addWidget(editor, row, 1);
        QToolButton* reset =
            makeResetButton(dialog, QString::fromLatin1(name), QObject::tr("Reset to the Settings > Viewport value"));
        grid->addWidget(reset, row, 2);
        return reset;
    };
    QToolButton* resetShow = addRow(0, QString(), showGrid, "resetShowGrid");
    QToolButton* resetSize = addRow(1, QObject::tr("Grid size"), size, "resetGridSize");
    QToolButton* resetStep = addRow(2, QObject::tr("Grid step"), step, "resetGridStep");
    QToolButton* resetBackground = addRow(3, QObject::tr("Background"), background, "resetBackground");
    QToolButton* resetSelectionStyle = addRow(4, QObject::tr("Selection"), selectionStyle, "resetSelectionStyle");
    QToolButton* resetSelectionColor = addRow(5, QObject::tr("Selection color"), selectionColor, "resetSelectionColor");
    QToolButton* resetSelectionWidth = addRow(6, QObject::tr("Line width"), selectionWidth, "resetSelectionWidth");
    QToolButton* resetLeadColor = addRow(7, QObject::tr("Lead color"), leadColor, "resetLeadColor");

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    buttons->button(QDialogButtonBox::Close)->setAutoDefault(false);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);

    // Shows the panel's values; run again whenever they change, from here or elsewhere.
    auto refresh = [=]() {
        const HydraViewportWindow::DisplayOptions shown = panel->displayOptions();
        const ViewportDisplayOverrides overrides = panel->displayOverrides();
        const QSignalBlocker blockShow(showGrid), blockSize(size), blockStep(step), blockStyle(selectionStyle),
            blockWidth(selectionWidth);
        showGrid->setChecked(shown.showGrid);
        size->setValue(shown.gridSize);
        step->setValue(shown.gridStep);
        background->setIcon(colorSwatch(shown.background));
        background->setText(shown.background.name());
        selectionStyle->setCurrentIndex(selectionStyle->findData(static_cast<int>(shown.selectionStyle)));
        selectionColor->setIcon(colorSwatch(shown.selectionColor));
        selectionColor->setText(shown.selectionColor.name());
        selectionWidth->setValue(shown.selectionWidth);
        leadColor->setIcon(colorSwatch(shown.leadColor));
        leadColor->setText(shown.leadColor.name());
        leadColor->setEnabled(shown.hvtOutline && shown.selectionStyle == SelectionStyle::Outline);  // HVT's alone draws it
        selectionWidth->setEnabled(shown.selectionStyle != SelectionStyle::Solid);  // Solid draws no lines
        resetShow->setEnabled(overrides.showGrid.has_value());
        resetSize->setEnabled(overrides.gridSize.has_value());
        resetStep->setEnabled(overrides.gridStep.has_value());
        resetBackground->setEnabled(overrides.background.has_value());
        resetSelectionStyle->setEnabled(overrides.selectionStyle.has_value());
        resetSelectionColor->setEnabled(overrides.selectionColor.has_value());
        resetSelectionWidth->setEnabled(overrides.selectionWidth.has_value());
        resetLeadColor->setEnabled(overrides.leadColor.has_value());
    };
    refresh();
    QObject::connect(panel, &ViewportViewPanel::displayChanged, dialog, refresh);

    // Changes one override, leaving the others as they are.
    auto edit = [panel](auto change) {
        ViewportDisplayOverrides overrides = panel->displayOverrides();
        change(overrides);
        panel->setDisplayOverrides(overrides);
    };
    QObject::connect(showGrid, &QCheckBox::toggled, dialog,
                     [edit](bool on) { edit([on](ViewportDisplayOverrides& o) { o.showGrid = on; }); });
    QObject::connect(size, &QDoubleSpinBox::valueChanged, dialog,
                     [edit](double v) { edit([v](ViewportDisplayOverrides& o) { o.gridSize = v; }); });
    QObject::connect(step, &QDoubleSpinBox::valueChanged, dialog,
                     [edit](double v) { edit([v](ViewportDisplayOverrides& o) { o.gridStep = v; }); });
    // A swatch's picker: the viewport follows it while it's open; Cancel puts back what was there.
    auto pickColor = [dialog, panel, edit](const QString& title, QColor HydraViewportWindow::DisplayOptions::* shown,
                                           std::optional<QColor> ViewportDisplayOverrides::* override) {
        const ViewportDisplayOverrides before = panel->displayOverrides();
        QColorDialog picker(panel->displayOptions().*shown, dialog);
        picker.setOption(QColorDialog::DontUseNativeDialog);
        picker.setWindowTitle(title);
        QObject::connect(&picker, &QColorDialog::currentColorChanged, &picker, [edit, override](const QColor& c) {
            edit([c, override](ViewportDisplayOverrides& o) { o.*override = c; });
        });
        if (picker.exec() == QDialog::Accepted) {
            const QColor chosen = picker.selectedColor();
            edit([chosen, override](ViewportDisplayOverrides& o) { o.*override = chosen; });
        } else {
            panel->setDisplayOverrides(before);
        }
    };
    QObject::connect(background, &QPushButton::clicked, dialog, [pickColor]() {
        pickColor(QObject::tr("Viewport Background"), &HydraViewportWindow::DisplayOptions::background,
                  &ViewportDisplayOverrides::background);
    });
    QObject::connect(selectionColor, &QPushButton::clicked, dialog, [pickColor]() {
        pickColor(QObject::tr("Selection Color"), &HydraViewportWindow::DisplayOptions::selectionColor,
                  &ViewportDisplayOverrides::selectionColor);
    });
    QObject::connect(leadColor, &QPushButton::clicked, dialog, [pickColor]() {
        pickColor(QObject::tr("Lead Selection Color"), &HydraViewportWindow::DisplayOptions::leadColor,
                  &ViewportDisplayOverrides::leadColor);
    });
    QObject::connect(selectionStyle, &QComboBox::currentIndexChanged, dialog, [edit, selectionStyle](int) {
        const auto style = static_cast<SelectionStyle>(selectionStyle->currentData().toInt());
        edit([style](ViewportDisplayOverrides& o) { o.selectionStyle = style; });
    });
    QObject::connect(selectionWidth, &QSpinBox::valueChanged, dialog,
                     [edit](int v) { edit([v](ViewportDisplayOverrides& o) { o.selectionWidth = v; }); });
    QObject::connect(resetShow, &QToolButton::clicked, dialog,
                     [edit]() { edit([](ViewportDisplayOverrides& o) { o.showGrid.reset(); }); });
    QObject::connect(resetSize, &QToolButton::clicked, dialog,
                     [edit]() { edit([](ViewportDisplayOverrides& o) { o.gridSize.reset(); }); });
    QObject::connect(resetStep, &QToolButton::clicked, dialog,
                     [edit]() { edit([](ViewportDisplayOverrides& o) { o.gridStep.reset(); }); });
    QObject::connect(resetBackground, &QToolButton::clicked, dialog,
                     [edit]() { edit([](ViewportDisplayOverrides& o) { o.background.reset(); }); });
    QObject::connect(resetSelectionStyle, &QToolButton::clicked, dialog,
                     [edit]() { edit([](ViewportDisplayOverrides& o) { o.selectionStyle.reset(); }); });
    QObject::connect(resetSelectionColor, &QToolButton::clicked, dialog,
                     [edit]() { edit([](ViewportDisplayOverrides& o) { o.selectionColor.reset(); }); });
    QObject::connect(resetSelectionWidth, &QToolButton::clicked, dialog,
                     [edit]() { edit([](ViewportDisplayOverrides& o) { o.selectionWidth.reset(); }); });
    QObject::connect(resetLeadColor, &QToolButton::clicked, dialog,
                     [edit]() { edit([](ViewportDisplayOverrides& o) { o.leadColor.reset(); }); });

    // How Hydra draws the stage (docs/done/VIEWPORT_DISPLAY.md): a row each, below the selection's.
    // Each keeps itself up to date as refresh() does for the rows above.
    auto updates = std::make_shared<std::vector<std::function<void()>>>();
    int row = 8;
    const QString builtInTip = QObject::tr("Reset to the built-in value");
    // A choice: a combo of `values`, labelled by `labelOf`.
    auto addChoice = [&](const QString& label, const char* editorName, const char* resetName, const auto& values, auto labelOf,
                         auto option, auto override, bool hasSetting) {
        auto* combo = new QComboBox(dialog);
        combo->setObjectName(QString::fromLatin1(editorName));
        for (auto value : values) combo->addItem(QObject::tr(qPrintable(labelOf(value))), static_cast<int>(value));
        QToolButton* reset = addRow(row++, label, combo, resetName);
        if (!hasSetting) reset->setToolTip(builtInTip);
        updates->push_back([panel, combo, reset, option, override]() {
            const QSignalBlocker block(combo);
            combo->setCurrentIndex(combo->findData(static_cast<int>(panel->displayOptions().*option)));
            reset->setEnabled((panel->displayOverrides().*override).has_value());
        });
        QObject::connect(combo, &QComboBox::currentIndexChanged, dialog, [edit, combo, override](int) {
            using Value = typename std::remove_reference_t<decltype(std::declval<ViewportDisplayOverrides>().*override)>::value_type;
            const auto value = static_cast<Value>(combo->currentData().toInt());
            edit([value, override](ViewportDisplayOverrides& o) { o.*override = value; });
        });
        QObject::connect(reset, &QToolButton::clicked, dialog,
                         [edit, override]() { edit([override](ViewportDisplayOverrides& o) { (o.*override).reset(); }); });
    };
    addChoice(QObject::tr("Shading"), "displayShading", "resetShading", kShadingModes, &shadingModeLabel,
              &HydraViewportWindow::DisplayOptions::shading, &ViewportDisplayOverrides::shading, false);
    addChoice(QObject::tr("Complexity"), "displayComplexity", "resetComplexity", kComplexities, &complexityLabel,
              &HydraViewportWindow::DisplayOptions::complexity, &ViewportDisplayOverrides::complexity, true);

    // The OCIO view (docs/done/COLOR_MANAGEMENT.md §3.3): the display's views, the one shown
    // selected. The list follows Settings > Color Management, whose display has its own views.
    {
        auto* views = new QComboBox(dialog);
        views->setObjectName(QStringLiteral("displayColorView"));
        QToolButton* reset = addRow(row++, QObject::tr("View transform"), views, "resetColorView");
        reset->setToolTip(QObject::tr("Reset to the Settings > Color Management view"));
        auto update = [panel, views, reset]() {
            const ColorManagement& color = ColorManagement::instance();
            const std::string overridden = panel->displayOverrides().colorView.value_or(std::string());
            const QSignalBlocker block(views);
            views->clear();
            std::string shown;
            if (color.available()) {
                const DisplayView settingsTarget = color.displayView();
                for (const std::string& view : color.views(settingsTarget.display)) {
                    views->addItem(QString::fromStdString(view), QString::fromStdString(view));
                }
                shown = color.displayView(overridden).view;
                if (overridden == kRawView) shown = kRawView;
            } else {
                // No config: Hydra's sRGB encode, or nothing.
                views->addItem(QObject::tr("sRGB"), QString());
                views->addItem(QString::fromLatin1(kRawView), QString::fromLatin1(kRawView));
                shown = overridden == kRawView ? kRawView : std::string();
            }
            views->setCurrentIndex(std::max(0, views->findData(QString::fromStdString(shown))));
            reset->setEnabled(!overridden.empty());
        };
        updates->push_back(update);
        // Settings > Color Management: another display lists other views, or the Default changed.
        usdcc::ui::onSettingsChanged(dialog, [update](const std::string& key) {
            if (isColorManagementKey(key)) update();
        });
        QObject::connect(views, &QComboBox::currentIndexChanged, dialog, [edit, views](int) {
            const std::string view = views->currentData().toString().toStdString();
            edit([view](ViewportDisplayOverrides& o) {
                if (view.empty())
                    o.colorView.reset();
                else
                    o.colorView = view;
            });
        });
        QObject::connect(reset, &QToolButton::clicked, dialog,
                         [edit]() { edit([](ViewportDisplayOverrides& o) { o.colorView.reset(); }); });
    }

    // An on/off option: a checkbox.
    auto addSwitch = [&](const QString& text, const char* editorName, const char* resetName,
                         bool HydraViewportWindow::DisplayOptions::* option,
                         std::optional<bool> ViewportDisplayOverrides::* override, bool hasSetting) {
        auto* box = new QCheckBox(text, dialog);
        box->setObjectName(QString::fromLatin1(editorName));
        QToolButton* reset = addRow(row++, QString(), box, resetName);
        if (!hasSetting) reset->setToolTip(builtInTip);
        updates->push_back([panel, box, reset, option, override]() {
            const QSignalBlocker block(box);
            box->setChecked(panel->displayOptions().*option);
            reset->setEnabled((panel->displayOverrides().*override).has_value());
        });
        QObject::connect(box, &QCheckBox::toggled, dialog,
                         [edit, override](bool on) { edit([on, override](ViewportDisplayOverrides& o) { o.*override = on; }); });
        QObject::connect(reset, &QToolButton::clicked, dialog,
                         [edit, override]() { edit([override](ViewportDisplayOverrides& o) { (o.*override).reset(); }); });
    };
    using Options = HydraViewportWindow::DisplayOptions;
    using Overrides = ViewportDisplayOverrides;
    addSwitch(QObject::tr("Show guides"), "displayShowGuides", "resetShowGuides", &Options::showGuides,
              &Overrides::showGuides, true);
    addSwitch(QObject::tr("Show proxy"), "displayShowProxy", "resetShowProxy", &Options::showProxy, &Overrides::showProxy,
              true);
    addSwitch(QObject::tr("Show render"), "displayShowRender", "resetShowRender", &Options::showRender,
              &Overrides::showRender, true);
    addSwitch(QObject::tr("Scene materials"), "displaySceneMaterials", "resetSceneMaterials", &Options::sceneMaterials,
              &Overrides::sceneMaterials, false);
    addSwitch(QObject::tr("Cull backfaces"), "displayCullBackfaces", "resetCullBackfaces", &Options::cullBackfaces,
              &Overrides::cullBackfaces, true);
    addSwitch(QObject::tr("Ambient occlusion"), "displayAmbientOcclusion", "resetAmbientOcclusion",
              &Options::ambientOcclusion, &Overrides::ambientOcclusion, true);
    addSwitch(QObject::tr("Anti-aliasing (FXAA)"), "displayFxaa", "resetFxaa", &Options::fxaa, &Overrides::fxaa, true);
    addSwitch(QObject::tr("Show colliders"), "displayShowColliders", "resetShowColliders", &Options::showColliders,
              &Overrides::showColliders, true);
    addSwitch(QObject::tr("Dome light textures"), "displayDomeLightTextures", "resetDomeLightTextures",
              &Options::domeLightTextures, &Overrides::domeLightTextures, false);
    addSwitch(QObject::tr("Scene lights"), "displaySceneLights", "resetSceneLights", &Options::sceneLights,
              &Overrides::sceneLights, true);
    addSwitch(QObject::tr("Camera light"), "displayCameraLight", "resetCameraLight", &Options::cameraLight,
              &Overrides::cameraLight, true);
    addSwitch(QObject::tr("Dome light"), "displayDomeLight", "resetDomeLight", &Options::domeLight, &Overrides::domeLight,
              true);
    // The stage's lights and cameras drawn as wireframes: Off, Selected Only or On.
    addChoice(QObject::tr("Light gizmos"), "displayLightGizmos", "resetLightGizmos", kGizmoDisplays, &gizmoDisplayLabel,
              &Options::lightGizmos, &Overrides::lightGizmos, true);
    addChoice(QObject::tr("Camera gizmos"), "displayCameraGizmos", "resetCameraGizmos", kGizmoDisplays, &gizmoDisplayLabel,
              &Options::cameraGizmos, &Overrides::cameraGizmos, true);
    // The HUD (docs/done/VIEWPORT_HUD.md).
    addSwitch(QObject::tr("Show HUD"), "displayHud", "resetHud", &Options::hud, &Overrides::hud, true);
    addSwitch(QObject::tr("HUD: camera and renderer"), "displayHudCamera", "resetHudCamera", &Options::hudCamera,
              &Overrides::hudCamera, true);
    addSwitch(QObject::tr("HUD: axes"), "displayHudAxes", "resetHudAxes", &Options::hudAxes, &Overrides::hudAxes, true);
    addSwitch(QObject::tr("HUD: scene counts"), "displayHudStats", "resetHudStats", &Options::hudStats,
              &Overrides::hudStats, true);
    addSwitch(QObject::tr("HUD: performance"), "displayHudPerformance", "resetHudPerformance", &Options::hudPerformance,
              &Overrides::hudPerformance, true);
    addSwitch(QObject::tr("HUD: tool readout"), "displayHudToolReadout", "resetHudToolReadout", &Options::hudToolReadout,
              &Overrides::hudToolReadout, true);
    addSwitch(QObject::tr("HUD: prim under cursor"), "displayHudRollover", "resetHudRollover", &Options::hudRollover,
              &Overrides::hudRollover, true);

    auto updateAll = [updates]() {
        for (const std::function<void()>& update : *updates) update();
    };
    updateAll();
    QObject::connect(panel, &ViewportViewPanel::displayChanged, dialog, updateAll);
    return dialog;
}

QJsonValue jsonOf(const usdcc::core::SettingValue& value) {
    return std::visit(
        [](const auto& v) -> QJsonValue {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, std::string>) {
                return QString::fromStdString(v);
            } else {
                return QJsonValue(v);
            }
        },
        value);
}

// A session's value: as the delegate's type when it has the setting, else as the JSON's.
std::optional<PXR_NS::VtValue> rendererValueFromJson(const PXR_NS::TfToken& pluginId, const PXR_NS::TfToken& key,
                                                     const QJsonValue& json) {
    usdcc::core::SettingValue value;
    if (json.isBool()) {
        value = json.toBool();
    } else if (json.isDouble()) {
        value = json.toDouble();
    } else if (json.isString()) {
        value = json.toString().toStdString();
    } else {
        return std::nullopt;
    }
    for (const RendererSettingInfo& setting : rendererSettings(pluginId)) {
        if (setting.key == key) return toRendererValue(value, setting.defaultValue);
    }
    // A renderer (or setting) this installation hasn't: kept as it is for a session saved later.
    return std::visit([](const auto& v) { return PXR_NS::VtValue(v); }, value);
}

// Whose settings a Renderer Settings dialog edits: a viewport's, or one of its layers'.
struct RendererSettingsSource {
    QString objectName;                          // the dialog's
    std::function<PXR_NS::TfToken()> renderer;   // empty: none yet
    std::function<QString()> title;              // of what has them: "Viewport"
    std::function<RendererSettingValues()> values;     // the defaults with the overrides
    std::function<RendererSettingValues()> overrides;  // of that renderer
    // Overrides one, or drops the override.
    std::function<void(const PXR_NS::TfToken& key, const std::optional<PXR_NS::VtValue>& value)> set;
};

// The Renderer Settings dialog: the current renderer's settings, each with a Reset button,
// enabled while the source overrides it, that drops the override. Edits apply at once.
// The settings of a renderer with hints are in a collapsible section per group
// (docs/done/RENDERER_HINTS.md §4). Built again when the source switches renderer.
QDialog* makeRendererSettingsDialog(ViewportViewPanel* panel, const RendererSettingsSource& source) {
    auto* dialog = new QDialog(panel);
    dialog->setObjectName(source.objectName);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto* layout = new QVBoxLayout(dialog);
    // For a renderer with hints: its groups, or the list as the delegate gives it.
    auto* grouped = new QCheckBox(QObject::tr("Show in groups"), dialog);
    grouped->setObjectName(QStringLiteral("rendererSettingsGrouped"));
    grouped->setToolTip(QObject::tr("Off: the settings as the renderer lists them. The same switch as Settings > Renderers > Group settings."));
    QObject::connect(grouped, &QCheckBox::clicked, dialog, [](bool on) { setRendererSettingsGrouped(on); });
    layout->addWidget(grouped);
    auto* scroll = new QScrollArea(dialog);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    layout->addWidget(scroll, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    buttons->button(QDialogButtonBox::Close)->setAutoDefault(false);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);

    struct State {
        PXR_NS::TfToken pluginId;
        std::vector<std::function<void()>> updates;  // a row each: shows the value, and enables its Reset button
        bool sized = false;                          // the dialog has had its first size
    };
    auto state = std::make_shared<State>();
    // Sizes the dialog for its rows: as wide as the widest, and as high as all of them up to
    // three quarters of the screen. Not by the scroll area's size hint, which stops at 36 by
    // 24 lines of text. Once it has a size, which may be the user's by then, other rows
    // (another renderer's, the other layout's) only make it larger.
    const auto fit = [dialog, layout, scroll, grouped, buttons, state]() {
        const QSize rows = scroll->widget()->sizeHint();
        const QMargins margins = layout->contentsMargins();
        const int spacing = layout->spacing() >= 0 ? layout->spacing() : dialog->style()->pixelMetric(QStyle::PM_LayoutVerticalSpacing);
        const int frame = 2 * scroll->frameWidth();
        const int width = rows.width() + scroll->verticalScrollBar()->sizeHint().width() + frame + margins.left() + margins.right();
        int height = rows.height() + frame + margins.top() + margins.bottom() + buttons->sizeHint().height() + spacing;
        if (!grouped->isHidden()) height += grouped->sizeHint().height() + spacing;
        const QScreen* screen = dialog->screen();
        const QSize wanted(width, std::min(height, screen ? screen->availableGeometry().height() * 3 / 4 : 640));
        dialog->resize(state->sized ? dialog->size().expandedTo(wanted) : wanted);
        state->sized = true;
    };
    auto build = [panel, source, dialog, scroll, grouped, state, fit]() {
        HydraViewportWindow* viewport = panel->hydraWindow();
        const PXR_NS::TfToken pluginId = source.renderer();
        state->pluginId = pluginId;
        state->updates.clear();
        grouped->setVisible(!pluginId.IsEmpty() && hasRendererSettingGroups(pluginId));
        grouped->setChecked(rendererSettingsGrouped());
        const QString name = pluginId.IsEmpty() ? QString() : viewport->rendererDisplayName(pluginId);
        dialog->setWindowTitle(QObject::tr("Renderer Settings - %1 - %2")
                                   .arg(name.isEmpty() ? QString::fromStdString(pluginId.GetString()) : name, source.title()));
        auto* page = new QWidget;
        auto* column = new QVBoxLayout(page);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(0);
        // The rows of no group, and what is said in place of rows.
        auto* plain = new QWidget(page);
        column->addWidget(plain);
        // A grid and the row its next setting goes to.
        struct Rows {
            QGridLayout* grid;
            int next = 0;
        };
        Rows plainRows{new QGridLayout(plain)};
        plainRows.grid->setColumnStretch(1, 1);
        const std::vector<RendererSettingInfo> settings = pluginId.IsEmpty() ? std::vector<RendererSettingInfo>{}
                                                                             : rendererSettings(pluginId);
        if (pluginId.IsEmpty()) {
            plainRows.grid->addWidget(new QLabel(QObject::tr("The viewport has no renderer until it has drawn."), plain),
                                      plainRows.next++, 0, 1, 3);
        } else if (settings.empty()) {
            plainRows.grid->addWidget(new QLabel(QObject::tr("%1 has no settings of its own.").arg(name), plain), plainRows.next++, 0,
                                      1, 3);
        }
        usdcc::render::SettingSections sections(column, page, QString::fromStdString(pluginId.GetString()));
        std::set<std::string> folded;
        for (const RendererSettingGroup& group : pluginId.IsEmpty() ? std::vector<RendererSettingGroup>{}
                                                                    : rendererSettingGroups(pluginId)) {
            if (!group.expanded) folded.insert(group.name);
        }
        sections.setFoldedByDefault(std::move(folded));
        std::map<std::string, Rows> groupRows;
        std::vector<QLabel*> labels;
        const auto rowsOf = [&](const std::string& group) -> Rows& {
            if (group.empty()) return plainRows;
            if (const auto found = groupRows.find(group); found != groupRows.end()) return found->second;
            usdcc::ui::CategorySection* section = sections.section(group);
            auto* holder = new QWidget(section);
            auto* grid = new QGridLayout(holder);
            grid->setContentsMargins(0, 0, 0, 0);
            grid->setColumnStretch(1, 1);
            section->addRow(holder);
            return groupRows.emplace(group, Rows{grid}).first->second;
        };
        for (const RendererSettingInfo& setting : settings) {
            Rows& rows = rowsOf(setting.group);
            QGridLayout* grid = rows.grid;
            QWidget* content = grid->parentWidget();
            int& row = rows.next;
            const PXR_NS::TfToken key = setting.key;
            const PXR_NS::VtValue like = setting.defaultValue;
            const auto set = [source, key, like](const usdcc::core::SettingValue& value) {
                if (const std::optional<PXR_NS::VtValue> converted = toRendererValue(value, like)) source.set(key, converted);
            };
            const QString objectName = QStringLiteral("rendererSetting_%1").arg(QString::fromStdString(key.GetString()));
            QWidget* editor = nullptr;
            std::function<void(const usdcc::core::SettingValue&)> show;
            switch (setting.type) {
                case usdcc::core::SettingType::Bool: {
                    auto* box = new QCheckBox(QString::fromStdString(setting.label), content);
                    QObject::connect(box, &QCheckBox::toggled, box, [set](bool on) { set(on); });
                    show = [box](const usdcc::core::SettingValue& v) {
                        const QSignalBlocker block(box);
                        if (const bool* on = std::get_if<bool>(&v)) box->setChecked(*on);
                    };
                    editor = box;
                    break;
                }
                case usdcc::core::SettingType::Int: {
                    auto* spin = new QSpinBox(content);
                    spin->setRange(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
                    spin->setKeyboardTracking(false);  // a value per edit, not per key
                    QObject::connect(spin, &QSpinBox::valueChanged, spin, [set](int v) { set(v); });
                    show = [spin](const usdcc::core::SettingValue& v) {
                        const QSignalBlocker block(spin);
                        if (const int* number = std::get_if<int>(&v)) spin->setValue(*number);
                    };
                    editor = spin;
                    break;
                }
                case usdcc::core::SettingType::Float: {
                    auto* spin = new QDoubleSpinBox(content);
                    spin->setRange(-1e9, 1e9);
                    spin->setDecimals(4);
                    spin->setKeyboardTracking(false);
                    QObject::connect(spin, &QDoubleSpinBox::valueChanged, spin, [set](double v) { set(v); });
                    show = [spin](const usdcc::core::SettingValue& v) {
                        const QSignalBlocker block(spin);
                        if (const double* number = std::get_if<double>(&v)) spin->setValue(*number);
                    };
                    editor = spin;
                    break;
                }
                case usdcc::core::SettingType::Choice: {
                    auto* combo = new QComboBox(content);
                    for (const std::string& choice : setting.choices) combo->addItem(QString::fromStdString(choice));
                    QObject::connect(combo, &QComboBox::currentTextChanged, combo,
                                     [set](const QString& text) { set(text.toStdString()); });
                    show = [combo](const usdcc::core::SettingValue& v) {
                        const QSignalBlocker block(combo);
                        if (const std::string* text = std::get_if<std::string>(&v)) {
                            combo->setCurrentIndex(combo->findText(QString::fromStdString(*text)));
                        }
                    };
                    editor = combo;
                    break;
                }
                default: {
                    auto* edit = new QLineEdit(content);
                    QObject::connect(edit, &QLineEdit::editingFinished, edit, [set, edit]() { set(edit->text().toStdString()); });
                    show = [edit](const usdcc::core::SettingValue& v) {
                        const QSignalBlocker block(edit);
                        if (const std::string* text = std::get_if<std::string>(&v)) edit->setText(QString::fromStdString(*text));
                    };
                    editor = edit;
                    break;
                }
            }
            editor->setObjectName(objectName);
            editor->setToolTip(QString::fromStdString(setting.help.empty() ? key.GetString() : key.GetString() + "\n" + setting.help));
            if (setting.type != usdcc::core::SettingType::Bool) {
                labels.push_back(new QLabel(QString::fromStdString(setting.label), content));
                grid->addWidget(labels.back(), row, 0);
            }
            grid->addWidget(editor, row, setting.type == usdcc::core::SettingType::Bool ? 0 : 1, 1,
                            setting.type == usdcc::core::SettingType::Bool ? 2 : 1);
            QToolButton* reset = makeResetButton(content, objectName + QStringLiteral("_default"),
                                                 QObject::tr("Reset to the Settings > Renderers value"));
            QObject::connect(reset, &QToolButton::clicked, reset, [source, key]() { source.set(key, std::nullopt); });
            grid->addWidget(reset, row++, 2);
            state->updates.push_back([source, key, show, reset]() {
                const RendererSettingValues values = source.values();
                if (auto found = values.find(key); found != values.end()) {
                    if (const std::optional<usdcc::core::SettingValue> value = toSettingValue(found->second)) show(*value);
                }
                reset->setEnabled(source.overrides().contains(key));
            });
        }
        // One width for every label, so that the editors of one section start where the next
        // one's do.
        int labelWidth = 0;
        for (const QLabel* label : labels) labelWidth = std::max(labelWidth, label->sizeHint().width());
        for (QLabel* label : labels) label->setMinimumWidth(labelWidth);
        // Without a row of no group, its margins would be a gap above the first section.
        plain->setVisible(plainRows.next > 0);
        column->addStretch(1);
        scroll->setWidget(page);  // deletes the last renderer's
        for (const auto& update : state->updates) update();
        fit();
    };
    build();
    // Whoever switches: this dialog, another viewport's, a Render Settings panel or Settings.
    usdcc::ui::onSettingChanged(dialog, kRendererSettingsGroupedKey, build);
    const auto refresh = [source, state, build]() {
        if (source.renderer() != state->pluginId) {
            build();
            return;
        }
        for (const auto& update : state->updates) update();
    };
    QObject::connect(panel, &ViewportViewPanel::rendererSettingsChanged, dialog, refresh);
    QObject::connect(panel->hydraWindow(), &HydraViewportWindow::layersChanged, dialog, refresh);
    return dialog;
}
}  // namespace

namespace {
// The border setBorderColor() shows, in logical pixels.
constexpr int kViewportBorderWidth = 3;

// What holds the 3D view: its margin, when there is one, is the border.
class ViewportFrame : public QWidget {
public:
    using QWidget::QWidget;
    QColor color;

protected:
    void paintEvent(QPaintEvent*) override {
        if (!color.isValid() || !layout()) return;
        // The ring only: behind the 3D view, red would flash while it resizes.
        const QRegion ring = QRegion(rect()).subtracted(QRegion(rect().marginsRemoved(layout()->contentsMargins())));
        QPainter painter(this);
        for (const QRect& part : ring) painter.fillRect(part, color);
    }
};
}  // namespace

ViewportMenuEntries& ViewportMenuEntries::instance() {
    static ViewportMenuEntries entries;
    return entries;
}

void ViewportMenuEntries::add(ViewportMenuEntry entry) {
    for (ViewportMenuEntry& existing : m_entries) {
        if (existing.id == entry.id) {
            existing = std::move(entry);
            return;
        }
    }
    m_entries.push_back(std::move(entry));
}

void ViewportMenuEntries::remove(const std::string& id) {
    std::erase_if(m_entries, [&id](const ViewportMenuEntry& entry) { return entry.id == id; });
}

void ViewportMenuEntries::populate(QMenu* menu, ViewportViewPanel* viewport) const {
    bool separated = false;
    for (const ViewportMenuEntry& entry : m_entries) {
        if (!entry.run || (entry.applies && !entry.applies(viewport))) continue;
        // "Group/Action": the submenus are found by their title, or made.
        QStringList parts = entry.label.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (parts.isEmpty()) continue;
        if (!separated) {
            menu->addSeparator();
            separated = true;
        }
        const QString label = parts.takeLast();
        QMenu* parent = menu;
        for (const QString& part : parts) {
            QMenu* found = nullptr;
            for (QAction* action : parent->actions()) {
                if (action->menu() && action->text() == part) found = action->menu();
            }
            parent = found ? found : parent->addMenu(part);
        }
        QAction* action = parent->addAction(label);
        action->setObjectName(QStringLiteral("viewportMenuEntry_%1").arg(QString::fromStdString(entry.id)));
        if (entry.checked) {
            action->setCheckable(true);
            action->setChecked(entry.checked(viewport));
        }
        if (entry.enabled) action->setEnabled(entry.enabled(viewport));
        QPointer<ViewportViewPanel> target(viewport);
        QObject::connect(action, &QAction::triggered, viewport, [run = entry.run, target]() {
            if (target) run(target);
        });
    }
}

void ViewportViewPanel::setBorderColor(const QColor& color) {
    auto* frame = static_cast<ViewportFrame*>(m_viewportFrame);
    if (frame->color == color) return;
    frame->color = color;
    const int width = color.isValid() ? kViewportBorderWidth : 0;
    frame->layout()->setContentsMargins(width, width, width, width);
    frame->update();
}

QColor ViewportViewPanel::borderColor() const { return static_cast<ViewportFrame*>(m_viewportFrame)->color; }

namespace {
std::map<int, ViewportViewPanel::CloseGuard>& closeGuards() {
    static std::map<int, ViewportViewPanel::CloseGuard> guards;
    return guards;
}
}  // namespace

int ViewportViewPanel::addCloseGuard(CloseGuard guard) {
    static int lastId = 0;
    closeGuards().emplace(++lastId, std::move(guard));
    return lastId;
}

void ViewportViewPanel::removeCloseGuard(int id) { closeGuards().erase(id); }

bool ViewportViewPanel::canClose() {
    // A copy: a guard may remove itself, or another, while it asks.
    const auto guards = closeGuards();
    for (const auto& [id, guard] : guards) {
        if (guard && !guard(this)) return false;
    }
    return true;
}

ViewportViewPanel* ViewportViewPanel::activeViewport() {
    const std::vector<ViewportViewPanel*>& clicked = clickOrder();
    for (auto it = clicked.rbegin(); it != clicked.rend(); ++it) {
        if (!(*it)->isClosed()) return *it;
    }
    for (ViewportViewPanel* viewport : viewportList()) {
        if (!viewport->isClosed()) return viewport;
    }
    return nullptr;
}

std::vector<ViewportViewPanel*> ViewportViewPanel::openViewports() { return viewportList(); }

ViewportViewPanel* ViewportViewPanel::withId(int id) {
    for (ViewportViewPanel* viewport : viewportList()) {
        if (viewport->m_id == id) return viewport;
    }
    return nullptr;
}

usdcc::core::Signal<>& ViewportViewPanel::activeViewportChanged() {
    static usdcc::core::Signal<> signal;
    return signal;
}

usdcc::core::Signal<>& ViewportViewPanel::viewportsChanged() {
    static usdcc::core::Signal<> signal;
    return signal;
}

PXR_NS::TfToken ViewportViewPanel::rendererFor(const StageRefPtr& stage) {
    if (!stage) return {};
    const std::vector<ViewportViewPanel*>& clicked = clickOrder();
    for (auto it = clicked.rbegin(); it != clicked.rend(); ++it) {
        if ((*it)->currentStage() == stage) return (*it)->m_viewport->currentRendererPlugin();
    }
    for (ViewportViewPanel* viewport : viewportList()) {
        if (viewport->currentStage() == stage) return viewport->m_viewport->currentRendererPlugin();
    }
    return {};
}

ViewportViewPanel::~ViewportViewPanel() {
    const bool wasActive = activeViewport() == this;
    std::erase(viewportList(), this);
    std::erase(clickOrder(), this);
    if (wasActive) activeViewportChanged()();
    viewportsChanged()();
}

void ViewportViewPanel::makeActive() {
    const bool wasActive = activeViewport() == this;
    if (clickOrder().empty() || clickOrder().back() != this) {
        std::erase(clickOrder(), this);
        clickOrder().push_back(this);
        viewportsChanged()();
    }
    if (!wasActive) activeViewportChanged()();
}

ViewportViewPanel::ViewportViewPanel(StageManager* stageManager, StageRefPtr stage,
                                     std::shared_ptr<usdcc::tools::ToolSet> toolSet,
                                     std::shared_ptr<UndoManager> undoManager, const QString& title,
                                     QWidget* parent)
    : usdcc::ui::ViewPanel(stageManager, std::move(stage), title, parent),
      m_id(++s_lastViewportId),
      m_toolSet(std::move(toolSet)),
      m_undoManager(std::move(undoManager)) {
    // Not collapsible to a window edge: its picture is, or may be, a native window.
    setFeature(ads::CDockWidget::DockWidgetPinnable, false);
    auto* container = new QWidget(this);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(container);
    toolbar->setObjectName(QStringLiteral("panelToolbar"));  // styled by theme/app.qss
    toolbar->setAttribute(Qt::WA_StyledBackground);
    auto* toolbarLayout = new QHBoxLayout(toolbar);

    addPanelControls(toolbarLayout);

    // Embedded via createWindowContainer() (QWindow, not QOpenGLWidget) —
    // see hydra_viewport_window.h for why.
    m_viewport = new HydraViewportWindow();
    m_viewport->setDefaultRendererPlugin(defaultViewportRenderer());  // Settings > Viewport > Renderer
    m_viewport->setToolSet(m_toolSet);
    m_viewport->setDisplayOptions(displayOptions());
    // What isn't overridden follows Settings > Viewport as it changes.
    usdcc::ui::onSettingsChanged(this, [this](const std::string& key) {
        if (isViewportDisplayKey(key)) applyDisplay();
        if (isRendererSettingKey(key)) {
            applyRendererSettings();
            m_viewport->layerSettingsChanged();
        }
        if (isColorManagementKey(key)) notifyOptionsChanged();  // View Transform's Default (...)
    });
    // Nothing draws over a native window, so a border is a margin of this frame,
    // painted in its color (setBorderColor()).
    m_viewportFrame = new ViewportFrame(container);
    auto* frameLayout = new QVBoxLayout(m_viewportFrame);
    frameLayout->setContentsMargins(0, 0, 0, 0);
    QWidget* viewportContainer = QWidget::createWindowContainer(m_viewport, m_viewportFrame);
    frameLayout->addWidget(viewportContainer);

    layout->addWidget(toolbar);
    layout->addWidget(m_viewportFrame, 1);

    setContentWidget(container);

    // Closing asks the close guards first (canClose()); allowed, it hides the panel, as
    // ADS would have.
    setFeature(ads::CDockWidget::CustomCloseHandling, true);
    connect(this, &ads::CDockWidget::closeRequested, this, [this]() {
        if (canClose()) toggleView(false);
    });
    // Closed or reopened, by any route: another viewport may be the active one.
    connect(this, &ads::CDockWidget::viewToggled, this, []() { activeViewportChanged()(); });

    connect(m_viewport, &HydraViewportWindow::selectionRequested, this, &ViewportViewPanel::onSelectionRequested);
    // The options list the renderers, and tick the one in use, which a script can switch.
    connect(m_viewport, &HydraViewportWindow::rendererPluginsChanged, this, &ViewportViewPanel::notifyOptionsChanged);
    connect(m_viewport, &HydraViewportWindow::rendererChanged, this, &ViewportViewPanel::notifyOptionsChanged);
    connect(m_viewport, &HydraViewportWindow::layersChanged, this, &ViewportViewPanel::notifyOptionsChanged);
    // What a Material Editor's preview follows (rendererFor()).
    connect(m_viewport, &HydraViewportWindow::rendererPluginsChanged, this, []() { viewportsChanged()(); });
    connect(m_viewport, &HydraViewportWindow::rendererChanged, this, []() { viewportsChanged()(); });
    // The delegate's own settings: the first renderer's once there is one, and each new one's.
    connect(m_viewport, &HydraViewportWindow::rendererPluginsChanged, this, &ViewportViewPanel::applyRendererSettings);
    connect(m_viewport, &HydraViewportWindow::rendererChanged, this, &ViewportViewPanel::applyRendererSettings);
    // A click in the viewport focuses this panel, which makes its stage the
    // current one (CurrentStageTracker): ADS doesn't see the native window's
    // focus. Only the highlight moves; the viewport keeps the keyboard.
    connect(m_viewport, &HydraViewportWindow::pressed, this, [this]() {
        makeActive();
        if (dockManager()) dockManager()->setDockWidgetFocused(this);
    });
    // Files dragged in from the file manager (docs/done/FILE_DROP.md §3): a new prim under
    // the default prim, at the point under the cursor.
    HydraViewportWindow::DropHandler dropHandler;
    // Not named `data`: QWidget has a member of that name, which GCC's -Wshadow reports.
    // And prims dragged out of another stage's Outliner (docs/in-progress/CROSS_STAGE.md §6.2).
    // This stage's own rows aren't taken: there's nothing a viewport does with them. this->: the
    // constructor parameter `stageManager` shadows the accessor here.
    const auto primsOf = [this](const QMimeData* mime) {
        prim_drop::Source source = prim_drop::sourceOf(mime, this->stageManager());
        const StageRefPtr shown = currentStage();
        if (!shown || !source.usd || source.usd == shown->usdStage()) source.paths.clear();
        return source;
    };
    dropHandler.takes = [primsOf](const QMimeData* mime) {
        return !file_drop::droppedFiles(mime).empty() || !primsOf(mime).paths.empty();
    };
    dropHandler.hint = [this, primsOf](const QMimeData* mime, const HydraViewportWindow::DropPlace& place,
                                       Qt::KeyboardModifiers modifiers) {
        HydraViewportWindow::DropHint hint;
        const StageRefPtr dropStage = currentStage();
        if (const prim_drop::Source source = primsOf(mime); !source.paths.empty()) {
            QString problem;
            const file_drop::Target target = file_drop::viewportTarget(dropStage, place.hit, place.ray, place.right, &problem);
            const prim_drop::Plan plan =
                problem.isEmpty() ? prim_drop::planFor(source, dropStage, target, modifiers, place.prim) : prim_drop::Plan();
            hint.refused = !problem.isEmpty() || !plan.ok();
            hint.note = !problem.isEmpty() ? problem : plan.ok() ? plan.note
                                                                 : plan.refusal;
            if (!hint.refused) hint.point = target.point;
            return hint;
        }
        const std::vector<std::string> files = file_drop::droppedFiles(mime);
        if (!dropStage) {
            // A viewport with no stage opens the file, as File > Open Stage does (§2).
            const QString why = file_drop::whyNotOpen(files);
            hint.note = why.isEmpty() ? file_drop::openNote(files) : why;
            hint.refused = !why.isEmpty();
            return hint;
        }
        QString problem;
        const file_drop::Target target = file_drop::viewportTarget(dropStage, place.hit, place.ray, place.right, &problem);
        if (!problem.isEmpty()) {
            hint.note = problem;
            hint.refused = true;
            return hint;
        }
        const file_drop::Plan plan = file_drop::plan(dropStage, files, target, modifiers);
        hint.note = plan.ok() ? plan.note : plan.refusal;
        hint.refused = !plan.ok();
        if (plan.ok()) hint.point = target.point;
        return hint;
    };
    dropHandler.drop = [this, primsOf](const QMimeData* mime, const HydraViewportWindow::DropPlace& place,
                                       Qt::KeyboardModifiers modifiers) {
        const StageRefPtr dropStage = currentStage();
        if (const prim_drop::Source source = primsOf(mime); !source.paths.empty()) {
            if (!m_undoManager) return;
            const file_drop::Target target = file_drop::viewportTarget(dropStage, place.hit, place.ray, place.right);
            const PXR_NS::SdfPath under = place.prim;
            // Queued: out of the window's drop event, which the source's drag is waiting on.
            QMetaObject::invokeMethod(
                this,
                [this, source, dropStage, target, modifiers, under]() {
                    makeActive();
                    if (dockManager()) dockManager()->setDockWidgetFocused(this);
                    prim_drop::dropWithKeys(*this->stageManager(), *m_undoManager, source, dropStage, target, modifiers, under,
                                            QCursor::pos(), this);
                },
                Qt::QueuedConnection);
            return;
        }
        const std::vector<std::string> files = file_drop::droppedFiles(mime);
        if (!dropStage) {
            // Queued: out of the window's drop event, which the source's drag is waiting on.
            QMetaObject::invokeMethod(this, [files]() { file_drop::openFiles(files); }, Qt::QueuedConnection);
            return;
        }
        if (!m_undoManager) return;
        const file_drop::Target target = file_drop::viewportTarget(dropStage, place.hit, place.ray, place.right);
        // The prim under the cursor, for the menu's "to Chair" entries.
        const PXR_NS::SdfPath onto = place.prim;
        QMetaObject::invokeMethod(
            this,
            [this, dropStage, files, target, modifiers, onto]() {
                // The panel dropped on is the one worked in now, as after a click in it.
                makeActive();
                if (dockManager()) dockManager()->setDockWidgetFocused(this);
                // this->: the constructor parameter `stageManager` shadows the accessor here.
                if (modifiers.testFlag(Qt::AltModifier)) {
                    // The drop menu (docs/done/FILE_DROP.md §5), where the files were let go.
                    file_drop::showMenu(*this->stageManager(), *m_undoManager, dropStage, files, target, onto, QCursor::pos(), this);
                    return;
                }
                file_drop::dropInteractively(*this->stageManager(), *m_undoManager, dropStage, files, target, modifiers, this);
            },
            Qt::QueuedConnection);
    };
    m_viewport->setDropHandler(std::move(dropHandler));
    // Delete, on the stage's selection, as in the Outliner (docs/done/PRIM_DELETE.md).
    connect(m_viewport, &HydraViewportWindow::deleteRequested, this, [this]() {
        const StageRefPtr currentStageNow = currentStage();
        if (!m_undoManager || !currentStageNow) return;
        // this->: the constructor parameter `stageManager` shadows the accessor here.
        StageManager* stages = this->stageManager();
        deletePrimsAsking(*m_undoManager, stages, currentStageNow, stages->selectedPaths(currentStageNow), this);
    });
    connect(m_viewport, &HydraViewportWindow::clipboardRequested, this, [this](prim_clipboard::Command command) {
        const StageRefPtr currentStageNow = currentStage();
        if (!m_undoManager || !currentStageNow) return;
        prim_clipboard::run(command, *m_undoManager, this->stageManager(), currentStageNow, this);
    });
    connect(m_viewport, &HydraViewportWindow::cameraChanged, this, [this]() {
        if (activeViewport() == this) activeViewportChanged()();
        // NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage): `this` is never null; the analyzer misreads `activeViewport() == this`.
        runPendingFit();  // a resize: it may have a size now
    });
    connect(m_viewport, &HydraViewportWindow::firstFrameRendered, this, [this]() { runPendingFit(); });
    // Looking through another camera (docs/done/VIEWPORT_CAMERA.md): the active camera changed.
    connect(m_viewport, &HydraViewportWindow::stageCameraChanged, this, [this]() {
        if (activeViewport() == this) activeViewportChanged()();
    });
    // Drive (docs/done/VIEWPORT_CAMERA.md §2.2): each drag one undo step at the edit target; the
    // camera set to the orbit camera as it moves; a stronger layer that hides it ends it.
    connect(m_viewport, &HydraViewportWindow::driveStarted, this, [this]() {
        const StageRefPtr currentStageNow = currentStage();
        if (currentStageNow && m_undoManager) {
            m_undoManager->beginEdit(currentStageNow, tr("Move %1").arg(QString::fromStdString(m_viewport->stageCamera().GetName())));
        }
        m_driveProblem.clear();
    });
    connect(m_viewport, &HydraViewportWindow::driveMoved, this, [this]() {
        const StageRefPtr currentStageNow = currentStage();
        if (!currentStageNow || !m_driveProblem.empty()) return;
        const PXR_NS::UsdPrim prim = currentStageNow->usdStage()->GetPrimAtPath(m_viewport->stageCamera());
        const PXR_NS::UsdTimeCode time = currentStageNow->timeCode();
        const std::optional<PXR_NS::GfCamera> camera = stageCameraAt(prim, time);
        if (!camera) return;
        m_driveProblem = setCameraFromView(prim, m_viewport->orbitViewAsCamera(*camera), time);
    });
    connect(m_viewport, &HydraViewportWindow::driveFinished, this, [this]() {
        const StageRefPtr currentStageNow = currentStage();
        if (currentStageNow && m_undoManager && m_undoManager->isEditing(currentStageNow)) {
            if (m_driveProblem.empty()) {
                m_undoManager->endEdit(currentStageNow);
            } else {
                m_undoManager->cancelEdit(currentStageNow);  // it wouldn't show: as it was
            }
        }
        if (!m_driveProblem.empty()) {
            const usdcc::core::ToastRequest toast{.kind = usdcc::core::ToastKind::Warning,
                                                  .title = "Can't drive " + m_viewport->stageCamera().GetName()};
            USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Warning, "usdcc.viewport", toast, "{}", m_driveProblem);
            m_driveProblem.clear();
        }
    });
    connect(m_viewport, &HydraViewportWindow::navigationRefused, this, [this](const QString& why, bool locked) {
        const usdcc::core::ToastRequest toast{
            .kind = locked ? usdcc::core::ToastKind::Info : usdcc::core::ToastKind::Warning,
            .title = locked ? std::string("Camera locked") : "Can't drive " + m_viewport->stageCamera().GetName()};
        USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Info, "usdcc.viewport", toast, "{}",
                           locked ? why.toStdString() : why.toStdString() + " Left it for the viewport's own camera instead.");
    });
    connect(m_viewport, &HydraViewportWindow::stageCameraLost, this, [](const PXR_NS::SdfPath& path) {
        const usdcc::core::ToastRequest toast{.kind = usdcc::core::ToastKind::Warning, .title = "Camera gone"};
        USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Warning, "usdcc.viewport", toast,
                           "{} is no longer a camera of the stage: the viewport goes on from there with Persp.",
                           path.GetString());
    });
    // A HUD label's menu, under it (docs/done/VIEWPORT_HUD.md §3).
    connect(m_viewport, &HydraViewportWindow::hudMenuRequested, this, [this](HudItem item, QPoint globalPos) {
        makeActive();
        QMenu menu(window());
        populateHudMenu(&menu, item);
        if (!menu.isEmpty()) menu.exec(globalPos);
    });
    // The HUD's counts: a slice at a time, a moment after the last change.
    // Edits come in bursts: Color By's range is worked out again once they rest.
    m_coloringTimer = new QTimer(this);
    m_coloringTimer->setSingleShot(true);
    m_coloringTimer->setInterval(250);
    connect(m_coloringTimer, &QTimer::timeout, m_viewport, &HydraViewportWindow::refreshPrimvarColoring);
    m_countTimer = new QTimer(this);
    m_countTimer->setSingleShot(true);
    connect(m_countTimer, &QTimer::timeout, this, &ViewportViewPanel::runCounts);
    viewportList().push_back(this);
    viewportsChanged()();
    // One undo step per gizmo drag. The stage is remembered at the start so the
    // session is closed on the same stage it was opened on.
    connect(m_viewport, &HydraViewportWindow::toolEditStarted, this, [this](const QString& description) {
        if (m_undoManager && currentStage()) {
            m_toolEditStage = currentStage();
            m_undoManager->beginEdit(m_toolEditStage, description);
        }
    });
    connect(m_viewport, &HydraViewportWindow::toolEditFinished, this, [this]() {
        if (m_undoManager && m_toolEditStage) {
            m_undoManager->endEdit(m_toolEditStage);
            m_toolEditStage.reset();
        }
    });

    // NB: uses the `stageManager` constructor parameter directly, not the
    // stageManager() accessor — the parameter shadows it in this scope.
    m_selectionChangedConnection = stageManager->selectionChanged.connect(
        [this](StageRefPtr selectionStage, std::vector<PXR_NS::SdfPath> paths) {
            onStageSelectionChanged(selectionStage, std::move(paths));
        });

    refreshStageCombo();
    // The combo's initial selection can't trigger this itself: ViewPanel
    // already holds the initial stage, so setStage() sees it as unchanged.
    onStageChanged(currentStage());
}

void ViewportViewPanel::onStageChanged(const StageRefPtr& stage) {
    m_viewport->setStage(stage ? stage->usdStage() : PXR_NS::UsdStageRefPtr());
    // The stage's time, which every panel on it shares (docs/done/ANIMATION.md §4.1).
    m_viewport->setTime(stage ? stage->timeCode() : PXR_NS::UsdTimeCode::Default());
    m_timeConnection = {};
    // Overlays get the stage's own state: the primvar elements (docs/done/PRIMVAR_VIEWER.md §9.2).
    m_viewport->setOverlayStage(stage);
    m_elementsConnection = stage ? stage->primvarElementsChanged.connect([this]() { m_viewport->scheduleFrame(); })
                                 : usdcc::core::Signal<>::Connection();
    // What Select Elements shows with Pick on Auto is the focus's domain.
    m_focusConnection = stage ? stage->primvarFocusChanged.connect([this](const std::string&) { m_viewport->scheduleFrame(); })
                              : usdcc::core::Signal<const std::string&>::Connection();
    m_elementHoverConnection = stage ? stage->primvarElementHoverChanged.connect([this]() { m_viewport->scheduleFrame(); })
                                     : usdcc::core::Signal<>::Connection();
    m_viewport->setSelectedPaths(stageManager()->selectedPaths(stage));
    if (activeViewport() == this) activeViewportChanged()();  // the active camera's stage
    viewportsChanged()();
    m_countsOn = countsWanted();
    recountStage(true);
    recountSelection(true);
    if (!stage) {
        m_stageChangedConnection = {};
        m_targetConnection = {};
        m_editTargetConnection = {};
        m_viewport->setTargetXformOp(PXR_NS::TfToken());
        m_viewport->scheduleFrame();
        return;
    }
    // The viewport only draws when asked: redraw after every edit, wherever it
    // came from (undo/redo, another panel, a script) — scheduleFrame() folds a
    // burst of notices into one frame.
    m_stageChangedConnection = stage->changed.connect([this](const StageChanges& changes) {
        if (m_viewport->primvarColoring().active()) m_coloringTimer->start();
        m_viewport->refreshPrimvarVisualizations();
        m_viewport->scheduleFrame();
        // The camera orbits about the stage's up axis, which Layer Properties can change.
        m_viewport->stageUpAxisMayHaveChanged();
        // The stage camera looked through, or one of its parents, moved, changed lens or went.
        if (const PXR_NS::SdfPath camera = m_viewport->stageCamera(); !camera.IsEmpty()) {
            const auto touches = [&camera](const PXR_NS::SdfPath& path) { return camera.HasPrefix(path.GetPrimPath()); };
            if (std::any_of(changes.resyncedPaths.begin(), changes.resyncedPaths.end(), touches) ||
                std::any_of(changes.changedInfoOnlyPaths.begin(), changes.changedInfoOnlyPaths.end(), touches)) {
                m_viewport->stageCameraEdited();
            }
        }
        // The HUD's counts change with what's there, and with what decides whether it's
        // drawn or how big it is; not with a transform or a color.
        static const PXR_NS::TfToken counted[] = {
            PXR_NS::TfToken("points"), PXR_NS::TfToken("faceVertexCounts"), PXR_NS::TfToken("visibility"),
            PXR_NS::TfToken("purpose"), PXR_NS::TfToken("protoIndices"), PXR_NS::TfToken("prototypes")};
        bool recount = !changes.resyncedPaths.empty();
        for (const PXR_NS::SdfPath& path : changes.changedInfoOnlyPaths) {
            if (recount) break;
            recount = path.IsPropertyPath() && std::find(std::begin(counted), std::end(counted), path.GetNameToken()) != std::end(counted);
        }
        if (recount) {
            recountStage(false);
            recountSelection(false);
        }
    });
    m_targetConnection = stage->targetXformOpChanged.connect([this]() { syncTarget(); });
    m_timeConnection = stage->timeChanged.connect([this](double time) { m_viewport->setTime(PXR_NS::UsdTimeCode(time)); });
    // The HUD names the edit target when it isn't the root layer.
    m_editTargetConnection = stage->editTargetChanged.connect([this]() { m_viewport->refreshHud(); });
    syncTarget();
    // A stage is first seen through the camera its render settings name
    // (docs/done/VIEWPORT_CAMERA.md §3). A workspace's camera stands instead, and a session's,
    // restored after this, replaces it.
    if (m_cameraSpec.isEmpty()) {
        if (const PXR_NS::SdfPath camera = renderSettingsCamera(stage->usdStage()); !camera.IsEmpty()) {
            m_viewport->setStageCamera(camera);
        }
    }
    // A view following the current stage frames each stage it's given (§3.5.4).
    if (followsCurrentStage() && !m_cameraSpec.isEmpty() && !lookThroughSpecCamera()) {
        const QString fit = m_cameraSpec.value(QStringLiteral("fit")).toString(QStringLiteral("stage"));
        if (fit != QLatin1String("none")) fitView(fit);
    }
}

void ViewportViewPanel::resetCamera() {
    // Detached from a stage camera: back to it first (docs/done/VIEWPORT_CAMERA.md §2.1).
    if (backToCamera()) return;
    if (m_viewport->refusedByLock()) return;
    const CameraView view = m_viewport->isLookingThroughStageCamera() ? CameraView::Persp : m_viewport->view();
    const bool orthographic = !m_viewport->isLookingThroughStageCamera() && m_viewport->isOrthographic();
    m_viewport->setCameraState({});
    // A field of view taken from a stage camera goes too: the workspace's, or the default.
    m_viewport->setFieldOfView(m_cameraSpec.value(QStringLiteral("fov")).toDouble(HydraViewportWindow::verticalFieldOfView()));
    if (view != CameraView::Persp || orthographic) m_viewport->setView(view, orthographic);
}

ViewportViewPanel* ViewportViewPanel::viewportFor(const StageRefPtr& stage) {
    if (!stage) return nullptr;
    ViewportViewPanel* active = activeViewport();
    if (active && active->currentStage() == stage) return active;
    for (ViewportViewPanel* viewport : openViewports()) {
        if (viewport->currentStage() == stage) return viewport;
    }
    return nullptr;
}

bool ViewportViewPanel::lookThrough(const PXR_NS::SdfPath& path) { return m_viewport->setStageCamera(path); }

bool ViewportViewPanel::backToCamera() {
    const PXR_NS::SdfPath camera = m_viewport->detachedFrom();
    return !camera.IsEmpty() && m_viewport->setStageCamera(camera);
}

PXR_NS::GfCamera ViewportViewPanel::viewAsCamera(const PXR_NS::GfCamera& like) const {
    // What the orbit camera sees in the gate (docs/done/VIEWPORT_CAMERA.md §4), not the overscan
    // around it.
    return m_viewport->orbitViewAsCamera(like);
}

bool ViewportViewPanel::copyViewToCamera() {
    const StageRefPtr stage = currentStage();
    const PXR_NS::SdfPath path = m_viewport->detachedFrom();
    if (!stage || path.IsEmpty()) return false;
    const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
    const PXR_NS::UsdTimeCode time = stage->timeCode();
    const std::optional<PXR_NS::GfCamera> camera = stageCameraAt(prim, time);
    std::string problem = camera ? whyNotSetCamera(prim) : std::string("It's no longer on the stage.");
    if (camera && problem.empty()) {
        const PXR_NS::GfCamera wanted = viewAsCamera(*camera);
        const auto edit = [&]() {
            problem = setCameraFromView(prim, wanted, time);
            return problem.empty();
        };
        // Undone at once when the edit wouldn't show (a stronger layer).
        if (m_undoManager) {
            m_undoManager->apply(stage, tr("Copy View to %1").arg(QString::fromStdString(path.GetName())), edit);
        } else {
            edit();
        }
    }
    if (!problem.empty()) {
        const usdcc::core::ToastRequest toast{.kind = usdcc::core::ToastKind::Warning,
                                              .title = "Can't copy the view to " + path.GetName()};
        USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Warning, "usdcc.viewport", toast, "{}", problem);
        return false;
    }
    return m_viewport->setStageCamera(path);
}

PXR_NS::SdfPath ViewportViewPanel::newCameraFromView() {
    const StageRefPtr stage = currentStage();
    // Through a stage camera, the view is that camera's: there's nothing new to make.
    if (!stage || m_viewport->isLookingThroughStageCamera()) return {};
    const auto refuse = [](const std::string& why) {
        const usdcc::core::ToastRequest toast{.kind = usdcc::core::ToastKind::Warning, .title = "Can't make a camera"};
        USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Warning, "usdcc.viewport", toast, "{}", why);
    };
    // Where Create puts a prim with nothing selected (docs/done/CREATE_MENU.md §3).
    const prim_actions::CreateTarget target = prim_actions::createTarget(stage, {});
    if (!target.problem.isEmpty()) {
        refuse(target.problem.toStdString());
        return {};
    }
    PXR_NS::GfCamera like;
    const PXR_NS::GfRange1d nearFar = m_viewport->frustum().GetNearFar();
    like.SetClippingRange(PXR_NS::GfRange1f(static_cast<float>(nearFar.GetMin()), static_cast<float>(nearFar.GetMax())));
    const PXR_NS::GfCamera wanted = viewAsCamera(like);
    PXR_NS::SdfPath made;
    const auto edit = [&]() {
        made = defineCameraFromView(stage->usdStage(), target.parent, wanted, stage->timeCode());
        return !made.IsEmpty();
    };
    if (!(m_undoManager ? m_undoManager->apply(stage, tr("New Camera from View"), edit) : edit())) {
        refuse("The camera couldn't be defined in the edit target.");
        return {};
    }
    stage->primCreated(made);
    m_viewport->setStageCamera(made);
    return made;
}

bool ViewportViewPanel::lookThroughSpecCamera() {
    const QString path = m_cameraSpec.value(QStringLiteral("path")).toString();
    const StageRefPtr stage = currentStage();
    if (path.isEmpty() || !stage) return false;
    PXR_NS::SdfPath camera;
    if (path == QLatin1String("first")) {
        const std::vector<PXR_NS::SdfPath> cameras = stageCameraPaths(stage->usdStage());
        if (cameras.empty()) return false;
        camera = cameras.front();
    } else if (PXR_NS::SdfPath::IsValidPathString(path.toStdString())) {
        camera = PXR_NS::SdfPath(path.toStdString());
    }
    return !camera.IsEmpty() && m_viewport->setStageCamera(camera);
}

void ViewportViewPanel::applyWorkspaceCamera(const QJsonObject& camera) {
    m_cameraSpec = camera;
    const CameraView view =
        cameraViewFromName(camera.value(QStringLiteral("view")).toString().toStdString()).value_or(CameraView::Persp);
    std::optional<bool> orthographic;
    const QString projection = camera.value(QStringLiteral("projection")).toString();
    if (!projection.isEmpty()) orthographic = projection == QLatin1String("orthographic");
    m_viewport->setView(view, orthographic);

    HydraViewportWindow::CameraState state = m_viewport->cameraState();
    state.yaw = camera.value(QStringLiteral("yaw")).toDouble(state.yaw);
    state.pitch = camera.value(QStringLiteral("pitch")).toDouble(state.pitch);
    const QJsonArray target = camera.value(QStringLiteral("target")).toArray();
    const bool placed = target.size() == 3 || camera.contains(QStringLiteral("distance")) || camera.contains(QStringLiteral("size"));
    if (target.size() == 3) state.target = PXR_NS::GfVec3d(target[0].toDouble(), target[1].toDouble(), target[2].toDouble());
    state.distance = camera.value(QStringLiteral("distance")).toDouble(state.distance);
    state.orthoSize = camera.value(QStringLiteral("size")).toDouble(state.orthoSize);
    m_viewport->setCameraState(state);
    if (camera.value(QStringLiteral("fov")).isDouble()) m_viewport->setFieldOfView(camera.value(QStringLiteral("fov")).toDouble());
    // A stage camera to look through (§3.5.5): where the stage has it, nothing to fit.
    if (lookThroughSpecCamera()) return;

    // Exact placement means no fit, unless asked for.
    const QString fit = camera.value(QStringLiteral("fit")).toString(placed ? QStringLiteral("none") : QStringLiteral("stage"));
    if (fit != QLatin1String("none")) fitView(fit);
}

QString ViewportViewPanel::workspaceView() const {
    const QString view = QString::fromLatin1(cameraViewName(m_viewport->view()));
    return m_viewport->isOrthographic() ? view + QStringLiteral("/orthographic") : view;
}

QJsonObject ViewportViewPanel::workspaceCamera() const {
    QJsonObject camera;
    const CameraView view = m_viewport->view();
    camera.insert(QStringLiteral("view"), QString::fromLatin1(cameraViewName(view)));
    // Only when it isn't the view's usual one.
    if (m_viewport->isOrthographic() != (view != CameraView::Persp)) {
        camera.insert(QStringLiteral("projection"),
                      m_viewport->isOrthographic() ? QStringLiteral("orthographic") : QStringLiteral("perspective"));
    }
    if (m_viewport->isLookingThroughStageCamera()) {
        camera.insert(QStringLiteral("path"), QString::fromStdString(m_viewport->stageCamera().GetString()));
    }
    if (view == CameraView::Persp && camera.size() == 1) return {};
    return camera;
}

bool ViewportViewPanel::fitView(const QString& what) {
    if (!currentStage()) return false;
    if (!m_viewport->isExposed() || m_viewport->width() <= 1 || m_viewport->height() <= 1) {
        m_pendingFit = what;
        return true;
    }
    m_pendingFit.clear();
    return fitNow(what, true);
}

void ViewportViewPanel::runPendingFit() {
    if (m_pendingFit.isEmpty() || !m_viewport->isExposed() || m_viewport->width() <= 1 || m_viewport->height() <= 1) return;
    const QString what = std::exchange(m_pendingFit, QString());
    fitNow(what, true);
}

bool ViewportViewPanel::fitNow(const QString& what, bool quiet) {
    const StageRefPtr stage = currentStage();
    if (!stage) return false;
    const std::vector<PXR_NS::SdfPath> selection =
        what == QLatin1String("stage") ? std::vector<PXR_NS::SdfPath>() : stageManager()->selectedPaths(stage);
    const PXR_NS::TfTokenVector purposes = viewportPurposes(displayOptions());
    std::optional<PXR_NS::GfRange3d> bounds = measuredBounds(stage->usdStage(), selection, stage->timeCode(), purposes);
    // A selected light or camera where they are drawn: its shape, or round its symbol, which
    // measuredBounds() has nothing for (a distant or dome light, or a camera, has no extent).
    if (!selection.empty()) {
        const auto add = [&bounds](const std::optional<PXR_NS::GfRange3d>& more) {
            if (more) bounds = bounds ? PXR_NS::GfRange3d::GetUnion(*bounds, *more) : *more;
        };
        // Selected Only draws what's selected, so it frames it too.
        if (displayOptions().lightGizmos != GizmoDisplay::Off) add(lightBounds(stage->usdStage(), selection, stage->timeCode(), purposes));
        if (displayOptions().cameraGizmos != GizmoDisplay::Off) add(cameraBounds(stage->usdStage(), selection, stage->timeCode(), purposes));
    }
    // Quietly, a selection with no bounds fits the stage instead.
    if (!bounds && quiet && !selection.empty()) bounds = measuredBounds(stage->usdStage(), {}, stage->timeCode(), purposes);
    if (!bounds) {
        if (quiet) return false;
        const usdcc::core::ToastRequest toast{.kind = usdcc::core::ToastKind::Warning, .title = "Nothing to fit to view"};
        if (selection.empty()) {
            USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Warning, "usdcc.viewport", toast, "The stage has no geometry.");
        } else if (selection.size() == 1) {
            USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Warning, "usdcc.viewport", toast,
                               "{} has no bounds.", selection.front().GetName());
        } else {
            USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Warning, "usdcc.viewport", toast,
                               "None of the {} selected prims has bounds.", selection.size());
        }
        return false;
    }
    m_viewport->frameBox(*bounds);
    return true;
}

void ViewportViewPanel::fitAllViews(const QString& what) {
    for (ViewportViewPanel* viewport : openViewports()) {
        if (!viewport->isClosed() && viewport->isVisible()) viewport->fitView(what);
    }
}

QAction* ViewportViewPanel::addFitAllViewsAction(QWidget* window) {
    usdcc::core::Settings::instance().define({
        .key = kFitAllViewsShortcutKey,
        .category = "Shortcuts",
        .group = "Viewport",
        .label = "Fit all views",
        .description = "Frame the selected prims in every viewport on screen, or the whole stage when nothing is selected.",
        .type = usdcc::core::SettingType::Shortcut,
        .defaultValue = std::string("Shift+F"),
    });
    auto* action = new QAction(tr("Fit All Views"), window);
    action->setObjectName(QStringLiteral("fitAllViewsAction"));
    action->setShortcutContext(Qt::ApplicationShortcut);  // as Fit to View
    usdcc::ui::bindShortcut(action, kFitAllViewsShortcutKey);
    window->addAction(action);
    connect(action, &QAction::triggered, window, []() { fitAllViews(); });
    return action;
}

bool ViewportViewPanel::countsWanted() const {
    const HydraViewportWindow::DisplayOptions shown = displayOptions();
    return shown.hud && shown.hudStats && currentStage();
}

void ViewportViewPanel::recountStage(bool reset) {
    m_stageCountJob.reset();
    if (reset || !countsWanted()) m_counts.stage.reset();
    if (countsWanted()) {
        m_countedPurposes = viewportPurposes(displayOptions());
        m_stageCountJob = std::make_unique<SceneCountJob>(currentStage()->usdStage(), std::vector<PXR_NS::SdfPath>{},
                                                          m_countedPurposes);
        m_stageCountSlices = 0;
        m_countTimer->start(100);  // a moment after the last change
    }
    publishCounts();
}

void ViewportViewPanel::recountSelection(bool reset) {
    m_selectionCountJob.reset();
    const std::vector<PXR_NS::SdfPath> selection =
        currentStage() ? stageManager()->selectedPaths(currentStage()) : std::vector<PXR_NS::SdfPath>{};
    if (reset || selection.empty() || !countsWanted()) m_counts.selection.reset();
    if (countsWanted() && !selection.empty()) {
        m_countedPurposes = viewportPurposes(displayOptions());
        m_selectionCountJob = std::make_unique<SceneCountJob>(currentStage()->usdStage(), countRoots(selection),
                                                              m_countedPurposes);
        m_selectionCountSlices = 0;
        // Debounced, so drag-selecting doesn't count every step of the way.
        m_countTimer->start(100);
    }
    publishCounts();
}

void ViewportViewPanel::runCounts() {
    // About half a frame each time round, then the UI gets its turn.
    QElapsedTimer slice;
    slice.start();
    while (slice.elapsed() < 8) {
        // The selection first: it's what the user is looking at, and usually small.
        if (m_selectionCountJob) {
            if (m_selectionCountJob->step(256)) {
                m_counts.selection = m_selectionCountJob->counts();
                m_selectionCountJob.reset();
            }
        } else if (m_stageCountJob) {
            if (m_stageCountJob->step(256)) {
                m_counts.stage = m_stageCountJob->counts();
                m_stageCountJob.reset();
            }
        } else {
            break;
        }
    }
    // Still under way after a slice: the old numbers aren't right any more.
    if (m_selectionCountJob && ++m_selectionCountSlices > 1) m_counts.selection.reset();
    if (m_stageCountJob && ++m_stageCountSlices > 1) m_counts.stage.reset();
    publishCounts();
    if (m_selectionCountJob || m_stageCountJob) m_countTimer->start(0);
}

void ViewportViewPanel::publishCounts() { m_viewport->setHudCounts(m_counts); }

void ViewportViewPanel::syncTarget() {
    const std::vector<PXR_NS::SdfPath> selection = stageManager()->selectedPaths(currentStage());
    m_viewport->setTargetXformOp(selection.empty() || !currentStage() ? PXR_NS::TfToken()
                                                                      : currentStage()->targetXformOpFor(selection.front()));
}

void ViewportViewPanel::onSelectionRequested(std::vector<PXR_NS::SdfPath> paths) {
    stageManager()->setSelectedPaths(currentStage(), std::move(paths));
}

void ViewportViewPanel::onStageSelectionChanged(StageRefPtr stage, std::vector<PXR_NS::SdfPath> paths) {
    if (stage == currentStage()) {
        m_viewport->setSelectedPaths(std::move(paths));
        syncTarget();
        recountSelection(false);
    }
}

HydraViewportWindow::DisplayOptions ViewportViewPanel::displayOptions() const {
    return m_displayOverrides.applyTo(defaultViewportDisplay());
}

void ViewportViewPanel::setDisplayOverrides(const ViewportDisplayOverrides& overrides) {
    if (overrides == m_displayOverrides) return;
    m_displayOverrides = overrides;
    applyDisplay();
}

void ViewportViewPanel::applyDisplay() {
    m_viewport->setDisplayOptions(displayOptions());
    // The counts: wanted now and not before, or the purposes they count changed.
    const bool wanted = countsWanted();
    if (wanted != m_countsOn || (wanted && viewportPurposes(displayOptions()) != m_countedPurposes)) {
        m_countsOn = wanted;
        recountStage(true);
        recountSelection(true);
    }
    Q_EMIT displayChanged();
    notifyOptionsChanged();  // Show Grid's tick, Use Settings Defaults
}

void ViewportViewPanel::editOverrides(const std::function<void(ViewportDisplayOverrides&)>& change) {
    ViewportDisplayOverrides overrides = m_displayOverrides;
    change(overrides);
    setDisplayOverrides(overrides);
}

QDialog* ViewportViewPanel::showDisplayDialog() {
    if (!m_displayDialog) m_displayDialog = makeDisplayDialog(this);
    m_displayDialog->show();
    m_displayDialog->raise();
    m_displayDialog->activateWindow();
    return m_displayDialog;
}

void ViewportViewPanel::setRendererOverrides(const RendererOverrides& overrides) {
    RendererOverrides kept = overrides;
    std::erase_if(kept, [](const auto& entry) { return entry.second.empty(); });
    if (kept == m_rendererOverrides) return;
    m_rendererOverrides = std::move(kept);
    applyRendererSettings();
}

void ViewportViewPanel::setRendererOverride(const PXR_NS::TfToken& pluginId, const PXR_NS::TfToken& key,
                                            const std::optional<PXR_NS::VtValue>& value) {
    RendererOverrides overrides = m_rendererOverrides;
    if (value) {
        overrides[pluginId][key] = *value;
    } else if (auto found = overrides.find(pluginId); found != overrides.end()) {
        found->second.erase(key);
    }
    setRendererOverrides(overrides);
}

RendererSettingValues ViewportViewPanel::rendererSettingValues(const PXR_NS::TfToken& pluginId) const {
    const auto found = m_rendererOverrides.find(pluginId);
    return rendererSettingValuesWith(pluginId, found == m_rendererOverrides.end() ? RendererSettingValues{} : found->second);
}

void ViewportViewPanel::applyRendererSettings() {
    const PXR_NS::TfToken pluginId = m_viewport->currentRendererPlugin();
    RendererState state{pluginId, pluginId.IsEmpty() ? RendererSettingValues{} : rendererSettingValues(pluginId),
                        m_rendererOverrides};
    if (!pluginId.IsEmpty()) m_viewport->setRendererSettings(pluginId, state.values);
    Q_EMIT rendererSettingsChanged();
    if (state == m_toldRendererState) return;
    m_toldRendererState = std::move(state);
    anyRendererSettingsChanged()(this);
}

void ViewportViewPanel::setRenderer(const PXR_NS::TfToken& pluginId) {
    m_viewport->setRendererPlugin(pluginId);  // with an engine, rendererChanged() applies them already
    applyRendererSettings();
}

usdcc::core::Signal<ViewportViewPanel*>& ViewportViewPanel::anyRendererSettingsChanged() {
    static usdcc::core::Signal<ViewportViewPanel*> signal;
    return signal;
}

QDialog* ViewportViewPanel::showRendererSettingsDialog() {
    if (!m_rendererSettingsDialog) {
        const auto renderer = [this]() { return m_viewport->currentRendererPlugin(); };
        RendererSettingsSource source;
        source.objectName = QStringLiteral("viewportRendererSettingsDialog");
        source.renderer = renderer;
        source.title = [this]() { return windowTitle(); };
        source.values = [this, renderer]() { return rendererSettingValues(renderer()); };
        source.overrides = [this, renderer]() {
            const auto found = m_rendererOverrides.find(renderer());
            return found == m_rendererOverrides.end() ? RendererSettingValues{} : found->second;
        };
        source.set = [this, renderer](const PXR_NS::TfToken& key, const std::optional<PXR_NS::VtValue>& value) {
            setRendererOverride(renderer(), key, value);
        };
        m_rendererSettingsDialog = makeRendererSettingsDialog(this, source);
    }
    m_rendererSettingsDialog->show();
    m_rendererSettingsDialog->raise();
    m_rendererSettingsDialog->activateWindow();
    return m_rendererSettingsDialog;
}

QDialog* ViewportViewPanel::showLayersDialog() {
    if (!m_layersDialog) m_layersDialog = makeViewportLayersDialog(this);
    m_layersDialog->show();
    m_layersDialog->raise();
    m_layersDialog->activateWindow();
    return m_layersDialog;
}

QDialog* ViewportViewPanel::showLayerSettingsDialog(const std::string& id) {
    if (!m_viewport->layer(id)) return nullptr;
    if (m_layerSettingsDialog && m_layerSettingsDialogOf != id) {
        m_layerSettingsDialog->close();
        m_layerSettingsDialog = nullptr;
    }
    if (!m_layerSettingsDialog) {
        // A copy: the layer may be gone when the dialog asks.
        const auto layer = [this, id]() {
            const ViewportLayer* found = m_viewport->layer(id);
            return found ? *found : ViewportLayer{};
        };
        RendererSettingsSource source;
        source.objectName = QStringLiteral("layerRendererSettingsDialog");
        source.renderer = [layer]() { return layer().renderer; };
        source.title = [this, layer]() { return tr("Layer %1").arg(m_viewport->layerTitle(layer())); };
        source.values = [layer]() {
            const ViewportLayer now = layer();
            return rendererSettingValuesWith(now.renderer, now.settings);
        };
        source.overrides = [layer]() { return layer().settings; };
        source.set = [this, id](const PXR_NS::TfToken& key, const std::optional<PXR_NS::VtValue>& value) {
            setLayerSetting(id, key, value);
        };
        QDialog* dialog = makeRendererSettingsDialog(this, source);
        connect(m_viewport, &HydraViewportWindow::layersChanged, dialog, [this, dialog, id]() {
            if (!m_viewport->layer(id)) dialog->close();
        });
        m_layerSettingsDialog = dialog;
        m_layerSettingsDialogOf = id;
    }
    m_layerSettingsDialog->show();
    m_layerSettingsDialog->raise();
    m_layerSettingsDialog->activateWindow();
    return m_layerSettingsDialog;
}

void ViewportViewPanel::setLayerSetting(const std::string& id, const PXR_NS::TfToken& key,
                                        const std::optional<PXR_NS::VtValue>& value) {
    m_viewport->editLayer(id, [&](ViewportLayer& layer) {
        if (value) {
            layer.settings[key] = *value;
        } else {
            layer.settings.erase(key);
        }
    });
}

usdcc::ui::ViewPanel* ViewportViewPanel::duplicate(QWidget* parent) const {
    auto* copy = new ViewportViewPanel(stageManager(), currentStage(), m_toolSet, m_undoManager, windowTitle(), parent);
    copy->setDisplayOverrides(m_displayOverrides);
    copy->setRendererOverrides(m_rendererOverrides);
    copy->m_viewport->setLayers(m_viewport->layers());
    copy->m_viewport->setBaseShown(m_viewport->isBaseShown());
    copy->m_viewport->setHiddenOverlays(m_viewport->hiddenOverlays());
    copy->setRenderPass(renderPass());
    copy->setPrimvarColoring(primvarColoring());
    copy->setPrimvarVisualizations(primvarVisualizations());

    // Renderer selection and camera state: the duplicate's HydraViewportWindow
    // has no GL context yet (it's created lazily on first expose), so it has
    // no renderers to pick from until rendererPluginsChanged() fires. Apply
    // both once that happens rather than immediately. Once: it fires again each time the
    // surface is made again, and the copy's camera has moved on since.
    const PXR_NS::TfToken rendererPluginId = m_viewport->currentRendererPlugin();
    const HydraViewportWindow::CameraState cameraState = m_viewport->cameraState();
    const double fov = m_viewport->fieldOfView();
    const PXR_NS::SdfPath stageCamera = m_viewport->stageCamera();
    connect(copy->m_viewport, &HydraViewportWindow::rendererPluginsChanged, copy, [copy, rendererPluginId, cameraState, fov, stageCamera]() {
                const std::vector<PXR_NS::TfToken> plugins = copy->m_viewport->rendererPlugins();
                if (std::find(plugins.begin(), plugins.end(), rendererPluginId) != plugins.end()) {
                    copy->m_viewport->setRendererPlugin(rendererPluginId);
                }
                copy->m_viewport->setCameraState(cameraState);
                copy->m_viewport->setFieldOfView(fov);
                if (!stageCamera.IsEmpty()) copy->m_viewport->setStageCamera(stageCamera); }, Qt::SingleShotConnection);

    return copy;
}

void ViewportViewPanel::setRenderPass(const PXR_NS::SdfPath& pass) {
    if (pass == renderPass()) return;
    m_viewport->setRenderPass(pass);
    notifyOptionsChanged();
    viewportsChanged()();
}

const PXR_NS::SdfPath& ViewportViewPanel::renderPass() const { return m_viewport->renderPass(); }

void ViewportViewPanel::addRenderPassEntries(QMenu* menu) {
    const PXR_NS::SdfPath shown = m_viewport->shownRenderPass();
    const std::vector<PXR_NS::SdfPath> passes =
        currentStage() ? usdcc::render::renderPassPrims(currentStage()->usdStage()) : std::vector<PXR_NS::SdfPath>();
    menu->setEnabled(!passes.empty());
    auto* group = new QActionGroup(menu);
    const auto add = [&](const QString& label, const PXR_NS::SdfPath& path) {
        QAction* action = menu->addAction(label);
        action->setObjectName(QStringLiteral("renderPass:") + QString::fromStdString(path.GetString()));
        action->setCheckable(true);
        action->setChecked(path == shown);
        group->addAction(action);
        connect(action, &QAction::triggered, this, [this, path]() { setRenderPass(path); });
    };
    add(tr("None"), PXR_NS::SdfPath());
    for (const PXR_NS::SdfPath& path : passes) add(QString::fromStdString(path.GetName()).replace(QLatin1Char('&'), QStringLiteral("&&")), path);
}

void ViewportViewPanel::setPrimvarColoring(const PrimvarColoring& coloring) {
    if (coloring == m_viewport->primvarColoring()) return;
    m_viewport->setPrimvarColoring(coloring);
    notifyOptionsChanged();
}

const PrimvarColoring& ViewportViewPanel::primvarColoring() const { return m_viewport->primvarColoring(); }

void ViewportViewPanel::setPrimvarVisualizations(const PrimvarVisualizations& visualizations) {
    if (visualizations == m_viewport->primvarVisualizations()) return;
    m_viewport->setPrimvarVisualizations(visualizations);
    notifyOptionsChanged();
}

const PrimvarVisualizations& ViewportViewPanel::primvarVisualizations() const { return m_viewport->primvarVisualizations(); }

void ViewportViewPanel::toggleVisualization(const std::string& subject, const std::string& visualizer, bool on) {
    const StageRefPtr& stage = currentStage();
    setPrimvarVisualizations(ViewportVisualizers::toggled(primvarVisualizations(), subject, visualizer, on,
                                                          stage ? stage->usdStage() : PXR_NS::UsdStageRefPtr(),
                                                          stage ? stageManager()->selectedPaths(stage) : std::vector<PXR_NS::SdfPath>(),
                                                          stage ? stage->timeCode() : PXR_NS::UsdTimeCode::Default()));
}

void ViewportViewPanel::populateVisualizeMenu(QMenu* menu) {
    menu->setObjectName(QStringLiteral("visualizeMenu"));
    menu->setToolTipsVisible(true);
    const PrimvarVisualizations current = primvarVisualizations();
    // What the selected prims and those under them can draw: each subject with the visualizers
    // its prim type has for it, the closest first; then what's shown that they don't have.
    struct Entry {
        std::string subject, visualizer;
        QString label;
    };
    std::vector<Entry> entries;
    std::set<std::pair<std::string, std::string>> listed;
    const auto subjectLabel = [](const std::string& subject) {
        return subject == kFaceNormalsSubject ? tr("face normals") : QString::fromStdString(subject);
    };
    if (const StageRefPtr& stage = currentStage()) {
        const std::vector<PXR_NS::UsdPrim> prims =
            ViewportVisualizers::primsFor(stage->usdStage(), stageManager()->selectedPaths(stage), false);
        for (std::size_t i = 0; i < prims.size() && i < 200; ++i) {
            for (const VisualizerSubject& subject : visualizerSubjects(prims[i])) {
                for (const PrimvarVisualizer* visualizer : PrimvarVisualizers::instance().matching(prims[i], subject)) {
                    if (!listed.insert({subject.name, visualizer->id}).second) continue;
                    entries.push_back({subject.name, visualizer->id, QString::fromStdString(visualizer->label)});
                }
            }
        }
    }
    for (const PrimvarVisualization& shown : current.shown) {
        if (!listed.insert({shown.subject, shown.visualizer}).second) continue;
        const PrimvarVisualizer* visualizer = PrimvarVisualizers::instance().find(shown.visualizer);
        entries.push_back({shown.subject, shown.visualizer, QString::fromStdString(visualizer ? visualizer->label : shown.visualizer)});
    }
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.subject < b.subject; });
    for (const Entry& entry : entries) {
        QAction* action = menu->addAction(QStringLiteral("%1: %2").arg(subjectLabel(entry.subject), entry.label));
        action->setObjectName(QString::fromStdString("visualize:" + entry.subject + ":" + entry.visualizer));
        action->setCheckable(true);
        action->setChecked(std::any_of(current.shown.begin(), current.shown.end(), [&entry](const PrimvarVisualization& v) {
            return v.subject == entry.subject && v.visualizer == entry.visualizer;
        }));
        connect(action, &QAction::toggled, this, [this, subject = entry.subject, visualizer = entry.visualizer](bool on) {
            toggleVisualization(subject, visualizer, on);
        });
    }
    if (entries.empty()) {
        QAction* hint = menu->addAction(tr("Select a mesh to list what it can draw"));
        hint->setEnabled(false);
    }

    // The options, for every visualization at once.
    menu->addSeparator();
    const PrimvarVisualizerOptions options = current.active() ? current.shown.front().options : PrimvarVisualizerOptions();
    const auto setOptions = [this](const std::function<void(PrimvarVisualizerOptions&)>& change) {
        PrimvarVisualizations changed = primvarVisualizations();
        for (PrimvarVisualization& visualization : changed.shown) change(visualization.options);
        setPrimvarVisualizations(changed);
    };
    QAction* length = menu->addAction(current.active() ? tr("Length: %1...").arg(QLocale().toString(options.length, 'g', 4)) : tr("Length..."));
    length->setObjectName(QStringLiteral("visualizeLengthAction"));
    length->setToolTip(tr("How long each line is, in scene units; with Scale by Value, what the value is multiplied by"));
    length->setEnabled(current.active());
    connect(length, &QAction::triggered, this, [this, options, setOptions]() {
        bool ok = false;
        const double value = QInputDialog::getDouble(this, tr("Visualization Length"), tr("Length, in scene units:"), options.length, 1e-9,
                                                     1e12, 6, &ok);
        if (ok) setOptions([value](PrimvarVisualizerOptions& o) { o.length = value; });
    });
    const auto addSwitch = [&](const QString& label, const char* name, const QString& tip, bool on,
                               std::function<void(PrimvarVisualizerOptions&, bool)> apply) {
        QAction* action = menu->addAction(label);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        action->setCheckable(true);
        action->setChecked(on);
        action->setEnabled(current.active());
        connect(action, &QAction::triggered, this, [setOptions, apply](bool checked) {
            setOptions([&apply, checked](PrimvarVisualizerOptions& o) { apply(o, checked); });
        });
    };
    addSwitch(tr("Scale by Value"), "visualizeScaleAction", tr("Each line as long as its vector times the length"), options.scaleByValue,
              [](PrimvarVisualizerOptions& o, bool on) { o.scaleByValue = on; });
    addSwitch(tr("X-ray"), "visualizeXrayAction", tr("Draw the lines over everything, not only where nothing is in front"),
              options.xray, [](PrimvarVisualizerOptions& o, bool on) { o.xray = on; });
    addSwitch(tr("Mark Flipped Normals"), "visualizeFlippedAction", tr("Normals that point away from their face in red"),
              options.markFlipped, [](PrimvarVisualizerOptions& o, bool on) { o.markFlipped = on; });
    QAction* all = menu->addAction(tr("Every Prim, Not Only the Selected"));
    all->setObjectName(QStringLiteral("visualizeAllPrimsAction"));
    all->setCheckable(true);
    all->setChecked(current.allPrims);
    connect(all, &QAction::triggered, this, [this](bool on) {
        PrimvarVisualizations changed = primvarVisualizations();
        changed.allPrims = on;
        setPrimvarVisualizations(changed);
    });
    QAction* clear = menu->addAction(tr("Clear"));
    clear->setObjectName(QStringLiteral("visualizeClearAction"));
    clear->setEnabled(current.active());
    connect(clear, &QAction::triggered, this, [this]() {
        PrimvarVisualizations changed = primvarVisualizations();
        changed.shown.clear();
        setPrimvarVisualizations(changed);
    });
}

void ViewportViewPanel::populateColorByMenu(QMenu* menu) {
    menu->setObjectName(QStringLiteral("colorByMenu"));
    menu->setToolTipsVisible(true);
    const PrimvarColoring current = primvarColoring();
    // The primvars the selected prims have, the one in focus, and the one shown.
    std::set<std::string> names;
    if (const StageRefPtr& stage = currentStage()) {
        PrimvarInfoOptions quick;
        quick.readers = false;
        quick.scan = false;
        for (const PXR_NS::SdfPath& path : stageManager()->selectedPaths(stage)) {
            if (names.size() > 200) break;
            const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
            for (const PrimvarInfo& info : primvarInfo(prim, stage->timeCode(), quick).primvars) {
                if (info.hasValue) names.insert(info.name);
            }
        }
        if (!stage->primvarFocus().empty()) names.insert(stage->primvarFocus());
    }
    if (current.active()) names.insert(current.primvar);
    auto* primvars = new QActionGroup(menu);
    const auto choice = [&](const QString& label, const std::string& name) {
        QAction* action = menu->addAction(label);
        action->setObjectName(QString::fromStdString("colorBy:" + name));
        action->setCheckable(true);
        action->setChecked(current.primvar == name);
        primvars->addAction(action);
        connect(action, &QAction::triggered, this, [this, name]() {
            PrimvarColoring coloring = primvarColoring();
            if (coloring.primvar != name) {
                coloring = PrimvarColoring{};  // another primvar starts from the defaults, but lit
                coloring.lit = primvarColoring().lit;
            }
            coloring.primvar = name;
            setPrimvarColoring(coloring);
        });
    };
    choice(tr("None"), {});
    for (const std::string& name : names) choice(QString::fromStdString(name), name);
    if (names.empty()) {
        QAction* hint = menu->addAction(tr("Select a prim to list its primvars"));
        hint->setEnabled(false);
    }
    menu->addAction(tr("Other Primvar..."), this, [this]() {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Color By"), tr("Primvar (without \"primvars:\"):"), QLineEdit::Normal,
                                                   QString::fromStdString(primvarColoring().primvar), &ok)
                                 .trimmed()
                                 .remove(QRegularExpression(QStringLiteral("^primvars:")));
        if (!ok) return;
        PrimvarColoring coloring = primvarColoring();
        coloring.primvar = name.toStdString();
        setPrimvarColoring(coloring);
    });
    if (!current.active()) return;

    menu->addSeparator();
    const PrimvarColorStats& stats = m_viewport->primvarColorStats();
    QMenu* colors = menu->addMenu(tr("Colors"));
    colors->setObjectName(QStringLiteral("colorizerMenu"));
    auto* colorizers = new QActionGroup(colors);
    const auto colorizerChoice = [&](const QString& label, const std::string& id) {
        QAction* action = colors->addAction(label);
        action->setObjectName(QString::fromStdString("colorizer:" + id));
        action->setCheckable(true);
        action->setChecked(current.colorizer == id);
        colorizers->addAction(action);
        connect(action, &QAction::triggered, this, [this, id]() {
            PrimvarColoring coloring = primvarColoring();
            coloring.colorizer = id;
            setPrimvarColoring(coloring);
        });
    };
    const PrimvarColorizer* chosen = stats.type ? PrimvarColorizers::instance().choose({}, stats.type) : nullptr;
    colorizerChoice(chosen ? tr("Automatic (%1)").arg(QString::fromStdString(chosen->label)) : tr("Automatic"), {});
    for (const PrimvarColorizer& colorizer : PrimvarColorizers::instance().colorizers()) {
        if (stats.type && colorizer.applies && !colorizer.applies(stats.type)) continue;
        colorizerChoice(QString::fromStdString(colorizer.label), colorizer.id);
    }
    const PrimvarColorizer* used = stats.type ? PrimvarColorizers::instance().choose(current.colorizer, stats.type) : nullptr;
    const PXR_NS::SdfTupleDimensions dimensions = stats.type ? stats.type.GetDimensions() : PXR_NS::SdfTupleDimensions();
    if (used && used->legend == PrimvarColorizer::Legend::Ramp) {
        if (dimensions.size == 1 && dimensions.d[0] > 1) {
            QMenu* component = menu->addMenu(tr("Component"));
            component->setObjectName(QStringLiteral("componentMenu"));
            auto* components = new QActionGroup(component);
            for (int i = -1; i < int(std::min<std::size_t>(dimensions.d[0], 4)); ++i) {
                QAction* action = component->addAction(i < 0 ? tr("Length") : QString(QChar("xyzw"[i])));
                action->setCheckable(true);
                action->setChecked(current.component == i);
                components->addAction(action);
                connect(action, &QAction::triggered, this, [this, i]() {
                    PrimvarColoring coloring = primvarColoring();
                    coloring.component = i;
                    setPrimvarColoring(coloring);
                });
            }
        }
        QAction* range = menu->addAction(current.range ? tr("Range: %1 to %2...").arg(current.range->low).arg(current.range->high)
                                                       : tr("Range..."));
        range->setObjectName(QStringLiteral("colorRangeAction"));
        range->setToolTip(tr("The values at the ramp's ends; the stage's lowest and highest unless set"));
        connect(range, &QAction::triggered, this, [this]() {
            const PrimvarColoring coloring = primvarColoring();
            const PrimvarColorRange shown = coloring.range ? *coloring.range
                                                           : m_viewport->primvarColorStats().range.value_or(PrimvarColorRange());
            bool ok = false;
            const QString text = QInputDialog::getText(this, tr("Color By Range"), tr("Lowest and highest, like \"0 1\":"),
                                                       QLineEdit::Normal, QStringLiteral("%1 %2").arg(shown.low).arg(shown.high), &ok);
            if (!ok) return;
            const QStringList parts = text.split(QRegularExpression(QStringLiteral("[\\s,;]+")), Qt::SkipEmptyParts);
            bool lowOk = false, highOk = false;
            const double low = parts.value(0).toDouble(&lowOk), high = parts.value(1).toDouble(&highOk);
            if (parts.size() != 2 || !lowOk || !highOk) return;
            PrimvarColoring changed = coloring;
            changed.range = PrimvarColorRange{low, high};
            setPrimvarColoring(changed);
        });
        if (current.range) {
            menu->addAction(tr("Use the Stage's Range"), this, [this]() {
                PrimvarColoring coloring = primvarColoring();
                coloring.range.reset();
                setPrimvarColoring(coloring);
            });
        }
    }
    QAction* lit = menu->addAction(tr("Lit"));
    lit->setObjectName(QStringLiteral("colorByLitAction"));
    lit->setToolTip(tr("Shade the colours with the lights; off, they're as they are"));
    lit->setCheckable(true);
    lit->setChecked(current.lit);
    connect(lit, &QAction::triggered, this, [this](bool on) {
        PrimvarColoring coloring = primvarColoring();
        coloring.lit = on;
        setPrimvarColoring(coloring);
    });
}

static QJsonObject primvarColoringToJson(const PrimvarColoring& coloring) {
    QJsonObject json;
    json.insert(QStringLiteral("primvar"), QString::fromStdString(coloring.primvar));
    if (!coloring.colorizer.empty()) json.insert(QStringLiteral("colorizer"), QString::fromStdString(coloring.colorizer));
    if (coloring.range) json.insert(QStringLiteral("range"), QJsonArray{coloring.range->low, coloring.range->high});
    if (coloring.component >= 0) json.insert(QStringLiteral("component"), coloring.component);
    if (coloring.lit) json.insert(QStringLiteral("lit"), true);
    return json;
}

static PrimvarColoring primvarColoringFromJson(const QJsonObject& json) {
    PrimvarColoring coloring;
    coloring.primvar = json.value(QStringLiteral("primvar")).toString().toStdString();
    coloring.colorizer = json.value(QStringLiteral("colorizer")).toString().toStdString();
    const QJsonArray range = json.value(QStringLiteral("range")).toArray();
    if (range.size() == 2) coloring.range = PrimvarColorRange{range[0].toDouble(), range[1].toDouble()};
    coloring.component = std::clamp(json.value(QStringLiteral("component")).toInt(-1), -1, 3);
    coloring.lit = json.value(QStringLiteral("lit")).toBool(false);
    return coloring;
}

static QJsonObject primvarVisualizationsToJson(const PrimvarVisualizations& visualizations) {
    QJsonArray shown;
    for (const PrimvarVisualization& visualization : visualizations.shown) {
        QJsonObject json;
        json.insert(QStringLiteral("subject"), QString::fromStdString(visualization.subject));
        json.insert(QStringLiteral("visualizer"), QString::fromStdString(visualization.visualizer));
        json.insert(QStringLiteral("length"), visualization.options.length);
        if (visualization.options.scaleByValue) json.insert(QStringLiteral("scaleByValue"), true);
        if (visualization.options.xray) json.insert(QStringLiteral("xray"), true);
        if (!visualization.options.markFlipped) json.insert(QStringLiteral("markFlipped"), false);
        shown.append(json);
    }
    QJsonObject json;
    json.insert(QStringLiteral("shown"), shown);
    if (visualizations.allPrims) json.insert(QStringLiteral("allPrims"), true);
    return json;
}

static PrimvarVisualizations primvarVisualizationsFromJson(const QJsonObject& json) {
    PrimvarVisualizations visualizations;
    visualizations.allPrims = json.value(QStringLiteral("allPrims")).toBool(false);
    for (const QJsonValue& value : json.value(QStringLiteral("shown")).toArray()) {
        const QJsonObject entry = value.toObject();
        PrimvarVisualization visualization;
        visualization.subject = entry.value(QStringLiteral("subject")).toString().toStdString();
        visualization.visualizer = entry.value(QStringLiteral("visualizer")).toString().toStdString();
        visualization.options.length = std::max(0.0, entry.value(QStringLiteral("length")).toDouble(0.0));
        visualization.options.scaleByValue = entry.value(QStringLiteral("scaleByValue")).toBool(false);
        visualization.options.xray = entry.value(QStringLiteral("xray")).toBool(false);
        visualization.options.markFlipped = entry.value(QStringLiteral("markFlipped")).toBool(true);
        if (!visualization.subject.empty() && !visualization.visualizer.empty()) visualizations.shown.push_back(std::move(visualization));
    }
    return visualizations;
}

// {"ambientOcclusionSamples": 8}: a renderer's settings by key.
static QJsonObject rendererValuesToJson(const RendererSettingValues& values) {
    QJsonObject json;
    for (const auto& [key, value] : values) {
        if (const std::optional<usdcc::core::SettingValue> setting = toSettingValue(value)) {
            json.insert(QString::fromStdString(key.GetString()), jsonOf(*setting));
        }
    }
    return json;
}

static RendererSettingValues rendererValuesFromJson(const PXR_NS::TfToken& pluginId, const QJsonObject& json) {
    RendererSettingValues values;
    for (auto setting = json.begin(); setting != json.end(); ++setting) {
        const PXR_NS::TfToken key(setting.key().toStdString());
        if (const std::optional<PXR_NS::VtValue> value = rendererValueFromJson(pluginId, key, setting.value())) values[key] = *value;
    }
    return values;
}

// [{"id": "1", "renderer": "HdStormRendererPlugin", "shading": "hiddenLine", "opacity": 0.5}],
// the first at the bottom; "enabled" only when it's off, the rest only when it isn't the
// default.
static QJsonArray viewportLayersToJson(const std::vector<ViewportLayer>& layers) {
    QJsonArray array;
    for (const ViewportLayer& layer : layers) {
        QJsonObject json;
        json.insert(QStringLiteral("id"), QString::fromStdString(layer.id));
        json.insert(QStringLiteral("renderer"), QString::fromStdString(layer.renderer.GetString()));
        if (!layer.enabled) json.insert(QStringLiteral("enabled"), false);
        if (layer.shading != ShadingMode::SmoothShaded) {
            json.insert(QStringLiteral("shading"), QString::fromLatin1(shadingModeName(layer.shading)));
        }
        if (layer.opacity != 1.0) json.insert(QStringLiteral("opacity"), layer.opacity);
        if (!layer.name.empty()) json.insert(QStringLiteral("name"), QString::fromStdString(layer.name));
        if (layer.renderScale) json.insert(QStringLiteral("renderScale"), *layer.renderScale);
        if (layer.waitForPicture) json.insert(QStringLiteral("waitForPicture"), true);
        if (layer.blend != LayerBlend::Over) json.insert(QStringLiteral("blend"), QString::fromLatin1(layerBlendName(layer.blend)));
        if (!layer.renderPass.IsEmpty()) json.insert(QStringLiteral("renderPass"), QString::fromStdString(layer.renderPass.GetString()));
        if (const QJsonObject settings = rendererValuesToJson(layer.settings); !settings.isEmpty()) {
            json.insert(QStringLiteral("settings"), settings);
        }
        array.append(json);
    }
    return array;
}

// One without a renderer, or with another's id, is left out.
static std::vector<ViewportLayer> viewportLayersFromJson(const QJsonArray& array) {
    std::vector<ViewportLayer> layers;
    for (const QJsonValue& value : array) {
        const QJsonObject json = value.toObject();
        ViewportLayer layer;
        layer.id = json.value(QStringLiteral("id")).toString().toStdString();
        layer.renderer = PXR_NS::TfToken(json.value(QStringLiteral("renderer")).toString().toStdString());
        layer.enabled = json.value(QStringLiteral("enabled")).toBool(true);
        layer.shading = shadingModeFromName(json.value(QStringLiteral("shading")).toString()).value_or(ShadingMode::SmoothShaded);
        layer.opacity = std::clamp(json.value(QStringLiteral("opacity")).toDouble(1.0), 0.0, 1.0);
        layer.name = json.value(QStringLiteral("name")).toString().toStdString();
        if (const int scale = json.value(QStringLiteral("renderScale")).toInt(); isRenderScale(scale)) layer.renderScale = scale;
        layer.waitForPicture = json.value(QStringLiteral("waitForPicture")).toBool();
        layer.blend = layerBlendFromName(json.value(QStringLiteral("blend")).toString()).value_or(LayerBlend::Over);
        const std::string pass = json.value(QStringLiteral("renderPass")).toString().toStdString();
        if (PXR_NS::SdfPath::IsValidPathString(pass)) layer.renderPass = PXR_NS::SdfPath(pass);
        layer.settings = rendererValuesFromJson(layer.renderer, json.value(QStringLiteral("settings")).toObject());
        const bool taken = std::any_of(layers.begin(), layers.end(), [&](const ViewportLayer& other) { return other.id == layer.id; });
        if (!layer.id.empty() && !layer.renderer.IsEmpty() && !taken) layers.push_back(std::move(layer));
    }
    return layers;
}

QJsonObject ViewportViewPanel::saveSessionState() const {
    const HydraViewportWindow::CameraState camera = m_viewport->cameraState();
    QJsonObject orbit;
    orbit.insert(QStringLiteral("target"), QJsonArray{camera.target[0], camera.target[1], camera.target[2]});
    orbit.insert(QStringLiteral("distance"), camera.distance);
    orbit.insert(QStringLiteral("yaw"), camera.yaw);
    orbit.insert(QStringLiteral("pitch"), camera.pitch);
    // Its view and projection (docs/done/WORKSPACES.md §3.5), when they aren't the defaults.
    if (camera.view != CameraView::Persp) orbit.insert(QStringLiteral("view"), QString::fromLatin1(cameraViewName(camera.view)));
    if (camera.orthographic) {
        orbit.insert(QStringLiteral("orthographic"), true);
        orbit.insert(QStringLiteral("size"), camera.orthoSize);
    }
    // What a stage camera left it with, and the camera it looks through
    // (docs/done/VIEWPORT_CAMERA.md §3).
    if (camera.roll != 0.0) orbit.insert(QStringLiteral("roll"), camera.roll);
    if (m_viewport->fieldOfView() != HydraViewportWindow::verticalFieldOfView()) {
        orbit.insert(QStringLiteral("fov"), m_viewport->fieldOfView());
    }
    if (m_viewport->isLookingThroughStageCamera()) {
        orbit.insert(QStringLiteral("path"), QString::fromStdString(m_viewport->stageCamera().GetString()));
    }
    QJsonObject state;
    state.insert(QStringLiteral("camera"), orbit);
    const PXR_NS::TfToken renderer = m_viewport->currentRendererPlugin();
    if (!renderer.IsEmpty()) state.insert(QStringLiteral("renderer"), QString::fromStdString(renderer.GetString()));
    if (!m_viewport->layers().empty()) state.insert(QStringLiteral("layers"), viewportLayersToJson(m_viewport->layers()));
    if (!m_viewport->isBaseShown()) state.insert(QStringLiteral("baseShown"), false);
    if (!m_displayOverrides.isEmpty()) state.insert(QStringLiteral("display"), m_displayOverrides.toJson());
    // {"HdEmbreeRendererPlugin": {"ambientOcclusionSamples": 8}}: only what's overridden.
    QJsonObject renderers;
    for (const auto& [pluginId, values] : m_rendererOverrides) {
        const QJsonObject settings = rendererValuesToJson(values);
        if (!settings.isEmpty()) renderers.insert(QString::fromStdString(pluginId.GetString()), settings);
    }
    if (!renderers.isEmpty()) state.insert(QStringLiteral("rendererSettings"), renderers);
    // The overlays switched off, by id.
    QJsonArray hidden;
    for (const std::string& id : m_viewport->hiddenOverlays()) hidden.append(QString::fromStdString(id));
    if (!hidden.isEmpty()) state.insert(QStringLiteral("hiddenOverlays"), hidden);
    if (!renderPass().IsEmpty()) state.insert(QStringLiteral("renderPass"), QString::fromStdString(renderPass().GetString()));
    if (primvarColoring().active()) state.insert(QStringLiteral("colorBy"), primvarColoringToJson(primvarColoring()));
    if (primvarVisualizations().active() || primvarVisualizations().allPrims) {
        state.insert(QStringLiteral("visualize"), primvarVisualizationsToJson(primvarVisualizations()));
    }
    return state;
}

QImage ViewportViewPanel::busySnapshot(QWidget* container) {
    // The framebuffer is at device pixels; the overlay scales it into the container.
    const QImage frame = m_viewport->grabFrame();
    return frame.isNull() ? ViewPanel::busySnapshot(container) : frame;
}

void ViewportViewPanel::restoreSessionState(const QJsonObject& state) {
    // Needs no renderer, so applies at once. None saved (an older session): no overrides.
    setDisplayOverrides(ViewportDisplayOverrides::fromJson(state.value(QStringLiteral("display")).toObject()));
    // Before the renderer below: it gets them as it's switched to.
    RendererOverrides renderers;
    const QJsonObject savedRenderers = state.value(QStringLiteral("rendererSettings")).toObject();
    for (auto plugin = savedRenderers.begin(); plugin != savedRenderers.end(); ++plugin) {
        const PXR_NS::TfToken pluginId(plugin.key().toStdString());
        renderers[pluginId] = rendererValuesFromJson(pluginId, plugin.value().toObject());
    }
    setRendererOverrides(renderers);
    m_viewport->setLayers(viewportLayersFromJson(state.value(QStringLiteral("layers")).toArray()));
    m_viewport->setBaseShown(state.value(QStringLiteral("baseShown")).toBool(true));
    std::set<std::string> hiddenOverlays;
    for (const QJsonValue& id : state.value(QStringLiteral("hiddenOverlays")).toArray()) hiddenOverlays.insert(id.toString().toStdString());
    m_viewport->setHiddenOverlays(std::move(hiddenOverlays));
    const std::string pass = state.value(QStringLiteral("renderPass")).toString().toStdString();
    setRenderPass(PXR_NS::SdfPath::IsValidPathString(pass) ? PXR_NS::SdfPath(pass) : PXR_NS::SdfPath());
    setPrimvarColoring(primvarColoringFromJson(state.value(QStringLiteral("colorBy")).toObject()));
    setPrimvarVisualizations(primvarVisualizationsFromJson(state.value(QStringLiteral("visualize")).toObject()));
    HydraViewportWindow::CameraState camera = m_viewport->cameraState();
    const QJsonObject orbit = state.value(QStringLiteral("camera")).toObject();
    const QJsonArray target = orbit.value(QStringLiteral("target")).toArray();
    if (target.size() == 3) camera.target = PXR_NS::GfVec3d(target[0].toDouble(), target[1].toDouble(), target[2].toDouble());
    camera.distance = orbit.value(QStringLiteral("distance")).toDouble(camera.distance);
    camera.yaw = orbit.value(QStringLiteral("yaw")).toDouble(camera.yaw);
    camera.pitch = orbit.value(QStringLiteral("pitch")).toDouble(camera.pitch);
    camera.view = cameraViewFromName(orbit.value(QStringLiteral("view")).toString().toStdString()).value_or(CameraView::Persp);
    camera.orthographic = orbit.value(QStringLiteral("orthographic")).toBool(false);
    camera.orthoSize = orbit.value(QStringLiteral("size")).toDouble(camera.orthoSize);
    camera.roll = orbit.value(QStringLiteral("roll")).toDouble(0.0);
    const std::optional<double> fov =
        orbit.value(QStringLiteral("fov")).isDouble() ? std::optional<double>(orbit.value(QStringLiteral("fov")).toDouble()) : std::nullopt;
    const std::string stageCamera = orbit.value(QStringLiteral("path")).toString().toStdString();
    const PXR_NS::TfToken renderer(state.value(QStringLiteral("renderer")).toString().toStdString());
    auto apply = [this, camera, renderer, fov, stageCamera]() {
        const std::vector<PXR_NS::TfToken> plugins = m_viewport->rendererPlugins();
        if (!renderer.IsEmpty() && std::find(plugins.begin(), plugins.end(), renderer) != plugins.end()) {
            m_viewport->setRendererPlugin(renderer);
        }
        m_viewport->setCameraState(camera);
        if (fov) m_viewport->setFieldOfView(*fov);
        // The camera it looked through, if the stage still has it.
        if (!stageCamera.empty()) {
            const bool found = PXR_NS::SdfPath::IsValidPathString(stageCamera) &&
                               m_viewport->setStageCamera(PXR_NS::SdfPath(stageCamera));
            if (!found) {
                const usdcc::core::ToastRequest toast{.kind = usdcc::core::ToastKind::Warning, .title = "Camera not found"};
                USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Warning, "usdcc.viewport", toast,
                                   "The session's viewport looked through {}, which the stage no longer has: it shows Persp.",
                                   stageCamera);
            }
        }
    };
    // As for duplicate(): a viewport that hasn't drawn yet has no renderers to pick from.
    if (!m_viewport->rendererPlugins().empty()) {
        apply();
    } else {
        connect(m_viewport, &HydraViewportWindow::rendererPluginsChanged, this, apply, Qt::SingleShotConnection);
    }
}

bool ViewportViewPanel::fitToView() {
    m_pendingFit.clear();
    return fitNow(QStringLiteral("selection"), false);
}

QAction* ViewportViewPanel::addFitToViewAction(QWidget* window) {
    usdcc::core::Settings::instance().define({
        .key = kFitToViewShortcutKey,
        .category = "Shortcuts",
        .group = "Viewport",
        .label = "Fit to view",
        .description = "Frame the selected prims in the viewport, or the whole stage when nothing is selected.",
        .type = usdcc::core::SettingType::Shortcut,
        .defaultValue = std::string("F"),
    });
    auto* action = new QAction(tr("Fit to View"), window);
    action->setObjectName(QStringLiteral("fitToViewAction"));
    // Application-wide like the tool keys (see ToolRail::addTool()): it also works in a
    // floating viewport, and text fields still get the letter typed into them.
    action->setShortcutContext(Qt::ApplicationShortcut);
    usdcc::ui::bindShortcut(action, kFitToViewShortcutKey);
    window->addAction(action);
    connect(action, &QAction::triggered, window, []() {
        if (ViewportViewPanel* viewport = activeViewport()) viewport->fitToView();
    });
    return action;
}

QAction* ViewportViewPanel::addToggleHudAction(QWidget* window) {
    usdcc::core::Settings::instance().define({
        .key = kToggleHudShortcutKey,
        .category = "Shortcuts",
        .group = "Viewport",
        .label = "Toggle HUD",
        .description = "Show or hide the heads-up display in the viewport you worked in last.",
        .type = usdcc::core::SettingType::Shortcut,
        .defaultValue = std::string(),
    });
    auto* action = new QAction(tr("Toggle HUD"), window);
    action->setObjectName(QStringLiteral("toggleHudAction"));
    action->setShortcutContext(Qt::ApplicationShortcut);  // as Fit to View
    usdcc::ui::bindShortcut(action, kToggleHudShortcutKey);
    window->addAction(action);
    connect(action, &QAction::triggered, window, []() {
        if (ViewportViewPanel* viewport = activeViewport()) {
            const bool on = viewport->displayOptions().hud;
            viewport->editOverrides([on](ViewportDisplayOverrides& o) { o.hud = !on; });
        }
    });
    return action;
}

void ViewportViewPanel::populateContextMenu(QMenu* menu) {
    usdcc::ui::ViewPanel::populateContextMenu(menu);
    // The key is shown, not set: the main window's action has it (addFitToViewAction()).
    const QKeySequence key = usdcc::ui::settingShortcut(kFitToViewShortcutKey);
    const QString fitText = key.isEmpty() ? tr("Fit to View")
                                          : tr("Fit to View") + QStringLiteral("\t") + key.toString(QKeySequence::NativeText);
    menu->addAction(fitText, this, [this]() { fitToView(); });
    menu->addAction(tr("Reset Camera"), this, [this]() { resetCamera(); });
    ViewportMenuEntries::instance().populate(menu, this);
}

void ViewportViewPanel::addRendererEntries(QMenu* menu) {
    // Empty until the viewport has been shown once: its GL context, and with
    // it the Hydra engine that lists the plugins, is created on first expose.
    const std::vector<PXR_NS::TfToken> plugins = m_viewport->rendererPlugins();
    menu->setEnabled(!plugins.empty());
    auto* group = new QActionGroup(menu);  // exclusive: one renderer checked
    const PXR_NS::TfToken current = m_viewport->currentRendererPlugin();
    for (const PXR_NS::TfToken& pluginId : plugins) {
        QAction* action = menu->addAction(m_viewport->rendererDisplayName(pluginId));
        action->setCheckable(true);
        action->setChecked(pluginId == current);
        group->addAction(action);
        connect(action, &QAction::triggered, this, [this, pluginId]() { m_viewport->setRendererPlugin(pluginId); });
    }

    // The renderers drawn over it.
    menu->addSeparator();
    QMenu* layers = menu->addMenu(tr("Layers"));
    layers->setObjectName(QStringLiteral("viewportLayersMenu"));
    addLayerEntries(layers);
    if (plugins.empty()) return;

    // The current renderer's own settings, and its commands.
    menu->addSeparator();
    QAction* settings = menu->addAction(tr("Renderer Settings..."), this, [this]() { showRendererSettingsDialog(); });
    settings->setObjectName(QStringLiteral("rendererSettingsAction"));
    const PXR_NS::HdCommandDescriptors commands = m_viewport->rendererCommands();
    if (commands.empty()) return;
    menu->addSeparator();
    for (const PXR_NS::HdCommandDescriptor& command : commands) {
        QString text = QString::fromStdString(command.commandDescription.empty() ? command.commandName.GetString()
                                                                                 : command.commandDescription);
        QAction* action = menu->addAction(text.replace(QLatin1Char('&'), QStringLiteral("&&")));
        action->setObjectName(QStringLiteral("rendererCommand_%1").arg(QString::fromStdString(command.commandName.GetString())));
        const PXR_NS::TfToken name = command.commandName;
        connect(action, &QAction::triggered, this, [this, name]() { m_viewport->runRendererCommand(name); });
    }
}

void ViewportViewPanel::addLayerEntries(QMenu* menu) {
    const auto rendererName = [this](const PXR_NS::TfToken& renderer) {
        QString name = m_viewport->rendererDisplayName(renderer);  // empty for one that isn't installed
        if (name.isEmpty()) name = QString::fromStdString(renderer.GetString());
        return name.replace(QLatin1Char('&'), QStringLiteral("&&"));
    };
    // Top to bottom, as they lie over each other.
    const std::vector<ViewportLayer>& layers = m_viewport->layers();
    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
        const std::string id = layer->id;
        const bool drawsShading = HydraViewportWindow::rendererDrawsShadingModes(layer->renderer);
        QString title = m_viewport->layerTitle(*layer).replace(QLatin1Char('&'), QStringLiteral("&&"));
        if (drawsShading) title += QStringLiteral(" - ") + tr(qPrintable(shadingModeLabel(layer->shading)));
        if (!layer->enabled) title += tr(" (off)");
        QMenu* entry = menu->addMenu(title);
        entry->setObjectName(QStringLiteral("viewportLayer_%1").arg(QString::fromStdString(id)));
        QAction* show = entry->addAction(tr("Show"));
        show->setObjectName(QStringLiteral("layerShow"));
        show->setCheckable(true);
        show->setChecked(layer->enabled);
        connect(show, &QAction::triggered, this,
                [this, id](bool on) { m_viewport->editLayer(id, [on](ViewportLayer& l) { l.enabled = on; }); });
        if (drawsShading) {
            QMenu* shadingMenu = entry->addMenu(tr("Shading"));
            auto* shadings = new QActionGroup(shadingMenu);
            for (ShadingMode shading : kShadingModes) {
                QAction* action = shadingMenu->addAction(tr(qPrintable(shadingModeLabel(shading))));
                action->setObjectName(QStringLiteral("layerShading_%1").arg(QLatin1String(shadingModeName(shading))));
                action->setCheckable(true);
                action->setChecked(shading == layer->shading);
                shadings->addAction(action);
                connect(action, &QAction::triggered, this,
                        [this, id, shading]() { m_viewport->editLayer(id, [shading](ViewportLayer& l) { l.shading = shading; }); });
            }
        }
        QMenu* opacityMenu = entry->addMenu(tr("Opacity"));
        auto* opacities = new QActionGroup(opacityMenu);
        for (const int percent : {100, 75, 50, 25}) {
            QAction* action = opacityMenu->addAction(tr("%1 %").arg(percent));
            action->setObjectName(QStringLiteral("layerOpacity_%1").arg(percent));
            action->setCheckable(true);
            action->setChecked(std::lround(layer->opacity * 100.0) == percent);
            opacities->addAction(action);
            connect(action, &QAction::triggered, this,
                    [this, id, percent]() { m_viewport->editLayer(id, [percent](ViewportLayer& l) { l.opacity = percent / 100.0; }); });
        }
        QAction* wait = entry->addAction(tr("Wait for Its Picture"));
        wait->setObjectName(QStringLiteral("layerWait"));
        wait->setCheckable(true);
        wait->setChecked(layer->waitForPicture);
        connect(wait, &QAction::triggered, this,
                [this, id](bool on) { m_viewport->editLayer(id, [on](ViewportLayer& l) { l.waitForPicture = on; }); });
        entry->addSeparator();
        QAction* settings = entry->addAction(tr("Renderer Settings..."), this, [this, id]() { showLayerSettingsDialog(id); });
        settings->setObjectName(QStringLiteral("layerRendererSettings"));
        entry->addSeparator();
        QAction* remove = entry->addAction(tr("Remove"), this, [this, id]() { m_viewport->removeLayer(id); });
        remove->setObjectName(QStringLiteral("layerRemove"));
    }
    // The viewport's own renderer, under them all.
    if (!layers.empty()) {
        QString title = tr("%1 (base)").arg(rendererName(m_viewport->currentRendererPlugin()));
        if (!m_viewport->isBaseShown()) title += tr(" (off)");
        QMenu* entry = menu->addMenu(title);
        entry->setObjectName(QStringLiteral("viewportBase"));
        QAction* show = entry->addAction(tr("Show"));
        show->setObjectName(QStringLiteral("baseShow"));
        show->setCheckable(true);
        show->setChecked(m_viewport->isBaseShown());
        connect(show, &QAction::triggered, this, [this](bool on) { m_viewport->setBaseShown(on); });
        entry->addSeparator();
        QAction* settings = entry->addAction(tr("Renderer Settings..."), this, [this]() { showRendererSettingsDialog(); });
        settings->setObjectName(QStringLiteral("baseRendererSettings"));
        menu->addSeparator();
    }
    QMenu* add = menu->addMenu(tr("Add Layer"));
    add->setObjectName(QStringLiteral("addLayerMenu"));
    for (const PXR_NS::TfToken& renderer : m_viewport->rendererPlugins()) {
        QAction* action = add->addAction(rendererName(renderer));
        action->setObjectName(QStringLiteral("addLayer_%1").arg(QString::fromStdString(renderer.GetString())));
        connect(action, &QAction::triggered, this, [this, renderer]() { m_viewport->addLayer(renderer); });
    }
    QAction* edit = menu->addAction(tr("Edit Layers..."), this, [this]() { showLayersDialog(); });
    edit->setObjectName(QStringLiteral("editLayers"));
}

void ViewportViewPanel::addAovEntries(QMenu* menu) {
    const std::vector<PXR_NS::TfToken> aovs = m_viewport->rendererAovs();
    menu->setEnabled(aovs.size() > 1);
    const PXR_NS::TfToken shown = m_viewport->shownAov();
    auto* group = new QActionGroup(menu);
    for (const PXR_NS::TfToken& aov : aovs) {
        const std::string name = aov.GetString();
        QAction* action = menu->addAction(aovLabel(name));
        action->setObjectName(QStringLiteral("aov_%1").arg(QString::fromStdString(name)));
        action->setCheckable(true);
        action->setChecked(aov == shown);
        group->addAction(action);
        connect(action, &QAction::triggered, this, [this, name]() {
            editOverrides([&name](ViewportDisplayOverrides& o) {
                if (name == PXR_NS::HdAovTokens->color)
                    o.aov.reset();
                else
                    o.aov = name;
            });
        });
    }
    // One picked with another renderer: it shows again when the viewport is back on that.
    const std::string wanted = displayOptions().aov;
    if (wanted != shown && !aovs.empty()) {
        menu->addSeparator();
        menu->addAction(tr("This renderer has no %1 AOV").arg(aovLabel(wanted)))->setEnabled(false);
    }
}

void ViewportViewPanel::addShadingEntries(QMenu* menu) {
    // Only Storm draws the modes; for any other renderer they are greyed.
    const bool drawsShading = HydraViewportWindow::rendererDrawsShadingModes(m_viewport->currentRendererPlugin());
    const ShadingMode current = displayOptions().shading;
    auto* shadings = new QActionGroup(menu);
    for (ShadingMode shading : kShadingModes) {
        QAction* action = menu->addAction(tr(qPrintable(shadingModeLabel(shading))));
        action->setObjectName(QStringLiteral("shading_%1").arg(QLatin1String(shadingModeName(shading))));
        action->setCheckable(true);
        action->setChecked(shading == current);
        action->setEnabled(drawsShading);
        shadings->addAction(action);
        connect(action, &QAction::triggered, this,
                [this, shading]() { editOverrides([shading](ViewportDisplayOverrides& o) { o.shading = shading; }); });
    }
}

void ViewportViewPanel::addCameraEntries(QMenu* menu) {
    const bool through = m_viewport->isLookingThroughStageCamera();
    // The orbit camera's views (docs/done/WORKSPACES.md §3.5.2), then the stage's cameras
    // (docs/done/VIEWPORT_CAMERA.md §3): one of them is checked.
    auto* views = new QActionGroup(menu);
    for (CameraView view : kCameraViews) {
        QAction* action = menu->addAction(tr(cameraViewLabel(view)));
        action->setObjectName(QStringLiteral("hudCamera%1").arg(QLatin1String(cameraViewLabel(view))));
        action->setCheckable(true);
        action->setChecked(!through && view == m_viewport->view());
        views->addAction(action);
        connect(action, &QAction::triggered, this, [this, view]() {
            // From a stage camera, Persp is the orbit camera where it was.
            if (view == CameraView::Persp && m_viewport->isLookingThroughStageCamera()) {
                lookThrough({});
                return;
            }
            m_viewport->setView(view);
            fitView(QStringLiteral("selection"));
        });
    }
    const StageRefPtr stage = currentStage();
    const std::vector<PXR_NS::SdfPath> cameras = stage ? stageCameraPaths(stage->usdStage()) : std::vector<PXR_NS::SdfPath>{};
    if (!cameras.empty()) {
        menu->addSeparator();
        for (const PXR_NS::SdfPath& path : cameras) {
            QAction* action = menu->addAction(QString::fromStdString(path.GetName()).replace(QLatin1Char('&'), QStringLiteral("&&")));
            action->setObjectName(QStringLiteral("hudStageCamera"));
            action->setData(QString::fromStdString(path.GetString()));
            action->setToolTip(QString::fromStdString(path.GetString()));
            action->setCheckable(true);
            action->setChecked(through && path == m_viewport->stageCamera());
            views->addAction(action);
            connect(action, &QAction::triggered, this, [this, path]() { lookThrough(path); });
        }
    }
    menu->setToolTipsVisible(true);

    // Leaving a stage camera and going back (§2.1).
    menu->addSeparator();
    const PXR_NS::SdfPath detached = m_viewport->detachedFrom();
    if (!detached.IsEmpty() && stage) {
        const QString name = QString::fromStdString(detached.GetName()).replace(QLatin1Char('&'), QStringLiteral("&&"));
        QAction* back = menu->addAction(tr("Back to %1").arg(name), this, [this]() { backToCamera(); });
        back->setObjectName(QStringLiteral("backToCameraAction"));
        QAction* copy = menu->addAction(tr("Copy View to %1").arg(name), this, [this]() { copyViewToCamera(); });
        copy->setObjectName(QStringLiteral("copyViewToCameraAction"));
        const std::string why = whyNotSetCamera(stage->usdStage()->GetPrimAtPath(detached));
        copy->setEnabled(why.empty());
        copy->setToolTip(QString::fromStdString(why));
    }
    // What a drag does through a stage camera (§2).
    QMenu* navigation = menu->addMenu(tr("Navigation"));
    navigation->setObjectName(QStringLiteral("cameraNavigationMenu"));
    navigation->setToolTipsVisible(true);
    auto* modes = new QActionGroup(navigation);
    const std::string mode = displayOptions().cameraNavigation;
    for (const char* name : kCameraNavigations) {
        QAction* action = navigation->addAction(cameraNavigationLabel(name));
        action->setObjectName(QStringLiteral("cameraNavigation_%1").arg(QLatin1String(name)));
        action->setCheckable(true);
        action->setChecked(mode == name);
        modes->addAction(action);
        const std::string wanted = name;
        action->setToolTip(wanted == "detach"  ? tr("A drag leaves the camera for the viewport's own, where it was")
                           : wanted == "drive" ? tr("A drag moves the camera: one undo step each")
                                               : tr("A drag does nothing"));
        connect(action, &QAction::triggered, this, [this, wanted]() { setCameraNavigation(wanted); });
    }
    QAction* newCamera = menu->addAction(tr("New Camera from View"), this, [this]() { newCameraFromView(); });
    newCamera->setObjectName(QStringLiteral("newCameraFromViewAction"));
    newCamera->setEnabled(stage && !through);

    menu->addSeparator();
    QAction* orthographic = menu->addAction(tr("Orthographic"));
    orthographic->setObjectName(QStringLiteral("hudCameraOrthographic"));
    orthographic->setCheckable(true);
    const std::optional<PXR_NS::GfCamera> camera = m_viewport->stageCameraNow();
    orthographic->setChecked(camera ? camera->GetProjection() == PXR_NS::GfCamera::Orthographic : m_viewport->isOrthographic());
    connect(orthographic, &QAction::toggled, this, [this](bool on) { m_viewport->setOrthographic(on); });
    menu->addSeparator();
    const QKeySequence key = usdcc::ui::settingShortcut(kFitToViewShortcutKey);
    const QString fitText = key.isEmpty() ? tr("Fit to View")
                                          : tr("Fit to View") + QStringLiteral("\t") + key.toString(QKeySequence::NativeText);
    menu->addAction(fitText, this, [this]() { fitToView(); });
    const QKeySequence allKey = usdcc::ui::settingShortcut(kFitAllViewsShortcutKey);
    const QString allText = allKey.isEmpty() ? tr("Fit All Views")
                                             : tr("Fit All Views") + QStringLiteral("\t") + allKey.toString(QKeySequence::NativeText);
    menu->addAction(allText, this, []() { fitAllViews(); });
    menu->addAction(tr("Reset Camera"), this, [this]() { resetCamera(); });
}

void ViewportViewPanel::populateHudMenu(QMenu* menu, HudItem item) {
    switch (item) {
        case HudItem::Camera:
            addCameraEntries(menu);
            break;
        case HudItem::Renderer:
            addRendererEntries(menu);
            break;
        case HudItem::Layers:
            addLayerEntries(menu);
            break;
        case HudItem::Aov:
            addAovEntries(menu);
            break;
        case HudItem::RenderPass:
            addRenderPassEntries(menu);
            break;
        case HudItem::Shading: {
            addShadingEntries(menu);
            if (!HydraViewportWindow::rendererDrawsShadingModes(m_viewport->currentRendererPlugin())) {
                menu->addSeparator();
                menu->addAction(tr("Only Storm draws the shading modes"))->setEnabled(false);
            }
            break;
        }
        case HudItem::EditTarget: {
            // The stage's layers, as the Layer Editor lists them: picking one makes it the
            // edit target.
            const StageRefPtr stage = currentStage();
            if (!stage) break;
            auto* group = new QActionGroup(menu);
            std::function<void(const std::vector<LayerEntry>&, int)> addLayers = [&](const std::vector<LayerEntry>& entries,
                                                                                     int depth) {
                for (const LayerEntry& entry : entries) {
                    QString text = QString(depth * 4, QLatin1Char(' ')) + QString::fromStdString(entry.displayName);
                    if (entry.session) text += tr(" (session)");
                    QAction* action = menu->addAction(text);
                    action->setCheckable(true);
                    action->setChecked(entry.editTarget);
                    action->setEnabled(entry.layer && !entry.muted && !entry.missing);
                    group->addAction(action);
                    const PXR_NS::SdfLayerHandle layer = entry.layer;
                    connect(action, &QAction::triggered, this, [stage, layer]() { stage->setEditTargetLayer(layer); });
                    addLayers(entry.children, depth + 1);
                }
            };
            addLayers(layerTree(stage->usdStage()), 0);
            break;
        }
        default:
            break;
    }
}

void ViewportViewPanel::populateOptionsMenu(QMenu* menu) {
    QMenu* renderers = menu->addMenu(tr("Renderer"));
    addRendererEntries(renderers);
    QMenu* aovMenu = menu->addMenu(tr("AOV"));
    aovMenu->setObjectName(QStringLiteral("aovMenu"));
    addAovEntries(aovMenu);
    QMenu* passMenu = menu->addMenu(tr("Render Pass"));
    passMenu->setObjectName(QStringLiteral("renderPassMenu"));
    addRenderPassEntries(passMenu);
    // What the HUD's camera label opens (docs/done/VIEWPORT_CAMERA.md §3).
    QMenu* cameraMenu = menu->addMenu(tr("Camera"));
    cameraMenu->setObjectName(QStringLiteral("cameraMenu"));
    addCameraEntries(cameraMenu);
    QAction* playblastAction = menu->addAction(tr("Playblast..."), this, &ViewportViewPanel::playblastInteractively);
    playblastAction->setEnabled(bool(currentStage()));
    playblastAction->setToolTip(tr("The viewport's picture at each frame of a range, as images or a video"));

    menu->addSeparator();
    const HydraViewportWindow::DisplayOptions shown = displayOptions();
    // Changes one override, leaving the others as they are.
    auto edit = [this](auto change) {
        ViewportDisplayOverrides overrides = m_displayOverrides;
        change(overrides);
        setDisplayOverrides(overrides);
    };

    // The resolution gate and safe frames (docs/done/VIEWPORT_CAMERA.md §4, §6).
    QMenu* resolutionMenu = menu->addMenu(tr("Resolution"));
    resolutionMenu->setObjectName(QStringLiteral("resolutionMenu"));
    resolutionMenu->setToolTipsVisible(true);
    auto* resolutions = new QActionGroup(resolutionMenu);
    const auto addResolution = [&](const QString& text, const std::string& value) {
        QAction* action = resolutionMenu->addAction(text);
        action->setCheckable(true);
        action->setChecked(shown.resolution == value);
        resolutions->addAction(action);
        connect(action, &QAction::triggered, this, [edit, value]() {
            edit([value](ViewportDisplayOverrides& o) { o.resolution = value; });
        });
        return action;
    };
    addResolution(tr("Fill Viewport"), kFillViewport)->setObjectName(QStringLiteral("resolution_fill"));
    for (const auto& [w, h] : {std::pair{1280, 720}, std::pair{1920, 1080}, std::pair{2048, 858}, std::pair{3840, 2160},
                               std::pair{1080, 1080}}) {
        addResolution(QStringLiteral("%1 %2 %3").arg(w).arg(QChar(0x00D7)).arg(h), resolutionName({w, h}));
    }
    if (const StageRefPtr stage = currentStage()) {
        if (const auto fromSettings = renderSettingsResolution(PXR_NS::UsdStagePtr(stage->usdStage()))) {
            addResolution(tr("Render Settings (%1 %2 %3)").arg(fromSettings->width).arg(QChar(0x00D7)).arg(fromSettings->height),
                          kRenderSettingsResolution);
        }
    }
    {
        const std::optional<Resolution> custom = parseResolution(shown.resolution);
        bool listed = shown.resolution == kFillViewport || shown.resolution == kRenderSettingsResolution;
        for (QAction* action : resolutions->actions()) listed = listed || action->isChecked();
        QAction* other = resolutionMenu->addAction(listed || !custom ? tr("Custom...")
                                                                     : tr("Custom (%1 %2 %3)...").arg(custom->width).arg(QChar(0x00D7)).arg(custom->height));
        other->setCheckable(true);
        other->setChecked(!listed && custom);
        resolutions->addAction(other);
        connect(other, &QAction::triggered, this, [this, edit, shown]() {
            const std::optional<Resolution> now = parseResolution(shown.resolution);
            bool ok = false;
            const QString text = QInputDialog::getText(this, tr("Resolution"), tr("Width x height (16 to 16384):"),
                                                       QLineEdit::Normal,
                                                       now ? QString::fromStdString(resolutionName(*now)) : QStringLiteral("1920x1080"),
                                                       &ok);
            const std::optional<Resolution> wanted = parseResolution(text.toStdString());
            if (ok && wanted) edit([wanted](ViewportDisplayOverrides& o) { o.resolution = resolutionName(*wanted); });
        });
    }
    // What is around the gate (§4): the scene too, or nothing. Without a gate there is no outside.
    resolutionMenu->addSeparator();
    QAction* outside = resolutionMenu->addAction(tr("Render Outside the Gate"));
    outside->setObjectName(QStringLiteral("renderOutsideGate"));
    outside->setCheckable(true);
    outside->setChecked(shown.renderOutsideGate);
    outside->setEnabled(m_viewport->gateResolution().has_value());
    outside->setToolTip(outside->isEnabled() ? tr("The scene around the gate too, darkened: slower than the gate alone")
                                             : tr("Pick a resolution first: the picture fills the viewport"));
    connect(outside, &QAction::toggled, this, [edit](bool checked) {
        edit([checked](ViewportDisplayOverrides& o) { o.renderOutsideGate = checked; });
    });
    // Render scale (§5).
    QMenu* scaleMenu = menu->addMenu(tr("Render Scale"));
    scaleMenu->setObjectName(QStringLiteral("renderScaleMenu"));
    auto* scales = new QActionGroup(scaleMenu);
    for (const int scale : kRenderScales) {
        QAction* action = scaleMenu->addAction(QStringLiteral("%1 %").arg(scale));
        action->setObjectName(QStringLiteral("renderScale_%1").arg(scale));
        action->setCheckable(true);
        action->setChecked(shown.renderScale == scale);
        scales->addAction(action);
        connect(action, &QAction::triggered, this, [edit, scale]() {
            edit([scale](ViewportDisplayOverrides& o) { o.renderScale = scale; });
        });
    }
    QMenu* safeMenu = menu->addMenu(tr("Safe Frames"));
    safeMenu->setObjectName(QStringLiteral("safeFramesMenu"));
    const auto addSafe = [&](const QString& text, bool on, std::optional<bool> ViewportDisplayOverrides::* field) {
        QAction* action = safeMenu->addAction(text);
        action->setCheckable(true);
        action->setChecked(on);
        connect(action, &QAction::toggled, this, [edit, field](bool checked) {
            edit([field, checked](ViewportDisplayOverrides& o) { o.*field = checked; });
        });
    };
    addSafe(tr("Action Safe (%1%)").arg(shown.safeActionPercent), shown.safeAction, &ViewportDisplayOverrides::safeAction);
    addSafe(tr("Title Safe (%1%)").arg(shown.safeTitlePercent), shown.safeTitle, &ViewportDisplayOverrides::safeTitle);
    addSafe(tr("Centre Cross"), shown.safeCenter, &ViewportDisplayOverrides::safeCenter);
    QMenu* aspectMenu = safeMenu->addMenu(tr("Aspect Guide"));
    auto* aspects = new QActionGroup(aspectMenu);
    for (const auto& [label, ratio] : {std::pair{"None", 0.0}, std::pair{"2.39", 2.39}, std::pair{"1.85", 1.85},
                                       std::pair{"1.78 (16:9)", 16.0 / 9.0}, std::pair{"1.33 (4:3)", 4.0 / 3.0},
                                       std::pair{"1 (square)", 1.0}}) {
        QAction* action = aspectMenu->addAction(tr(label));
        action->setCheckable(true);
        action->setChecked(std::abs(shown.safeAspect - ratio) < 1e-3);
        aspects->addAction(action);
        const double value = ratio;
        connect(action, &QAction::triggered, this, [edit, value]() {
            edit([value](ViewportDisplayOverrides& o) { o.safeAspect = value; });
        });
    }
    safeMenu->addSeparator();
    safeMenu->addAction(tr("SMPTE (93% / 90%)"), this, [edit]() {
        edit([](ViewportDisplayOverrides& o) {
            o.safeActionPercent = 93.0;
            o.safeTitlePercent = 90.0;
        });
    });
    safeMenu->addAction(tr("Legacy (90% / 80%)"), this, [edit]() {
        edit([](ViewportDisplayOverrides& o) {
            o.safeActionPercent = 90.0;
            o.safeTitlePercent = 80.0;
        });
    });

    // Shading: only Storm draws the modes; for any other renderer the submenu says so.
    QMenu* shadingMenu = menu->addMenu(tr("Shading"));
    shadingMenu->setObjectName(QStringLiteral("shadingMenu"));
    const bool drawsShading = HydraViewportWindow::rendererDrawsShadingModes(m_viewport->currentRendererPlugin());
    shadingMenu->setEnabled(drawsShading);
    shadingMenu->menuAction()->setToolTip(drawsShading ? QString() : tr("Only Storm draws the shading modes"));
    addShadingEntries(shadingMenu);

    QMenu* complexityMenu = menu->addMenu(tr("Complexity"));
    complexityMenu->setObjectName(QStringLiteral("complexityMenu"));
    auto* complexities = new QActionGroup(complexityMenu);
    for (Complexity complexity : kComplexities) {
        QAction* action = complexityMenu->addAction(tr(qPrintable(complexityLabel(complexity))));
        action->setObjectName(QStringLiteral("complexity_%1").arg(QLatin1String(complexityName(complexity))));
        action->setCheckable(true);
        action->setChecked(complexity == shown.complexity);
        complexities->addAction(action);
        connect(action, &QAction::triggered, this,
                [edit, complexity]() { edit([complexity](ViewportDisplayOverrides& o) { o.complexity = complexity; }); });
    }

    // The OCIO view the stage is shown with (docs/done/COLOR_MANAGEMENT.md §3.3): Settings' own,
    // or one of the display's views. Without a config, Hydra's sRGB encode or Raw.
    QMenu* viewMenu = menu->addMenu(tr("View Transform"));
    viewMenu->setObjectName(QStringLiteral("colorViewMenu"));
    auto* viewGroup = new QActionGroup(viewMenu);
    const ColorManagement& color = ColorManagement::instance();
    const DisplayView settingsTarget = color.displayView();
    auto addView = [this, edit, &shown, viewMenu, viewGroup](const QString& text, const std::string& view) {
        QAction* action = viewMenu->addAction(text);
        action->setObjectName(view.empty() ? QStringLiteral("colorView_default")
                                           : QStringLiteral("colorView_%1").arg(QString::fromStdString(view)));
        action->setCheckable(true);
        action->setChecked(shown.colorView == view);
        viewGroup->addAction(action);
        connect(action, &QAction::triggered, this, [edit, view]() {
            edit([view](ViewportDisplayOverrides& o) {
                if (view.empty())
                    o.colorView.reset();
                else
                    o.colorView = view;
            });
        });
    };
    addView(tr("Default (%1)").arg(color.available() ? QString::fromStdString(settingsTarget.view) : tr("sRGB")), {});
    viewMenu->addSeparator();
    const std::vector<std::string> views =
        color.available() ? color.views(settingsTarget.display) : std::vector<std::string>{kRawView};
    for (const std::string& view : views) addView(QString::fromStdString(view), view);

    // A checkable entry for one on/off option.
    auto addSwitch = [this, edit, &shown](QMenu* to, const QString& text, const char* name,
                                          bool HydraViewportWindow::DisplayOptions::* option,
                                          std::optional<bool> ViewportDisplayOverrides::* override) {
        QAction* action = to->addAction(text);
        action->setObjectName(QString::fromLatin1(name));
        action->setCheckable(true);
        action->setChecked(shown.*option);
        connect(action, &QAction::triggered, this,
                [edit, override](bool on) { edit([on, override](ViewportDisplayOverrides& o) { o.*override = on; }); });
        return action;
    };
    using Options = HydraViewportWindow::DisplayOptions;
    using Overrides = ViewportDisplayOverrides;
    QMenu* purposes = menu->addMenu(tr("Purposes"));
    purposes->setObjectName(QStringLiteral("purposesMenu"));
    addSwitch(purposes, tr("Guide"), "showGuidesAction", &Options::showGuides, &Overrides::showGuides);
    addSwitch(purposes, tr("Proxy"), "showProxyAction", &Options::showProxy, &Overrides::showProxy);
    addSwitch(purposes, tr("Render"), "showRenderAction", &Options::showRender, &Overrides::showRender);
    QMenu* lights = menu->addMenu(tr("Lights"));
    lights->setObjectName(QStringLiteral("lightsMenu"));
    addSwitch(lights, tr("Scene Lights"), "sceneLightsAction", &Options::sceneLights, &Overrides::sceneLights);
    QAction* cameraLight =
        addSwitch(lights, tr("Camera Light"), "cameraLightAction", &Options::cameraLight, &Overrides::cameraLight);
    cameraLight->setToolTip(tr("Storm only"));
    addSwitch(lights, tr("Dome Light"), "domeLightAction", &Options::domeLight, &Overrides::domeLight);
    // Which of the stage's lights or cameras are drawn as wireframes: Off, Selected Only, On.
    auto addGizmoMenu = [this, edit, &shown](QMenu* to, const QString& text, const QString& name,
                                             GizmoDisplay HydraViewportWindow::DisplayOptions::* option,
                                             std::optional<GizmoDisplay> ViewportDisplayOverrides::* override) {
        QMenu* submenu = to->addMenu(text);
        submenu->setObjectName(name + QStringLiteral("Menu"));
        auto* group = new QActionGroup(submenu);
        for (GizmoDisplay display : kGizmoDisplays) {
            QAction* action = submenu->addAction(tr(qPrintable(gizmoDisplayLabel(display))));
            action->setObjectName(QStringLiteral("%1_%2").arg(name, QLatin1String(gizmoDisplayName(display))));
            action->setCheckable(true);
            action->setChecked(shown.*option == display);
            group->addAction(action);
            connect(action, &QAction::triggered, this,
                    [edit, override, display]() { edit([override, display](ViewportDisplayOverrides& o) { o.*override = display; }); });
        }
        return submenu;
    };
    // Not a light of the frame: the stage's lights drawn as wireframes
    // (docs/done/VIEWPORT_LIGHTS.md).
    lights->addSeparator();
    addGizmoMenu(lights, tr("Light Gizmos"), QStringLiteral("lightGizmos"), &Options::lightGizmos, &Overrides::lightGizmos);
    addSwitch(menu, tr("Scene Materials"), "sceneMaterialsAction", &Options::sceneMaterials, &Overrides::sceneMaterials);
    addSwitch(menu, tr("Cull Backfaces"), "cullBackfacesAction", &Options::cullBackfaces, &Overrides::cullBackfaces);
    QAction* ambientOcclusion = addSwitch(menu, tr("Ambient Occlusion"), "ambientOcclusionAction",
                                          &Options::ambientOcclusion, &Overrides::ambientOcclusion);
    ambientOcclusion->setToolTip(tr("In the shaded modes"));
    addSwitch(menu, tr("Anti-aliasing (FXAA)"), "fxaaAction", &Options::fxaa, &Overrides::fxaa);
    addSwitch(menu, tr("Show Colliders"), "showCollidersAction", &Options::showColliders, &Overrides::showColliders);
    // The stage's cameras drawn as wireframes (docs/done/VIEWPORT_CAMERA.md §11), as Lights > Light
    // Gizmos is.
    addGizmoMenu(menu, tr("Camera Gizmos"), QStringLiteral("cameraGizmos"), &Options::cameraGizmos, &Overrides::cameraGizmos);
    // What's drawn over the render (viewport_overlays.h): each on unless switched off here.
    // Color By (docs/done/PRIMVAR_VIEWER.md §17): the geometry colored by a primvar.
    populateColorByMenu(menu->addMenu(tr("Color By")));
    // Primvar visualizations (docs/done/PRIMVAR_VISUALIZERS.md): what the selection's prim types
    // draw.
    populateVisualizeMenu(menu->addMenu(tr("Visualize")));
    QMenu* overlays = menu->addMenu(tr("Overlays"));
    overlays->setObjectName(QStringLiteral("overlaysMenu"));
    for (const ViewportOverlay& overlay : ViewportOverlays::instance().overlays()) {
        QAction* action = overlays->addAction(overlay.label);
        action->setObjectName(QString::fromStdString("overlay:" + overlay.id));
        action->setCheckable(true);
        action->setChecked(!m_viewport->hiddenOverlays().count(overlay.id));
        connect(action, &QAction::toggled, this, [this, id = overlay.id](bool on) {
            std::set<std::string> hidden = m_viewport->hiddenOverlays();
            if (on) {
                hidden.erase(id);
            } else {
                hidden.insert(id);
            }
            m_viewport->setHiddenOverlays(std::move(hidden));
        });
    }
    addSwitch(menu, tr("Dome Light Textures"), "domeLightTexturesAction", &Options::domeLightTextures,
              &Overrides::domeLightTextures);

    menu->addSeparator();
    QAction* showGrid = menu->addAction(tr("Show Grid"));
    showGrid->setObjectName(QStringLiteral("showGridAction"));
    showGrid->setCheckable(true);
    showGrid->setChecked(shown.showGrid);
    connect(showGrid, &QAction::triggered, this, [this](bool on) {
        ViewportDisplayOverrides overrides = m_displayOverrides;
        overrides.showGrid = on;
        setDisplayOverrides(overrides);
    });
    QMenu* selection = menu->addMenu(tr("Selection"));
    selection->setObjectName(QStringLiteral("selectionStyleMenu"));
    auto* styles = new QActionGroup(selection);  // exclusive: one style checked
    const SelectionStyle currentStyle = shown.selectionStyle;
    for (SelectionStyle style : {SelectionStyle::Solid, SelectionStyle::Outline, SelectionStyle::Wireframe}) {
        QAction* action = selection->addAction(tr(qPrintable(selectionStyleLabel(style))));
        action->setObjectName(QStringLiteral("selectionStyle_%1").arg(QLatin1String(selectionStyleName(style))));
        action->setCheckable(true);
        action->setChecked(style == currentStyle);
        styles->addAction(action);
        connect(action, &QAction::triggered, this, [this, style]() {
            ViewportDisplayOverrides overrides = m_displayOverrides;
            overrides.selectionStyle = style;
            setDisplayOverrides(overrides);
        });
    }
    // The heads-up display and its parts (docs/done/VIEWPORT_HUD.md §5).
    QMenu* hud = menu->addMenu(tr("HUD"));
    hud->setObjectName(QStringLiteral("hudMenu"));
    addSwitch(hud, tr("Show HUD"), "hudAction", &Options::hud, &Overrides::hud);
    hud->addSeparator();
    const struct {
        const char* text;
        const char* name;
        bool Options::* option;
        std::optional<bool> Overrides::* override;
    } hudParts[] = {
        {"Camera and Renderer", "hudCameraAction", &Options::hudCamera, &Overrides::hudCamera},
        {"Axes", "hudAxesAction", &Options::hudAxes, &Overrides::hudAxes},
        {"Scene Counts", "hudStatsAction", &Options::hudStats, &Overrides::hudStats},
        {"Performance", "hudPerformanceAction", &Options::hudPerformance, &Overrides::hudPerformance},
        {"Tool Readout", "hudToolReadoutAction", &Options::hudToolReadout, &Overrides::hudToolReadout},
        {"Prim Under Cursor", "hudRolloverAction", &Options::hudRollover, &Overrides::hudRollover},
    };
    for (const auto& part : hudParts) {
        addSwitch(hud, tr(part.text), part.name, part.option, part.override)->setEnabled(shown.hud);
    }

    QAction* dialog = menu->addAction(tr("Display..."), this, [this]() { showDisplayDialog(); });
    dialog->setObjectName(QStringLiteral("displayDialogAction"));
    QAction* defaults = menu->addAction(tr("Use Settings Defaults"), this, [this]() { setDisplayOverrides({}); });
    defaults->setObjectName(QStringLiteral("displayDefaultsAction"));
    defaults->setToolTip(tr("Drop all of this viewport's own display values"));
    defaults->setEnabled(!m_displayOverrides.isEmpty());

    ViewportMenuEntries::instance().populate(menu, this);
}

void ViewportViewPanel::setCameraNavigation(const std::string& mode) {
    if (std::find_if(std::begin(kCameraNavigations), std::end(kCameraNavigations),
                     [&mode](const char* name) { return mode == name; }) == std::end(kCameraNavigations)) {
        return;
    }
    ViewportDisplayOverrides overrides = m_displayOverrides;
    overrides.cameraNavigation = mode;
    setDisplayOverrides(overrides);
}

void ViewportViewPanel::playblastInteractively() {
    const StageRefPtr stage = currentStage();
    if (!stage || !m_viewport) return;
    QSettings settings = usdcc::ui::appSettings();
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Playblast"));
    auto* form = new QFormLayout(&dialog);
    const TimeRange playing = stage->playbackRange();
    auto* start = new QDoubleSpinBox(&dialog);
    auto* end = new QDoubleSpinBox(&dialog);
    for (QDoubleSpinBox* spin : {start, end}) {
        spin->setRange(-1e6, 1e6);
        spin->setDecimals(0);
    }
    start->setValue(playing.start);
    end->setValue(playing.end);
    auto* step = new QDoubleSpinBox(&dialog);
    step->setRange(0.1, 1000.0);
    step->setDecimals(1);
    step->setValue(1.0);
    auto* file = new QLineEdit(&dialog);
    file->setText(settings.value(QStringLiteral("Viewport/playblastPattern"),
                                 QDir(QDir::homePath()).filePath(QStringLiteral("playblast/frame.####.png")))
                      .toString());
    file->setToolTip(tr("#### (or <frame>, $F4) is the frame number; PNG, JPEG or TIFF by the extension. Or .mp4, for one video"));
    auto* browse = new QPushButton(tr("Browse..."), &dialog);
    connect(browse, &QPushButton::clicked, &dialog, [&dialog, file]() {
        const QString chosen = QFileDialog::getSaveFileName(&dialog, tr("Playblast"), file->text(),
                                                            tr("Images (*.png *.jpg *.tif);;Video (*.mp4)"));
        if (!chosen.isEmpty()) file->setText(chosen);
    });
    auto* fileRow = new QHBoxLayout();
    fileRow->addWidget(file, 1);
    fileRow->addWidget(browse);
    form->addRow(tr("First frame:"), start);
    form->addRow(tr("Last frame:"), end);
    form->addRow(tr("Step:"), step);
    form->addRow(tr("File:"), fileRow);
    auto* sound = new QCheckBox(&dialog);
    bool wantsSound = true;
    const auto showSound = [&wantsSound, sound, step, file, has = hasSound(*stage)]() {
        const QString pattern = file->text().trimmed();
        const bool fits = soundFits(pattern, step->value());
        sound->setEnabled(has && fits);
        sound->setChecked(has && fits && wantsSound);
        const bool isVideo = isPlayblastVideo(pattern);
        const QString name = QFileInfo(isVideo ? playblastVideoFile(pattern) : playblastSoundFile(pattern)).fileName();
        sound->setText(has ? tr("Write the stage's sound to %1").arg(name) : tr("The stage has no sound"));
        sound->setToolTip(has && !fits ? tr("Only with a step of 1: the images wouldn't fit the sound") : isVideo ? tr("In the video")
                                                                                                                  : tr("Beside the images, and exactly as long"));
    };
    connect(sound, &QCheckBox::clicked, &dialog, [&wantsSound](bool checked) { wantsSound = checked; });
    connect(step, &QDoubleSpinBox::valueChanged, &dialog, showSound);
    connect(file, &QLineEdit::textChanged, &dialog, showSound);
    showSound();
    form->addRow(tr("Sound:"), sound);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Playblast"));
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    dialog.resize(usdcc::ui::scaled::size(520, 10));
    if (dialog.exec() != QDialog::Accepted || file->text().trimmed().isEmpty()) return;
    settings.setValue(QStringLiteral("Viewport/playblastPattern"), file->text().trimmed());

    PlayblastOptions options;
    options.frames = {start->value(), end->value()};
    options.step = step->value();
    options.pattern = file->text().trimmed();
    options.sound = sound->isChecked();
    // The dialog closes at its last step, which is the end of the sound or the video.
    const int more = options.sound || isPlayblastVideo(options.pattern) ? 1 : 0;
    const int total = int(playblastFrames(options).size()) + more;
    QProgressDialog progress(tr("Playblasting..."), tr("Cancel"), 0, total, this);
    progress.setWindowTitle(tr("Playblast"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    QString error;
    int frames = 0;
    const QStringList files = playblast(*m_viewport, *stage, options, [&progress, more, &frames](int done, int all) {
                                            frames = done;
                                            progress.setMaximum(all + more);
                                            progress.setValue(done);
                                            return !progress.wasCanceled(); }, &error);
    progress.close();
    if (!error.isEmpty()) {
        QMessageBox::warning(this, tr("Playblast"), tr("The playblast stopped: %1").arg(error));
        return;
    }
    if (!files.isEmpty()) {
        USDCC_LOG_TOAST(usdcc::core::LogLevel::Info, "usdcc.playblast", "Playblast: {} frames written to {}",
                        frames, QDir::toNativeSeparators(QFileInfo(files.front()).absolutePath()).toStdString());
    }
}

}  // namespace usdcc::usd
