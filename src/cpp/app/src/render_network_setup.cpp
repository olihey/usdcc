// Final renders beyond this instance (docs/done/FINAL_RENDER.md §5.2, §7): the Render Queue
// panel, the render network in the peers' rooms, render queue servers, and the Swarm.

#include "app_context.h"
#include "app_setup.h"

#include "usdcc/core/settings.h"
#include "usdcc/ui/app_settings.h"
#include "usdcc/ui/settings.h"
#include "usdcc/ui/peers_controller.h"
#include "usdcc/ui/toast_manager.h"
#include "usdcc/usd/render/final_renderer.h"
#include "usdcc/usd/render/render_menu.h"
#include "usdcc/usd/render/render_network.h"
#include "usdcc/usd/render/render_queue.h"
#include "usdcc/usd/render/render_queue_panel.h"
#include "usdcc/usd/render/render_scheduler.h"
#include "usdcc/usd/render/swarm_panel.h"

#include <QCoreApplication>
#include <QDir>
#include <QRegularExpression>
#include <QSettings>

#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace usdcc::app {

void setUpRenderNetwork(AppContext& ctx) {
    usdcc::ui::MainWindow& window = *ctx.window;
    usdcc::usd::StageManager& stageManager = *ctx.stageManager;
    usdcc::ui::PeersController* peersController = ctx.peersController;

    // The Render Queue (docs/done/FINAL_RENDER.md §5.2): off until a render is queued or the user
    // opens it. Rendering stops when the app quits.
    auto* renderQueuePanel = new usdcc::render::RenderQueueSidePanel(&usdcc::render::RenderScheduler::instance());
    // A frame's Share sends it to a chat room (docs/done/PEERS.md §10.1).
    renderQueuePanel->setPeers(peersController);
    window.addSidePanel(renderQueuePanel, Qt::RightDockWidgetArea);
    renderQueuePanel->hide();
    ctx.hooks.install(&usdcc::render::setShowRenderQueue, [renderQueuePanel]() {
        renderQueuePanel->reveal();
    });
    QObject::connect(&ctx.app, &QCoreApplication::aboutToQuit, []() {
        auto& scheduler = usdcc::render::RenderScheduler::instance();
        for (const usdcc::render::RenderJobPtr& job : scheduler.jobs()) scheduler.cancel(job->id);
    });

    // Distributed final renders (docs/done/FINAL_RENDER.md §7): in every room, this instance says
    // what it renders; render nodes there become workers of the render queue, and with Render
    // for peers on, it renders theirs.
    const auto trustedFingerprints = []() {
        const QString text = QString::fromStdString(usdcc::core::Settings::instance().get<std::string>("FinalRender/trusted"));
        return text.split(QRegularExpression(QStringLiteral("[\\s,;]+")), Qt::SkipEmptyParts);
    };
    usdcc::render::RenderNetworkOptions renderNetworkOptions;
    renderNetworkOptions.folder = QDir(usdcc::ui::userDataFolder()).filePath(QStringLiteral("render-network"));
    renderNetworkOptions.isNode = []() { return usdcc::core::Settings::instance().get<bool>("FinalRender/node"); };
    renderNetworkOptions.trusted = [trustedFingerprints](const usdcc::peers::Peer& peer) {
        return !peer.fingerprint.isEmpty() && trustedFingerprints().contains(peer.fingerprint, Qt::CaseInsensitive);
    };
    renderNetworkOptions.ask = [&window, trustedFingerprints](const usdcc::peers::Peer& from, const QString& what,
                                                              std::function<void(bool)> answer) {
        if (!usdcc::core::Settings::instance().get<bool>("FinalRender/askUntrusted", true)) {
            answer(false);
            return;
        }
        auto answered = std::make_shared<bool>(false);
        const auto once = [answered, answer](bool take) {
            if (*answered) return;
            *answered = true;
            answer(take);
        };
        usdcc::core::ToastRequest request = usdcc::core::ToastRequest::sticky();
        request.title = QObject::tr("Render for %1?").arg(from.name).toStdString();
        request.body = what.toStdString();
        QList<usdcc::ui::ToastAction> actions;
        actions.append({QObject::tr("Render"), [once]() { once(true); }});
        actions.append({QObject::tr("Always for %1").arg(from.name), [once, from, trustedFingerprints]() {
                            QStringList trusted = trustedFingerprints();
                            if (!from.fingerprint.isEmpty() && !trusted.contains(from.fingerprint)) trusted.append(from.fingerprint);
                            usdcc::core::Settings::instance().setValue("FinalRender/trusted", trusted.join(QLatin1Char(' ')).toStdString());
                            once(true);
                        }});
        actions.append({QObject::tr("Decline"), [once]() { once(false); }});
        window.toasts()->show(request, actions);
    };
    auto* renderNetwork = new usdcc::render::RenderNetwork(std::move(renderNetworkOptions), &window);
    usdcc::render::RenderNetwork::setInstance(renderNetwork);
    // Render queue servers in those rooms (docs/in-progress/RENDER_NODE.md §4.4): Render on > Queue
    // sends jobs to them, and the Render Queue panel lists theirs.
    usdcc::render::RenderQueueClient::Options renderQueueOptions;
    renderQueueOptions.folder = QDir(usdcc::ui::userDataFolder()).filePath(QStringLiteral("render-queue"));
    auto* renderQueues = new usdcc::render::RenderQueueClient(std::move(renderQueueOptions), &window);
    usdcc::render::RenderQueueClient::setInstance(renderQueues);
    renderQueuePanel->setQueueClient(renderQueues);
    // Only render_queue rooms (addRoom() ignores the others).
    for (usdcc::peers::Room* room : peersController->peers()->rooms(usdcc::peers::RoomType::RenderQueue)) {
        renderNetwork->addRoom(room);
        renderQueues->addRoom(room);
    }
    QObject::connect(peersController->peers(), &usdcc::peers::Peers::roomAdded, renderNetwork,
                     [renderNetwork, renderQueues](usdcc::peers::Room* room) {
                         renderNetwork->addRoom(room);
                         if (room->type() == usdcc::peers::RoomType::RenderQueue) renderQueues->addRoom(room);
                     });
    // Where this instance's jobs go: app state, kept between runs.
    {
        QSettings settings = usdcc::ui::appSettings();
        usdcc::render::PeerDispatch dispatch;
        const QString distribute = settings.value(QStringLiteral("FinalRender/distribute"), QStringLiteral("local")).toString();
        if (distribute == u"local" || distribute == u"both" || distribute == u"peers" || distribute == u"queue") {
            dispatch.distribute = distribute.toStdString();
        }
        dispatch.queue = settings.value(QStringLiteral("FinalRender/queue")).toString().toStdString();
        const QString delivery = settings.value(QStringLiteral("FinalRender/delivery"), QStringLiteral("packaged")).toString();
        if (delivery == u"packaged" || delivery == u"shared") dispatch.delivery = delivery.toStdString();
        for (const QString& key : settings.value(QStringLiteral("FinalRender/rooms")).toStringList()) {
            dispatch.rooms.push_back(key.toStdString());
        }
        renderNetwork->setDispatch(dispatch);
    }
    QObject::connect(renderNetwork, &usdcc::render::RenderNetwork::dispatchChanged, renderNetwork, [renderNetwork]() {
        const usdcc::render::PeerDispatch dispatch = renderNetwork->dispatch();
        QSettings settings = usdcc::ui::appSettings();
        settings.setValue(QStringLiteral("FinalRender/distribute"), QString::fromStdString(dispatch.distribute));
        settings.setValue(QStringLiteral("FinalRender/delivery"), QString::fromStdString(dispatch.delivery));
        settings.setValue(QStringLiteral("FinalRender/queue"), QString::fromStdString(dispatch.queue));
        QStringList rooms;
        for (const std::string& key : dispatch.rooms) rooms.append(QString::fromStdString(key));
        settings.setValue(QStringLiteral("FinalRender/rooms"), rooms);
    });
    QObject::connect(peersController->peers(), &usdcc::peers::Peers::roomRemoved, renderNetwork,
                     [renderNetwork, renderQueues](usdcc::peers::Room* room) {
                         renderNetwork->removeRoom(room);
                         renderQueues->removeRoom(room);
                     });
    // Render > Swarm: the render queue rooms and who is in them.
    auto* swarmPanel = new usdcc::render::SwarmSidePanel(renderNetwork, peersController);
    swarmPanel->setQueues(renderQueues);
    window.addSidePanel(swarmPanel, Qt::RightDockWidgetArea);
    swarmPanel->hide();
    ctx.hooks.install(&usdcc::render::setShowSwarm, [swarmPanel]() {
        swarmPanel->reveal();
    });
    ctx.renderersAdvertised = usdcc::render::FinalRenderers::instance().changed.connect([renderNetwork]() { renderNetwork->advertise(); });
    ctx.renderNodeSetting = usdcc::core::Settings::instance().changed.connect([renderNetwork](const std::string& key) {
        if (key == "FinalRender/node") renderNetwork->advertise();
    });

    // `presence` says which stage each peer has open.
    ctx.presenceOnCurrentStage = stageManager.currentStageChanged.connect(
        [peersController](const usdcc::usd::StageRefPtr&) { peersController->updatePresence(); });
}

}  // namespace usdcc::app
