// One height for every control in a panel toolbar (usdcc/ui/toolbar_height.h): buttons,
// dropdowns and text fields in each panel's #panelToolbar rows line up, with the app's
// theme, and follow the UI scale. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"

#include "usdcc/core/settings.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/ui/theme.h"
#include "usdcc/ui/toolbar_height.h"
#include "usdcc/usd/attributes_view_panel.h"
#include "usdcc/usd/dependencies_view_panel.h"
#include "usdcc/usd/layer_editor_view_panel.h"
#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usda_view_panel.h"
#include "usdcc/usd/validation_view_panel.h"

#include <QApplication>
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
