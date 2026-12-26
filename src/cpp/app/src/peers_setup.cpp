// Peers (docs/done/PEERS.md): the controller, Send to, the Peers panel, the Log panel's Share,
// and shared stages.

#include "app_context.h"
#include "app_setup.h"
#include "usdcc/app/peers_send.h"
#include "usdcc/app/startup.h"

#include "usdcc/core/settings.h"
#include "usdcc/ui/log_panel.h"
#include "usdcc/ui/peer_rooms_debug_dialog.h"
#include "usdcc/ui/peers_controller.h"
#include "usdcc/ui/peers_side_panel.h"
#include "usdcc/ui/toast_manager.h"
#include "usdcc/usd/asset_environment.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/share/shared_stages.h"
#include "usdcc/usd/share/shared_stages_section.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/stage.h>

#include <QAction>
#include <QFileDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QStatusBar>
#include <QUrl>

#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace usdcc::app {

void setUpPeers(AppContext& ctx) {
    usdcc::usd::StageManager& stageManager = *ctx.stageManager;
    usdcc::ui::MainWindow& window = *ctx.window;
    usdcc::scripting::SessionController& sessions = *ctx.sessions;
    const std::shared_ptr<usdcc::usd::UndoManager> undoManager = ctx.undoManager;
    usdcc::scripting::ScriptEditorSidePanel* scriptEditor = ctx.scriptEditor;
    QMenu* sendToMenu = ctx.sendToMenu;
    QMenu* debugMenu = ctx.debugMenu;

    // Peers (docs/done/PEERS.md): rooms with other usdcc instances, found on this machine and
    // network, with the people in them and their chat. Nothing opens a port or goes on
    // the network until a room is hosted or joined, or the panel looks for rooms (§12).
    usdcc::peers::Peers::Options peersOptions = usdcc::app::peersOptions();
    usdcc::ui::PeersController::Hooks peersHooks;
    // A prim path in a chat message selects that prim, if the current stage has it.
    peersHooks.selectPrim = [&stageManager, &window](const QString& path) {
        const usdcc::usd::StageRefPtr stage = stageManager.currentStage();
        const std::string text = path.toStdString();
        if (stage && PXR_NS::SdfPath::IsValidPathString(text) &&
            stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath(text))) {
            stageManager.setSelectedPaths(stage, {PXR_NS::SdfPath(text)});
        } else {
            window.statusBar()->showMessage(QObject::tr("The current stage has no prim %1").arg(path), 5000);
        }
    };
    // A notification's actions (docs/done/PEERS.md §10.2), each only on a click.
    peersHooks.selectPrims = [&stageManager, &window](const QStringList& paths) {
        const usdcc::usd::StageRefPtr stage = stageManager.currentStage();
        std::vector<PXR_NS::SdfPath> found;
        for (const QString& path : paths) {
            const std::string text = path.toStdString();
            if (stage && PXR_NS::SdfPath::IsValidPathString(text) &&
                stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath(text))) {
                found.emplace_back(text);
            }
        }
        if (found.empty()) {
            window.statusBar()->showMessage(QObject::tr("The current stage has none of those prims"), 5000);
        } else {
            stageManager.setSelectedPaths(stage, found);
        }
    };
    peersHooks.openStage = [](const QString& assetPath) { usdcc::usd::openStageFile(assetPath); };
    peersHooks.confirmOpen = [&window](const QUrl& url) {
        // Shown before it opens: a notification could name anything.
        return QMessageBox::question(&window, QObject::tr("Open"),
                                     QObject::tr("A notification wants to open:\n\n%1\n\nOpen it?")
                                         .arg(url.toDisplayString()),
                                     QMessageBox::Open | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Open;
    };
    peersHooks.currentStage = [&stageManager]() {
        const usdcc::usd::StageRefPtr stage = stageManager.currentStage();
        return stage ? QString::fromStdString(stage->usdStage()->GetRootLayer()->GetDisplayName()) : QString();
    };
    auto* peersController = ctx.peersController = new usdcc::ui::PeersController(
        std::make_unique<usdcc::peers::Peers>(std::move(peersOptions)), &window, std::move(peersHooks), &window);
    ctx.hooks.install(&usdcc::scripting::setPeersController, peersController);  // usdcc.peers (docs/done/PEERS.md §8.2)
    usdcc::app::setUpSendTo({peersController, &window, &stageManager, undoManager.get(), &sessions, scriptEditor},
                            sendToMenu);
    auto* peersPanel = new usdcc::ui::PeersSidePanel(peersController);
    window.addSidePanel(peersPanel, Qt::RightDockWidgetArea);
    peersPanel->hide();
    peersController->showPanel = [peersPanel]() {
        peersPanel->reveal();
    };
    peersController->showConversation = [peersController, peersPanel](usdcc::peers::Room* room, const QString& with) {
        peersController->showPanel();
        peersPanel->showConversation(room, with);
    };
    // The Log panel's Share: to a room, or privately to someone in it.
    window.logPanel()->setShareMenu(
        [peersController](QMenu* menu, const QList<usdcc::core::LogRecord>& records) {
            QList<usdcc::ui::PeersController::SharedLogRecord> shared;
            for (const usdcc::core::LogRecord& record : records) {
                shared.append(usdcc::ui::PeersController::sharedRecord(record));
            }
            peersController->fillShareMenu(menu, shared);
        });
    // Shared stages (docs/done/SHARED_STAGE.md): a section of the Peers panel's room view.
    usdcc::usd::share::SharedStages::Hooks shareHooks;
    shareHooks.ask = [&window](const QString& title, const QString& text, const QStringList& buttons) {
        QMessageBox box(QMessageBox::Question, title, text, QMessageBox::NoButton, &window);
        QList<QAbstractButton*> added;
        for (int i = 0; i < buttons.size(); ++i) {
            added << box.addButton(buttons[i], i == 0 ? QMessageBox::AcceptRole
                                                      : (i == buttons.size() - 1 ? QMessageBox::RejectRole
                                                                                 : QMessageBox::ActionRole));
        }
        box.exec();
        return int(added.indexOf(box.clickedButton()));
    };
    shareHooks.locate = [&window](const QString& title, const QString&) {
        return QFileDialog::getOpenFileName(&window, title, QString(),
                                            QObject::tr("USD files (*.usd *.usda *.usdc *.usdz);;All files (*)"));
    };
    shareHooks.notify = [&window](const QString& title, const QString& text,
                                  const QList<std::pair<QString, std::function<void()>>>& actions) {
        usdcc::core::ToastRequest request = usdcc::core::ToastRequest::sticky();
        request.title = title.toStdString();
        request.body = text.toStdString();
        QList<usdcc::ui::ToastAction> toastActions;
        for (const auto& [label, run] : actions) toastActions.append({label, run});
        if (window.toasts()) window.toasts()->show(request, toastActions);
    };
    // Who gets a shared stage's files without the host being asked
    // (docs/done/SHARED_STAGE.md §13.8): the peers trusted to send render jobs (Settings > Final
    // Render), one list for both.
    const auto trustedPeers = []() {
        const QString text = QString::fromStdString(usdcc::core::Settings::instance().get<std::string>("FinalRender/trusted"));
        return text.split(QRegularExpression(QStringLiteral("[\\s,;]+")), Qt::SkipEmptyParts);
    };
    shareHooks.trusted = [trustedPeers](const usdcc::peers::Peer& peer) {
        return !peer.fingerprint.isEmpty() && trustedPeers().contains(peer.fingerprint, Qt::CaseInsensitive);
    };
    shareHooks.trust = [trustedPeers](const usdcc::peers::Peer& peer) {
        QStringList trusted = trustedPeers();
        if (peer.fingerprint.isEmpty() || trusted.contains(peer.fingerprint, Qt::CaseInsensitive)) return;
        trusted.append(peer.fingerprint);
        usdcc::core::Settings::instance().setValue("FinalRender/trusted", trusted.join(QLatin1Char(' ')).toStdString());
    };
    auto* sharedStages =
        new usdcc::usd::share::SharedStages(peersController, stageManager, *undoManager, std::move(shareHooks), &window);
    usdcc::usd::share::SharedStages::setInstance(sharedStages);
    usdcc::usd::share::SharedStages::defineSettings();
    // Reopening a shared stage would end the share.
    ctx.hooks.install(&usdcc::usd::setReopenGuard, [](const usdcc::usd::StageRefPtr& stage) {
        const auto* shared = usdcc::usd::share::SharedStages::instance();
        return shared && shared->isShared(stage)
                   ? QObject::tr("Shared with others: it can't change environment until that ends.")
                   : QString();
    });
    auto* sharedStagesSection = new usdcc::usd::share::SharedStagesSection(sharedStages);
    peersPanel->addRoomSection(sharedStagesSection);
    QObject::connect(peersPanel, &usdcc::ui::PeersSidePanel::roomShown, sharedStagesSection,
                     &usdcc::usd::share::SharedStagesSection::setRoom);
    sharedStagesSection->setRoom(peersPanel->currentRoom());
    // Every room, whatever its type, with its raw data.
    debugMenu->addSeparator();
    QAction* peerRoomsAction = debugMenu->addAction(QObject::tr("Peer &Rooms..."));
    QObject::connect(peerRoomsAction, &QAction::triggered, &window,
                     singleDialog<usdcc::ui::PeerRoomsDebugDialog>([&window, peersController]() {
                         return new usdcc::ui::PeerRoomsDebugDialog(peersController->peers(), &window);
                     }));
}

}  // namespace usdcc::app
