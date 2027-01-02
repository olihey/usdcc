// The stage the app starts with, the three panels it starts with, and a viewport for each
// stage opened after that.

#include "app_context.h"
#include "app_setup.h"
#include "command_line.h"

#include "usdcc/assets/sources.h"
#include "usdcc/assets/activity.h"
#include "usdcc/core/log.h"
#include "usdcc/scripting/session_controller.h"
#include "usdcc/ui/app_settings.h"
#include "usdcc/ui/session_store.h"
#include "usdcc/ui/settings.h"
#include "usdcc/ui/workspace_applier.h"
#include "usdcc/usd/asset_environment.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/attributes_view_panel.h"
#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/save_stage_as.h"
#include "usdcc/usd/stage_opener.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <DockAreaWidget.h>
#include <DockManager.h>

#include <QDir>

namespace usdcc::app {

void openInitialStage(AppContext& ctx) {
    usd::StageManager& stageManager = *ctx.stageManager;
    ui::MainWindow& window = *ctx.window;
    const CommandLine& commandLine = ctx.commandLine;

    // The stage passed on the command line, if any. Without one (or if it
    // failed to open) the app starts with no stage: the panels below are
    // empty, with their Stage dropdowns disabled, until one is opened.
    const QStringList positional = commandLine.positionalArguments();
    // A session to start with (docs/done/SESSIONS.md §4.5): --open-session, or the Last session
    // when Settings > Files > Sessions > On start says so. A stage named too opens after it.
    ctx.startSession = commandLine.value(commandLine.openSession);
    if (ctx.startSession.isEmpty() && scripting::SessionController::loadsLastSessionAtStart() &&
        ui::SessionStore().contains(QLatin1String(ui::session::kLastSessionName))) {
        ctx.startSession = QLatin1String(ui::session::kLastSessionName);
    }
    // Configurations from a URL are fetched in the background
    // (docs/in-progress/ASSET_SOURCES.md §7).
    assets::setFetchSourcesAtLoad(false);
    // Before the stage named on the command line opens: a server its environment doesn't
    // have, which another has, is offered (docs/in-progress/ASSET_SOURCES.md §4), and the
    // environment remembered for its folder is used. Per folder in this profile's data.
    usd::installAssetEnvironmentOffer(&window, &stageManager);
    usd::setAssetFolderFile(QDir(ui::userDataFolder()).filePath(QStringLiteral("asset-folders.json")).toStdString());
    // Held only while the startup panels are made: once the stage closes, nothing keeps it
    // (and its layers, with edits Close Stage discarded) in memory.
    usd::StageRefPtr initialStage;
    if (!positional.isEmpty() && ctx.startSession.isEmpty()) {
        // A URL given on the command line: its host may be contacted, for this session.
        assets::allowHostOfUrl(positional.front().toStdString());
        initialStage = stageManager.openStage(positional.front().toStdString());
        ctx.initialStage = initialStage;
    }
    if (positional.size() > 1) {
        USDCC_LOG_WARNING("usdcc.app", "Only one stage can be opened from the command line; ignored {}",
                          positional.mid(1).join(QStringLiteral(", ")).toStdString());
    }

    // The centre dock area is established here (rather than by MainWindow)
    // since it's the first USD-dependent panel — see MainWindow's comment on
    // why it no longer seeds a stand-in there itself.
    auto* viewport =
        new usd::ViewportViewPanel(&stageManager, initialStage, ctx.toolSet, ctx.undoManager, "Viewport", &window);
    auto* centerArea = window.dockManager()->addDockWidget(ads::CenterDockWidgetArea, viewport);

    auto* outliner = new usd::OutlinerViewPanel(&stageManager, initialStage, ctx.undoManager, "Outliner", &window);
    window.dockManager()->addDockWidgetTabToArea(outliner, centerArea);

    auto* attributes = new usd::AttributesViewPanel(&stageManager, initialStage, ctx.undoManager, "Attributes", &window);
    window.dockManager()->addDockWidgetTabToArea(attributes, centerArea);

    // Their types, so their duplicates are made again after a restart too
    // (ViewPanelRegistry::savePanels()).
    viewport->setProperty(ui::ViewPanelRegistry::kTypeProperty, QStringLiteral("viewport"));
    outliner->setProperty(ui::ViewPanelRegistry::kTypeProperty, QStringLiteral("outliner"));
    attributes->setProperty(ui::ViewPanelRegistry::kTypeProperty, QStringLiteral("attributes"));
}

void showStagesAsTheyOpen(AppContext& ctx) {
    usd::StageManager& stageManager = *ctx.stageManager;
    ui::MainWindow& window = *ctx.window;
    ui::ViewPanelRegistry& panelTypes = ctx.panelTypes;
    const bool& sessionLoading = ctx.sessionLoading;

    // Every stage opened from here on (e.g. via File > Open Stage) is
    // shown in one viewport, which is brought to the front: a viewport with no
    // stage if there is one (one on screen first, else a closed one, which is
    // reopened), otherwise a new viewport (ViewPanelRegistry::open()).
    // Viewports leave this choice to this handler (see
    // ViewportViewPanel::adoptsOpenedStage()); other empty panels switch to the
    // stage themselves. Safe from double-handling initialStage: its
    // stageOpened already fired synchronously (openInitialStage()), before this
    // connection existed. Kept alive for the whole app lifetime by living in the
    // AppContext.
    //
    // The panels are looked up at call time through the dock manager — which
    // also knows floating panels and no longer lists one File > Close Stage is
    // deleting — rather than captured here: restoreLayout() (restoreSession()) can
    // rebuild the dock area tree, and panels come and go.
    //
    // That viewport is focused and the stage made current (docs/
    // docs/done/CURRENT_STAGE.md), as the stage just opened is the one being looked at:
    // bringing a tab to the front doesn't move ADS's focus, so the panel
    // focused before would otherwise keep its stage current.
    // Opens off the UI thread behind a progress dialog (the stage named on the
    // command line, in openInitialStage(), deliberately just blocks instead: there is
    // no window yet). Owned by `window`. Made before the handler below, which asks it how
    // a stage is being opened (Open Stage's options, docs/done/WORKSPACES.md §8).
    auto* stageOpener = new usd::StageOpener(&stageManager, &window);
    ctx.stageOpener = stageOpener;
    ctx.viewportOnStageOpened = stageManager.stageOpened.connect(
        [&window, &panelTypes, &stageManager, &sessionLoading, stageOpener](const usd::StageRefPtr& stage) {
            // While Save Stage As puts the new file in the old stage's panels, the stage
            // it opens gets no viewport of its own.
            if (sessionLoading || usd::isSwitchingStage()) return;
            // Open Stage's options, Make current off: its viewport goes behind, and
            // the current stage stays (docs/done/WORKSPACES.md §8.2).
            const usd::StageOpener::Options* opening = stageOpener->adopting();
            // The first viewport to show it, which may be one of those below, is set up as the
            // stage says (docs/done/VIEWPORT_IN_STAGE.md §5).
            usd::ViewportViewPanel::openWithStageSetup(stage);
            const bool behind = opening && opening->makeCurrent == usd::StageOpener::Options::MakeCurrent::No;
            auto focus = [&](ui::ViewPanel* panel) {
                if (behind) return;
                // Current first: it's the open that makes it so, not the panel's focus
                // (ViewPanel::displacedStage()).
                stageManager.setCurrentStage(stage);
                if (panel) window.dockManager()->setDockWidgetFocused(panel);
            };
            usd::ViewportViewPanel* empty = nullptr;
            for (ads::CDockWidget* dockWidget : window.dockManager()->dockWidgetsMap()) {
                auto* existing = qobject_cast<usd::ViewportViewPanel*>(dockWidget);
                // One following the current stage isn't free: it shows whatever's current.
                if (!existing || existing->followsCurrentStage()) {
                    continue;
                }
                if (!existing->currentStage() && (!empty || (empty->isClosed() && !existing->isClosed()))) {
                    empty = existing;
                }
            }

            if (empty) {
                if (empty->isClosed()) {
                    empty->toggleView(true);
                }
                empty->setStage(stage);
                if (!behind) empty->setAsCurrentTab();
                focus(empty);
                return;
            }

            // Every viewport follows the current stage (Appearance > Follow Current Stage):
            // one on screen shows the stage once it's current, and a new one would only
            // show the same. Made current behind the others, it waits in the Stages menu.
            if (ui::ViewPanelRegistry::followsCurrentStageByDefault(QStringLiteral("viewport"))) {
                ui::ViewPanel* following = nullptr;
                for (ads::CDockWidget* dockWidget : window.dockManager()->dockWidgetsMap()) {
                    auto* existing = qobject_cast<usd::ViewportViewPanel*>(dockWidget);
                    if (existing && !existing->isClosed() && existing->followsCurrentStage()) {
                        following = existing;
                        break;
                    }
                }
                if (following) {
                    if (!behind) following->setAsCurrentTab();
                    focus(following);
                    return;
                }
            }

            // A new viewport, as a tab of the workspace's viewport area (§7.3); without
            // one, beside any viewport. The place Settings names for new ones goes before both.
            ads::CDockManager* docks = window.dockManager();
            const QString type = QStringLiteral("viewport");
            ads::CDockAreaWidget* area = ui::ViewPanelRegistry::dockingArea(type) == ui::ViewPanelRegistry::DockingArea::Automatic
                                             ? ui::workspace::viewportArea(docks)
                                             : nullptr;
            ui::ViewPanel* made = panelTypes.create(type, stage, docks, &window);
            if (made && area) {
                ads::CDockWidget* front = area->currentDockWidget();
                docks->addDockWidgetTabToArea(made, area);
                (behind && front ? front : made)->setAsCurrentTab();
            } else if (made) {
                ui::ViewPanelRegistry::dock(made, docks, /*toFront=*/!behind);
            }
            focus(made);
        });
}

}  // namespace usdcc::app
