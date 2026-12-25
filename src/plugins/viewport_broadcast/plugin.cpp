// Viewport Broadcast (docs/done/VIEWPORT_BROADCAST.md): Broadcast in a viewport's menus hosts
// a room of usdcc_peers that serves a web page, copies the page's link, and sends the
// viewport's picture to everyone who opens it, whenever it changes. The Broadcast panel
// (phase 2) has the link, the watchers and their chat.
#include "broadcast.h"
#include "broadcast_panel.h"

#include "usdcc/plugin/plugin.h"

#include "usdcc/core/settings.h"
#include "usdcc/core/toast.h"
#include "usdcc/peers/peers.h"
#include "usdcc/peers/room.h"
#include "usdcc/ui/main_window.h"
#include "usdcc/ui/peer_relays.h"
#include "usdcc/ui/peers_controller.h"
#include "usdcc/ui/settings.h"
#include "usdcc/ui/toast.h"
#include "usdcc/ui/toast_manager.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/render_view_panel.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <QApplication>
#include <QClipboard>
#include <QGuiApplication>
#include <QMessageBox>
#include <QPushButton>
#include <QPointer>

namespace {

using usdcc::broadcast::Broadcast;
using usdcc::usd::ViewportViewPanel;

// One viewport's picture: what HydraViewportWindow drew last, told by frameRendered().
class ViewportSource : public usdcc::broadcast::FrameSource {
public:
    explicit ViewportSource(ViewportViewPanel* panel) : m_panel(panel) {
        connect(panel->hydraWindow(), &usdcc::usd::HydraViewportWindow::frameRendered, this,
                &FrameSource::frameChanged);
        connect(panel, &usdcc::ui::ViewPanel::stageChanged, this, [this](const usdcc::usd::StageRefPtr& stage) {
            if (!stage) {
                Q_EMIT gone(tr("The stage closed"));
                return;
            }
            Q_EMIT titleChanged();
            Q_EMIT frameChanged();
        });
        connect(panel, &QObject::destroyed, this, [this] { Q_EMIT gone(tr("The viewport closed")); });
        // Closing asks first (the close guard); hidden some other way, a viewport stops
        // drawing, and its watchers would see the last picture for ever.
        connect(panel, &ads::CDockWidget::closed, this, [this] { Q_EMIT gone(tr("The viewport closed")); });
    }

    ViewportViewPanel* panel() const { return m_panel; }

    QImage grab() override { return m_panel ? m_panel->hydraWindow()->grabFrame() : QImage(); }

    bool canNavigate() const override { return true; }

    // A watcher's move (docs/done/VIEWPORT_BROADCAST.md §6), in this viewport's pixels. Not while
    // the host's own mouse is on the camera: the host always wins (§2.1).
    bool navigate(const QString& move, double x, double y) override {
        if (!m_panel) return false;
        usdcc::usd::HydraViewportWindow* window = m_panel->hydraWindow();
        if (window->isMouseNavigating()) return false;
        if (move == QLatin1String("orbit")) {
            window->orbitBy(x * window->width(), y * window->height());
        } else if (move == QLatin1String("pan")) {
            window->panBy(x * window->width(), y * window->height());
        } else if (move == QLatin1String("zoom")) {
            window->zoomBy(x);
        } else if (move == QLatin1String("fit")) {
            m_panel->fitView(QStringLiteral("selection"));
        } else {
            return false;
        }
        return true;
    }

    QString title() const override {
        if (!m_panel) return {};
        const usdcc::usd::StageRefPtr& stage = m_panel->currentStage();
        const QString stageName =
            stage ? QString::fromStdString(stage->usdStage()->GetRootLayer()->GetDisplayName()) : QString();
        return stageName.isEmpty() ? m_panel->windowTitle()
                                   : QStringLiteral("%1 · %2").arg(m_panel->windowTitle(), stageName);
    }

private:
    QPointer<ViewportViewPanel> m_panel;
};

// A Render View's picture (phase 5): what the renderer showed last, in display colors.
// Watchers can't navigate it: it follows a viewport's camera or one of the stage's. It
// reads the view's pictures while it lives, so one that presents on its own (RTX) reads its
// frames back for it (§11.10), and stops when the broadcast ends.
class RenderViewSource : public usdcc::broadcast::FrameSource {
public:
    explicit RenderViewSource(usdcc::usd::RenderViewPanel* panel) : m_panel(panel) {
        panel->addImageReader();
        connect(panel, &usdcc::usd::RenderViewPanel::imageShown, this, &FrameSource::frameChanged);
        connect(panel, &usdcc::ui::ViewPanel::stageChanged, this, [this](const usdcc::usd::StageRefPtr& stage) {
            if (!stage) {
                Q_EMIT gone(tr("The stage closed"));
                return;
            }
            Q_EMIT titleChanged();
        });
        connect(panel, &QObject::destroyed, this, [this] { Q_EMIT gone(tr("The Render View closed")); });
        connect(panel, &ads::CDockWidget::closed, this, [this] { Q_EMIT gone(tr("The Render View closed")); });
    }

    ~RenderViewSource() override {
        if (m_panel) m_panel->removeImageReader();
    }

    QImage grab() override { return m_panel ? m_panel->currentImage() : QImage(); }

    QString title() const override {
        if (!m_panel) return {};
        const usdcc::usd::StageRefPtr& stage = m_panel->currentStage();
        const QString stageName =
            stage ? QString::fromStdString(stage->usdStage()->GetRootLayer()->GetDisplayName()) : QString();
        return stageName.isEmpty() ? m_panel->windowTitle()
                                   : QStringLiteral("%1 · %2").arg(m_panel->windowTitle(), stageName);
    }

private:
    QPointer<usdcc::usd::RenderViewPanel> m_panel;
};

// The border around a viewport while it's broadcast, the page's LIVE red.
const QColor kLiveRed(229, 83, 75);

// What the plugin keeps: one broadcast at a time, in the first version (§12 question 6).
struct State {
    usdcc::plugin::Host* host = nullptr;
    int closeGuard = 0;
    QPointer<Broadcast> broadcast;
    QPointer<usdcc::broadcast::FrameSource> source;
    QPointer<ViewportViewPanel> viewport;  // When the source is a viewport, for its border
    QPointer<usdcc::broadcast::BroadcastPanel> panel;
};
State* g_state = nullptr;

QString setting(const QString& key) { return g_state->host->settingKey(key); }

// Settings > Peers > Viewport Broadcast. The keys are the plugin's own, as before there
// was a page for them.
void defineSettings() {
    auto& settings = usdcc::core::Settings::instance();
    settings.define({.key = setting(QStringLiteral("onNetwork")).toStdString(),
                     .category = "Peers",
                     .group = "Viewport Broadcast",
                     .label = "Broadcast on the network",
                     .description = "Watchers on other machines can open the link. Off, only this machine can "
                                    "(and a tunnel running on it). Windows asks once whether to let usdcc through.",
                     .type = usdcc::core::SettingType::Bool,
                     .defaultValue = true});
    settings.define({.key = setting(QStringLiteral("port")).toStdString(),
                     .category = "Peers",
                     .group = "Viewport Broadcast",
                     .label = "Port",
                     .description = "The port the broadcast's page and pictures use. Taken: any free one.",
                     .type = usdcc::core::SettingType::Int,
                     .defaultValue = 47810,
                     .minimum = 1024,
                     .maximum = 65535});
    settings.define({.key = setting(QStringLiteral("publicAddress")).toStdString(),
                     .category = "Peers",
                     .group = "Viewport Broadcast",
                     .label = "Public address",
                     .description = "For watchers outside this network: the address of your own tunnel or reverse "
                                    "proxy (cloudflared, Tailscale Funnel, ngrok, ...) pointed at the port, such as "
                                    "https://watch.example.com/. The link uses it. The tunnel's operator can see "
                                    "the pictures. Empty: the link is this machine's.",
                     .type = usdcc::core::SettingType::String,
                     .defaultValue = std::string()});
    settings.define({.key = setting(QStringLiteral("throughRelay")).toStdString(),
                     .category = "Peers",
                     .group = "Viewport Broadcast",
                     .label = "Through a relay",
                     .description = "For watchers anywhere: the broadcast goes through a relay of Settings > Peers > "
                                    "Relays, which serves the page. The pictures and the chat are encrypted between "
                                    "this app and each page, so the relay sees only their sizes. Wins over the public "
                                    "address.",
                     .type = usdcc::core::SettingType::Bool,
                     .defaultValue = false});
    settings.define({.key = setting(QStringLiteral("relay")).toStdString(),
                     .category = "Peers",
                     .group = "Viewport Broadcast",
                     .label = "Relay",
                     .description = "Which relay Through a relay uses, by its name in Settings > Peers > Relays. "
                                    "Empty: the first one.",
                     .type = usdcc::core::SettingType::String,
                     .defaultValue = std::string()});
}

void toast(const QString& title, const QString& body, const QList<usdcc::ui::ToastAction>& actions = {},
           usdcc::core::ToastKind kind = usdcc::core::ToastKind::Info) {
    if (!g_state) return;
    usdcc::ui::MainWindow* window = g_state->host->mainWindow;
    if (!window || !window->toasts()) return;
    usdcc::core::ToastRequest request;
    request.kind = kind;
    request.title = title.toStdString();
    request.body = body.toStdString();
    window->toasts()->show(request, actions);
}

bool isBroadcasting(const ViewportViewPanel* panel) {
    return g_state->broadcast && g_state->broadcast->isLive() && g_state->source && g_state->viewport == panel;
}

// From toasts too, which may outlive the plugin's state at quit.
void copyLink() {
    if (g_state && g_state->broadcast) QGuiApplication::clipboard()->setText(g_state->broadcast->link().toString());
}

void stopBroadcast(const QString& reason = {}) {
    if (g_state && g_state->broadcast) g_state->broadcast->stop(reason);
}

void showPanel() {
    if (!g_state || !g_state->panel) return;
    g_state->panel->reveal();
}

// Before a viewport that's broadcast closes: close it and end the broadcast, or keep both.
bool mayClose(ViewportViewPanel* panel) {
    if (!isBroadcasting(panel)) return true;
    const int watchers = static_cast<int>(g_state->broadcast->watchers().size());
    QMessageBox box(QMessageBox::Warning, QObject::tr("Broadcasting"),
                    QObject::tr("%1 is being broadcast.").arg(g_state->source->title()), QMessageBox::NoButton,
                    panel->window());
    box.setInformativeText(watchers == 0 ? QObject::tr("Closing it ends the broadcast.")
                                         : QObject::tr("Closing it ends the broadcast for %n watcher(s).", nullptr, watchers));
    QPushButton* close = box.addButton(QObject::tr("Close and Stop Broadcast"), QMessageBox::DestructiveRole);
    QPushButton* cancel = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(cancel);
    box.setEscapeButton(cancel);
    box.exec();
    if (box.clickedButton() != close) return false;
    stopBroadcast(QObject::tr("The viewport closed"));
    return true;
}

// Broadcasts `source` (owned from here on); `panel` is the viewport it shows, if it is one.
void startBroadcast(usdcc::broadcast::FrameSource* source, ViewportViewPanel* panel) {
    stopBroadcast();  // One at a time: another viewport's ends
    usdcc::plugin::Host& host = *g_state->host;
    if (!host.peers || !host.peers->peers()) {
        delete source;
        toast(QObject::tr("Can't broadcast"), QObject::tr("This app has no Peers."), {}, usdcc::core::ToastKind::Error);
        return;
    }
    const QSettings settings = usdcc::ui::appSettings();
    Broadcast::Options options;
    // On the network by default: Windows asks once whether to let usdcc through. Off, on
    // this machine only (for checks, and for a tunnel run on this machine).
    const bool onNetwork = settings.value(setting(QStringLiteral("onNetwork")), true).toBool() &&
                           !qEnvironmentVariableIsSet("USDCC_BROADCAST_LOOPBACK");
    options.address = onNetwork ? QHostAddress(QHostAddress::Any) : QHostAddress(QHostAddress::LocalHost);
    options.port = static_cast<quint16>(settings.value(setting(QStringLiteral("port")), 47810).toUInt());
    options.pageDirectory = QString::fromStdWString((host.folder / "web").wstring());
    options.allowedOrigins = settings.value(setting(QStringLiteral("allowedOrigins"))).toStringList();
    // A tunnel's address (phase 4a): only an http(s) one with a host is taken.
    const QUrl publicAddress =
        QUrl::fromUserInput(settings.value(setting(QStringLiteral("publicAddress"))).toString().trimmed());
    if (publicAddress.isValid() && !publicAddress.host().isEmpty() &&
        (publicAddress.scheme() == QLatin1String("https") || publicAddress.scheme() == QLatin1String("http"))) {
        options.publicAddress = publicAddress;
    }
    // Through a Peers relay (phase 4b): the one named in this plugin's settings, else the first.
    if (settings.value(setting(QStringLiteral("throughRelay")), false).toBool()) {
        QString why;
        const std::optional<usdcc::ui::PeerRelay> relay = usdcc::ui::peerRelayFor(
            QString::fromStdString(
                usdcc::core::Settings::instance().get<std::string>(setting(QStringLiteral("relay")).toStdString())),
            &why);
        if (!relay) {
            delete source;
            toast(QObject::tr("Can't broadcast"), QObject::tr("Through a relay is on. %1.").arg(why), {},
                  usdcc::core::ToastKind::Error);
            return;
        }
        options.relay = QUrl(relay->url.trimmed());
        options.relayToken = relay->token;
    }

    options.name = QObject::tr("Broadcast: %1").arg(source->title());
    QString error;
    Broadcast* broadcast = Broadcast::start(host.peers->peers(), source, options, &error);
    if (!broadcast) {
        delete source;
        toast(QObject::tr("Can't broadcast"), error, {}, usdcc::core::ToastKind::Error);
        return;
    }
    source->setParent(broadcast);
    g_state->broadcast = broadcast;
    g_state->source = source;
    g_state->viewport = panel;
    // Which viewport is sent, at a glance.
    if (panel) panel->setBorderColor(kLiveRed);
    host.log(usdcc::core::LogLevel::Info, "Broadcasting " + source->title().toStdString() + " on port " +
                                              std::to_string(broadcast->room()->port()));

    QObject::connect(broadcast, &Broadcast::watcherJoined, broadcast, [](const usdcc::peers::Peer& watcher) {
        toast(QObject::tr("%1 is watching").arg(watcher.name), {});
    });
    // A watcher asks to navigate (§2.1): Allow or Deny, on a toast that stays.
    QPointer<Broadcast> asked(broadcast);
    QObject::connect(broadcast, &Broadcast::navigateAsked, broadcast, [asked](const usdcc::peers::Peer& watcher) {
        if (!g_state) return;
        usdcc::ui::MainWindow* window = g_state->host->mainWindow;
        if (!window || !window->toasts() || !asked) return;
        usdcc::core::ToastRequest request = usdcc::core::ToastRequest::sticky();
        request.title = QObject::tr("%1 asks to navigate %2")
                            .arg(watcher.name, asked->source() ? asked->source()->title() : QString())
                            .toStdString();
        request.body = QObject::tr("They move this viewport's camera until you take it back.").toStdString();
        const QString id = watcher.id;
        window->toasts()->show(request, {{QObject::tr("Allow"), [asked, id] {
                                              if (asked) asked->allowNavigating(id);
                                          }},
                                         {QObject::tr("Deny"), [asked, id] {
                                              if (asked) asked->denyNavigating(id);
                                          }}});
    });
    QPointer<ViewportViewPanel> broadcastPanel(panel);
    QObject::connect(broadcast, &Broadcast::stopped, broadcast, [broadcast, broadcastPanel](const QString& reason) {
        if (broadcastPanel) broadcastPanel->setBorderColor({});
        // The reason as the body, unless it only says the same again.
        const QString title = QObject::tr("The broadcast ended");
        toast(title, reason == title || reason == QLatin1String("The broadcast ended") ? QString() : reason);
        broadcast->deleteLater();
    });

    if (g_state->panel) g_state->panel->setBroadcast(broadcast);
    // The link is copied and shown once there is one: at once, or through a relay when the
    // relay has the room (and not again when it has it again).
    const auto announce = [broadcast] {
        if (!g_state || g_state->broadcast != broadcast || broadcast->link().isEmpty()) return;
        copyLink();
        QList<usdcc::ui::ToastAction> actions{{QObject::tr("Copy Link"), [] { copyLink(); }},
                                              {QObject::tr("Watchers"), [] { showPanel(); }},
                                              {QObject::tr("Stop"), [] { stopBroadcast(); }}};
        toast(QObject::tr("Broadcasting %1").arg(broadcast->source() ? broadcast->source()->title() : QString()),
              QObject::tr("The link is copied: whoever opens it in a browser watches this viewport.\n%1")
                  .arg(broadcast->link().toString(QUrl::RemoveFragment)),
              actions);
    };
    if (broadcast->isRelayed()) {
        auto* once = new QObject(broadcast);
        QObject::connect(broadcast, &Broadcast::linkChanged, once, [announce, once] {
            announce();
            once->deleteLater();
        });
        QObject::connect(broadcast, &Broadcast::relayFailed, broadcast, [](const QString& reason) {
            toast(QObject::tr("The broadcast's relay"), reason, {}, usdcc::core::ToastKind::Warning);
        });
        toast(QObject::tr("Broadcasting %1").arg(source->title()),
              QObject::tr("Through the relay: the link follows once the relay has the broadcast."));
    } else {
        announce();
    }
}

}  // namespace

USDCC_PLUGIN_EXPORT void usdcc_plugin_activate(usdcc::plugin::Host& host) {
    g_state = new State;
    g_state->host = &host;
    g_state->closeGuard = ViewportViewPanel::addCloseGuard(&mayClose);
    defineSettings();
    // The Broadcast panel, hidden until asked for (View menu, the toast's Watchers); a saved
    // layout shows it where it was.
    if (host.mainWindow) {
        auto* panel = new usdcc::broadcast::BroadcastPanel(host.peers);
        QObject::connect(panel, &usdcc::broadcast::BroadcastPanel::stopRequested, panel, [] { stopBroadcast(); });
        QObject::connect(panel, &usdcc::broadcast::BroadcastPanel::copyRequested, panel, [] { copyLink(); });
        // Starting from the panel: any viewport or Render View open now (phase 5).
        panel->setSourceLister([] {
            QList<usdcc::broadcast::BroadcastPanel::Source> sources;
            for (ViewportViewPanel* viewport : ViewportViewPanel::openViewports()) {
                if (!viewport->isClosed()) sources.append({viewport->windowTitle(), viewport});
            }
            for (QWidget* widget : QApplication::allWidgets()) {
                auto* view = qobject_cast<usdcc::usd::RenderViewPanel*>(widget);
                if (view && !view->isClosed()) sources.append({view->windowTitle(), view});
            }
            return sources;
        });
        QObject::connect(panel, &usdcc::broadcast::BroadcastPanel::startRequested, panel, [](QWidget* chosen) {
            if (auto* viewport = qobject_cast<ViewportViewPanel*>(chosen)) {
                startBroadcast(new ViewportSource(viewport), viewport);
            } else if (auto* view = qobject_cast<usdcc::usd::RenderViewPanel*>(chosen)) {
                startBroadcast(new RenderViewSource(view), nullptr);
            }
        });
        host.addSidePanel(panel, Qt::RightDockWidgetArea);
        panel->hide();
        g_state->panel = panel;
    }
    // A Broadcast submenu in every viewport's tab menu and options menu: what doesn't
    // apply to this viewport is greyed out. Start on another viewport ends this one's.
    const auto live = [](ViewportViewPanel* panel) { return isBroadcasting(panel); };
    const auto notLive = [](ViewportViewPanel* panel) { return !isBroadcasting(panel); };
    host.addViewportMenuAction(QStringLiteral("Broadcast/Start Broadcast"), [](ViewportViewPanel* panel) { startBroadcast(new ViewportSource(panel), panel); }, {}, {}, notLive);
    host.addViewportMenuAction(QStringLiteral("Broadcast/Stop Broadcast"), [](ViewportViewPanel*) { stopBroadcast(); }, {}, {}, live);
    host.addViewportMenuAction(QStringLiteral("Broadcast/Copy Link"), [](ViewportViewPanel*) { copyLink(); }, {}, {}, live);
}

USDCC_PLUGIN_EXPORT void usdcc_plugin_deactivate(usdcc::plugin::Host&) {
    ViewportViewPanel::removeCloseGuard(g_state->closeGuard);
    if (g_state->broadcast) {
        if (g_state->viewport) g_state->viewport->setBorderColor({});
        QObject::disconnect(g_state->broadcast, nullptr, nullptr, nullptr);
        delete g_state->broadcast.data();  // Closes the room
    }
    delete g_state->panel.data();
    delete g_state;
    g_state = nullptr;
}
