// One height for every control in a panel toolbar (usdcc/ui/toolbar_height.h): buttons,
// dropdowns and text fields in each panel's #panelToolbar rows line up, with the app's
// theme, and follow the UI scale. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/core/settings.h"
#include "usdcc/peers/discovery.h"
#include "usdcc/peers/peers.h"
#include "usdcc/ui/log_panel.h"
#include "usdcc/ui/peers_controller.h"
#include "usdcc/ui/peers_side_panel.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/ui/theme.h"
#include "usdcc/ui/toolbar_height.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/usd/attributes_view_panel.h"
#include "usdcc/usd/curve_editor_view_panel.h"
#include "usdcc/usd/dope_sheet_view_panel.h"
#include "usdcc/usd/material_editor_view_panel.h"
#include "usdcc/usd/primvars_view_panel.h"
#include "usdcc/usd/render_view_panel.h"
#include "usdcc/usd/schema_explorer_view_panel.h"
#include "usdcc/usd/viewport_view_panel.h"
#include "usdcc/usd/dependencies_view_panel.h"
#include "usdcc/usd/layer_editor_view_panel.h"
#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/render/render_settings_view_panel.h"
#include "usdcc/usd/render/swarm_panel.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usda_view_panel.h"
#include "usdcc/usd/validation_view_panel.h"

#include <QApplication>
#include <QLayout>
#include <QToolButton>
#include <QLineEdit>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <memory>
#include <string>
#include <vector>

using namespace usdcc::usd;

namespace {
// The controls the rule sizes that are on screen, and whether they're all `height` tall.
bool alignedAt(QWidget* panel, int height, std::string* report) {
    bool ok = true;
    int count = 0;
    for (QWidget* widget : panel->findChildren<QWidget*>()) {
        if (!widget->isVisible() || !usdcc::ui::toolbar::isToolbarControl(widget)) continue;
        ++count;
        if (widget->height() != height) {
            ok = false;
            *report += std::string(widget->metaObject()->className()) + " '" + widget->objectName().toStdString() + "' " +
                       std::to_string(widget->height()) + " min " + std::to_string(widget->minimumHeight()) + " max " +
                       std::to_string(widget->maximumHeight()) + " fitted " +
                       std::to_string(widget->property("usdccToolbarFitted").toBool()) + " bar " +
                       std::to_string(widget->parentWidget()->height()) + "/" + std::to_string(widget->parentWidget()->maximumHeight()) + "; ";
        }
    }
    if (count < 2) {
        *report += "only " + std::to_string(count) + " controls; ";
        return false;
    }
    return ok;
}

// A renderer's panel, with nothing of a renderer's own: just its top bar.
class BareRenderViewPanel final : public RenderViewPanel {
public:
    using RenderViewPanel::RenderViewPanel;
    usdcc::ui::ViewPanel* duplicate(QWidget*) const override { return nullptr; }
};

void settle() {
    for (int i = 0; i < 5; ++i) QApplication::processEvents();
}
}  // namespace

USDCC_TEST(toolbar_controls_share_one_height) {
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir settings;
    auto& app = *static_cast<QApplication*>(QCoreApplication::instance());
    // The app's scale controller: the one the rule binds to (an earlier test may have left one).
    std::unique_ptr<usdcc::ui::UiScaleController> own;
    if (!app.findChild<usdcc::ui::UiScaleController*>(QString(), Qt::FindDirectChildrenOnly)) {
        own = std::make_unique<usdcc::ui::UiScaleController>(app, settings.filePath(QStringLiteral("ui.ini")));
    }
    usdcc::ui::UiScaleController& scale = usdcc::ui::UiScaleController::instance();
    const int percentBefore = scale.percent();
    const QString before = app.styleSheet();
    usdcc::ui::theme::apply(app);

    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr stage = stages.createStage();
    std::vector<std::unique_ptr<QWidget>> panels;
    panels.emplace_back(std::make_unique<UsdaViewPanel>(&stages, stage));
    panels.emplace_back(std::make_unique<OutlinerViewPanel>(&stages, stage, undo));
    panels.emplace_back(std::make_unique<LayerEditorViewPanel>(&stages, stage, undo));
    panels.emplace_back(std::make_unique<DependenciesViewPanel>(&stages, stage, undo));
    panels.emplace_back(std::make_unique<AttributesViewPanel>(&stages, stage, undo));
    panels.emplace_back(std::make_unique<ValidationViewPanel>(&stages, stage, undo));
    panels.emplace_back(std::make_unique<usdcc::render::RenderSettingsViewPanel>(&stages, stage, undo, QStringLiteral("Render Settings")));
    panels.emplace_back(std::make_unique<ViewportViewPanel>(&stages, stage, std::make_shared<usdcc::tools::ToolSet>(), undo));
    panels.emplace_back(std::make_unique<BareRenderViewPanel>(&stages, stage, QStringLiteral("Render")));
    panels.emplace_back(std::make_unique<MaterialEditorViewPanel>(&stages, stage, undo, QStringLiteral("Material Editor")));
    panels.emplace_back(std::make_unique<PrimvarsViewPanel>(&stages, stage, undo));
    panels.emplace_back(std::make_unique<PrimvarViewPanel>(&stages, stage, QStringLiteral("table"), QStringLiteral("Primvar"),
                                                           nullptr, undo));
    panels.emplace_back(std::make_unique<CurveEditorViewPanel>(&stages, stage, undo));
    panels.emplace_back(std::make_unique<DopeSheetViewPanel>(&stages, stage, undo));
    panels.emplace_back(std::make_unique<SchemaExplorerViewPanel>(&stages, stage, undo));
    for (const auto& panel : panels) {
        panel->resize(900, 500);
        panel->show();
    }
    settle();
    const int height = scale.pixels(usdcc::ui::toolbar::kControlHeight);
    for (const auto& panel : panels) {
        std::string report;
        CHECK(alignedAt(panel.get(), height, &report), "%s: every toolbar control %d px: %s",
              panel->metaObject()->className(), height, report.c_str());
    }

    // One top bar for all of them: switching tabs between panels moves nothing in it. The
    // options button sits in the same place, the bar is as tall, with the same margins (but
    // the right one: the Attributes panel's ends where its property rows do).
    {
        struct Bar {
            QRect button;
            int height = 0;
            QMargins margins;
        };
        const auto barOf = [](QWidget* panel, Bar* bar) {
            auto* button = panel->findChild<QToolButton*>(QStringLiteral("panelMenuButton"));
            if (!button || !button->isVisible()) return false;
            QWidget* toolbar = button->parentWidget();
            if (!toolbar || toolbar->objectName() != QLatin1String("panelToolbar") || !toolbar->layout()) return false;
            bar->button = QRect(button->mapTo(panel, QPoint(0, 0)), button->size());
            bar->height = toolbar->height();
            const QMargins margins = toolbar->layout()->contentsMargins();
            bar->margins = QMargins(margins.left(), margins.top(), 0, margins.bottom());
            return true;
        };
        Bar first;
        CHECK(barOf(panels[0].get(), &first), "%s has a #panelToolbar with the options button",
              panels[0]->metaObject()->className());
        for (const auto& panel : panels) {
            Bar bar;
            const char* name = panel->metaObject()->className();
            const bool found = barOf(panel.get(), &bar);
            CHECK(found, "%s has a #panelToolbar with the options button", name);
            if (!found) continue;
            CHECK(bar.button == first.button, "%s: options button at %d,%d %dx%d, not %d,%d %dx%d", name, bar.button.x(),
                  bar.button.y(), bar.button.width(), bar.button.height(), first.button.x(), first.button.y(),
                  first.button.width(), first.button.height());
            CHECK(bar.height == first.height, "%s: top bar %d px tall, not %d", name, bar.height, first.height);
            CHECK(bar.margins == first.margins, "%s: top bar margins %d,%d,_,%d, not %d,%d,_,%d", name, bar.margins.left(),
                  bar.margins.top(), bar.margins.bottom(), first.margins.left(), first.margins.top(), first.margins.bottom());
        }
    }

    // A line edit's clear button is the line edit's, not a toolbar control.
    QLineEdit* filter = nullptr;
    for (QLineEdit* edit : panels[1]->findChildren<QLineEdit*>()) {
        if (usdcc::ui::toolbar::isToolbarControl(edit)) filter = edit;
    }
    CHECK(filter != nullptr, "the Outliner's filter is a toolbar control");
    if (filter) {
        for (QWidget* inside : filter->findChildren<QWidget*>()) {
            CHECK(!usdcc::ui::toolbar::isToolbarControl(inside), "its own buttons aren't");
        }
    }

    // At another UI scale, all of them follow.
    scale.setPercent(150);
    settle();
    const int scaled = scale.pixels(usdcc::ui::toolbar::kControlHeight);
    CHECK(scaled != height, "150%% is taller");
    for (const auto& panel : panels) {
        std::string report;
        CHECK(alignedAt(panel.get(), scaled, &report), "%s at 150%%: %s", panel->metaObject()->className(), report.c_str());
    }
    scale.setPercent(percentBefore);
    panels.clear();
    app.setStyleSheet(before);
}

namespace {
// A panel's top bar: its topmost #panelToolbar, and the first control in it.
struct TopBar {
    QWidget* bar = nullptr;
    QWidget* first = nullptr;
};

TopBar topBarOf(QWidget* panel) {
    TopBar top;
    int topY = 0;
    for (QWidget* widget : panel->findChildren<QWidget*>(QStringLiteral("panelToolbar"))) {
        if (!widget->isVisible()) continue;
        const int y = widget->mapTo(panel, QPoint(0, 0)).y();
        if (!top.bar || y < topY) {
            top.bar = widget;
            topY = y;
        }
    }
    if (!top.bar) return top;
    for (QWidget* widget : top.bar->findChildren<QWidget*>()) {
        if (!widget->isVisible() || !usdcc::ui::toolbar::isToolbarControl(widget)) continue;
        if (!top.first || widget->mapTo(top.bar, QPoint(0, 0)).x() < top.first->mapTo(top.bar, QPoint(0, 0)).x()) {
            top.first = widget;
        }
    }
    return top;
}
}  // namespace

// The panels without a Stage dropdown (Log, Peers, Swarm) have the same top bar as those
// with one: as tall, its first control in the same place, at the toolbar height.
USDCC_TEST(toolbar_side_panels_match_stage_panels) {
    QStandardPaths::setTestModeEnabled(true);
    TestSettings testSettings;
    QTemporaryDir settings;
    auto& app = *static_cast<QApplication*>(QCoreApplication::instance());
    std::unique_ptr<usdcc::ui::UiScaleController> own;
    if (!app.findChild<usdcc::ui::UiScaleController*>(QString(), Qt::FindDirectChildrenOnly)) {
        own = std::make_unique<usdcc::ui::UiScaleController>(app, settings.filePath(QStringLiteral("ui.ini")));
    }
    usdcc::ui::UiScaleController& scale = usdcc::ui::UiScaleController::instance();
    const QString before = app.styleSheet();
    usdcc::ui::theme::apply(app);
    usdcc::ui::PeersController::defineSettings();

    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr stage = stages.createStage();
    auto reference = std::make_unique<OutlinerViewPanel>(&stages, stage, undo);

    usdcc::peers::Peers::Options options;
    options.profile.name = QStringLiteral("Anna");
    options.roomsFolder = settings.filePath(QStringLiteral("rooms"));
    options.network = std::make_unique<usdcc::peers::FakeNetworkDiscovery>(QStringLiteral("toolbar test"));
    auto controller = std::make_unique<usdcc::ui::PeersController>(
        std::make_unique<usdcc::peers::Peers>(std::move(options)), nullptr, usdcc::ui::PeersController::Hooks{});

    std::vector<std::unique_ptr<QWidget>> panels;
    panels.emplace_back(std::make_unique<usdcc::ui::LogPanel>(nullptr, usdcc::core::LogHub::instance(),
                                                              settings.filePath(QStringLiteral("log.ini"))));
    panels.emplace_back(std::make_unique<usdcc::ui::PeersSidePanel>(controller.get()));
    panels.emplace_back(std::make_unique<usdcc::render::SwarmSidePanel>(nullptr, controller.get()));
    reference->resize(600, 400);
    reference->show();
    for (const auto& panel : panels) {
        panel->resize(600, 400);
        panel->show();
    }
    settle();

    const TopBar want = topBarOf(reference.get());
    CHECK(want.bar && want.first, "the Outliner has a top bar with a control");
    if (!want.bar || !want.first) return;
    const QPoint wantAt = want.first->mapTo(want.bar, QPoint(0, 0));
    const int height = scale.pixels(usdcc::ui::toolbar::kControlHeight);
    for (const auto& panel : panels) {
        const char* name = panel->metaObject()->className();
        const TopBar top = topBarOf(panel.get());
        CHECK(top.bar && top.first, "%s has a #panelToolbar top bar with a control", name);
        if (!top.bar || !top.first) continue;
        const QPoint at = top.first->mapTo(top.bar, QPoint(0, 0));
        CHECK(at == wantAt, "%s: its first control at %d,%d in the bar, not %d,%d", name, at.x(), at.y(), wantAt.x(), wantAt.y());
        CHECK(top.bar->height() == want.bar->height(), "%s: top bar %d px tall, not %d", name, top.bar->height(),
              want.bar->height());
        CHECK(top.bar->mapTo(panel.get(), QPoint(0, 0)).x() == 0 && top.bar->width() == panel->width(),
              "%s: the bar spans the panel", name);
        CHECK(top.first->height() == height, "%s: its first control %d px, not %d", name, top.first->height(), height);
    }
    panels.clear();
    app.setStyleSheet(before);
}
