// File > Close Stage and its Close All (close_stage_dialog.h): the question
// about the panels still showing the closing stages offers Follow Current Stage and
// only stages that stay open, so none when every stage closes. Panels that follow the
// current stage aren't asked about. Runs in usdcc_ui_tests (Qt's offscreen platform).
#include "test_harness.h"

#include "usdcc/ui/main_window.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/close_stage_dialog.h"
#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <DockManager.h>

#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QPointer>
#include <QRadioButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>

#include <functional>
#include <memory>

using usdcc::ui::MainWindow;
using usdcc::usd::CloseStageDialog;
using usdcc::usd::OutlinerViewPanel;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;

namespace {
// Settings in Qt's test-mode folder, never the user's.
struct TestMode {
    TestMode() { QStandardPaths::setTestModeEnabled(true); }
    ~TestMode() { QStandardPaths::setTestModeEnabled(false); }
};

QStringList choices(const CloseStageDialog& dialog) {
    QStringList texts;
    if (auto* combo = dialog.findChild<QComboBox*>("closeStageReplacement")) {
        for (int i = 0; i < combo->count(); ++i) {
            if (!combo->itemText(i).isEmpty()) texts << combo->itemText(i);  // not the separator
        }
    }
    return texts;
}

// Runs `answer` on the Close Stage dialog that opens next.
void answerNextDialog(std::function<void(CloseStageDialog*)> answer) {
    auto* poll = new QTimer(qApp);
    poll->setInterval(5);
    QObject::connect(poll, &QTimer::timeout, qApp, [poll, answer]() {
        auto* dialog = qobject_cast<CloseStageDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        poll->stop();
        poll->deleteLater();
        answer(dialog);
    });
    poll->start();
}
}  // namespace

USDCC_TEST(close_stage_dialog_offers_stages_staying_open) {
    // The dialog's scaled minimum width needs a controller: without one,
    // UiScaleController::instance() makes a lasting one on the application,
    // which later tests' controllers would then sit behind.
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    const StageRefPtr one = stages.createStage();
    const StageRefPtr two = stages.createStage();
    const StageRefPtr three = stages.createStage();

    CloseStageDialog single(&stages, one, {QStringLiteral("Viewport")});
    const QStringList others = choices(single);
    CHECK(others.size() == 4 && others.first() == "Follow Current Stage" && others.last() == "No stage",
          "closing one: Follow Current Stage, the two others, then No stage: %s", qPrintable(others.join(", ")));
    CHECK(single.replacement() == two && !single.followCurrentStage(), "the first other stage is chosen");
    single.findChild<QComboBox*>("closeStageReplacement")->setCurrentIndex(0);
    CHECK(single.followCurrentStage() && !single.replacement(), "Follow Current Stage names no stage");
    CHECK(single.windowTitle() == "Close Stage", "titled for one");

    CloseStageDialog pair(&stages, std::vector<StageRefPtr>{one, two}, {QStringLiteral("Viewport")});
    CHECK(choices(pair).size() == 3 && choices(pair).last() == "No stage", "closing two: the third, then No stage");
    CHECK(pair.replacement() == three, "which switches the panels to it");

    CloseStageDialog all(&stages, stages.stages(), {QStringLiteral("Viewport")});
    CHECK(choices(all) == QStringList({"Follow Current Stage", "No stage"}), "Close All: no stage to switch to: %s",
          qPrintable(choices(all).join(", ")));
    CHECK(!all.replacement() && !all.followCurrentStage(), "No stage is chosen, which leaves the panels empty");
    CHECK(all.windowTitle() == "Close Stages", "titled for several");
}

USDCC_TEST(close_all_stages) {
    TestMode testMode;
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr one = stages.createStage();
    const StageRefPtr two = stages.createStage();

    MainWindow window;
    ads::CDockManager* docks = window.dockManager();
    QPointer<OutlinerViewPanel> a = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("A"), &window);
    QPointer<OutlinerViewPanel> b = new OutlinerViewPanel(&stages, two, undo, QStringLiteral("B"), &window);
    docks->addDockWidget(ads::LeftDockWidgetArea, a);
    docks->addDockWidget(ads::RightDockWidgetArea, b);
    window.resize(900, 500);
    window.show();
    QApplication::processEvents();

    // Cancel keeps everything.
    QStringList offered;
    answerNextDialog([&offered](CloseStageDialog* dialog) {
        offered = choices(*dialog);
        dialog->reject();
    });
    CHECK(!usdcc::usd::closeStagesInteractively(&stages, stages.stages(), &window), "cancelled");
    CHECK(offered == QStringList({"Follow Current Stage", "No stage"}), "one question for both, offering no stage: %s",
          qPrintable(offered.join(", ")));
    CHECK(stages.stages().size() == 2 && a->currentStage() == one && b->currentStage() == two, "nothing closed");

    // Switching to No stage: every stage closes, the panels stay, empty.
    answerNextDialog([](CloseStageDialog* dialog) { dialog->accept(); });
    CHECK(usdcc::usd::closeStagesInteractively(&stages, stages.stages(), &window), "closed");
    CHECK(stages.stages().empty(), "every stage");
    CHECK(a && b && !a->currentStage() && !b->currentStage(), "the panels stay, with no stage");
}

USDCC_TEST(close_stage_leaves_following_panels) {
    TestMode testMode;
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr one = stages.createStage();
    const StageRefPtr two = stages.createStage();
    const StageRefPtr three = stages.createStage();

    MainWindow window;
    ads::CDockManager* docks = window.dockManager();
    QPointer<OutlinerViewPanel> following = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("Following"), &window);
    QPointer<OutlinerViewPanel> set = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("Set"), &window);
    docks->addDockWidget(ads::LeftDockWidgetArea, following);
    docks->addDockWidget(ads::RightDockWidgetArea, set);
    window.resize(900, 500);
    window.show();
    following->setFollowsCurrentStage(true);
    QApplication::processEvents();
    CHECK(stages.currentStage() == one && following->currentStage() == one, "setup: both show the current stage");

    // Closing the panels closes only the one set to the stage.
    QString question;
    answerNextDialog([&question](CloseStageDialog* dialog) {
        for (const QLabel* label : dialog->findChildren<QLabel*>()) question += label->text();
        dialog->findChildren<QRadioButton*>().value(0)->setChecked(true);
        dialog->accept();
    });
    CHECK(usdcc::usd::closeStageInteractively(&stages, one, &window), "closed");
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(question.contains("Set") && !question.contains("Following"), "asked about the other panel only: %s",
          qPrintable(question));
    CHECK(!set && following && !following->isClosed(), "which is closed; the following one stays");
    CHECK(following && following->followsCurrentStage() && following->currentStage() == two &&
              stages.currentStage() == two,
          "and shows the stage that's current next");

    // Switched to Follow Current Stage.
    QPointer<OutlinerViewPanel> other = new OutlinerViewPanel(&stages, two, undo, QStringLiteral("Other"), &window);
    docks->addDockWidget(ads::RightDockWidgetArea, other);
    QApplication::processEvents();
    answerNextDialog([](CloseStageDialog* dialog) {
        dialog->findChild<QComboBox*>("closeStageReplacement")->setCurrentIndex(0);
        dialog->accept();
    });
    CHECK(usdcc::usd::closeStageInteractively(&stages, two, &window), "closed");
    CHECK(other && other->followsCurrentStage() && other->currentStage() == three, "the panel follows from then on");

    // Only following panels left: nothing to ask.
    bool asked = false;
    QTimer watchdog;
    watchdog.setInterval(5);
    QObject::connect(&watchdog, &QTimer::timeout, &watchdog, [&asked]() {
        if (auto* dialog = qobject_cast<CloseStageDialog*>(QApplication::activeModalWidget())) {
            asked = true;
            dialog->reject();
        }
    });
    watchdog.start();
    CHECK(usdcc::usd::closeStageInteractively(&stages, three, &window) && !asked, "closed without a question");
    CHECK(following && other && !following->currentStage() && !other->currentStage(), "the last one: they're empty");
    const StageRefPtr four = stages.createStage();
    CHECK(following->currentStage() == four && other->currentStage() == four, "until another opens");
}
