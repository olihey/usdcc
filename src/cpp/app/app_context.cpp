#include "app_context.h"

#include "usdcc/ui/session_store.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <DockManager.h>

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <QFileInfo>

namespace usdcc::app {

bool AppContext::restart(const QStringList& arguments) {
    restartRequested = true;
    restartArguments = arguments;
    window->close();
    if (window->isVisible()) restartRequested = false;
    return restartRequested;
}

bool AppContext::restartWithLastSession() {
    return restart({QStringLiteral("--open-session"), QLatin1String(ui::session::kLastSessionName)});
}

usd::StageRefPtr openStageOfFile(const usd::StageManager& stages, const QString& path) {
    const QString wanted = QFileInfo(path).canonicalFilePath();
    if (wanted.isEmpty()) return nullptr;
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)  // case-insensitive file systems, by default
    constexpr Qt::CaseSensitivity kPathCase = Qt::CaseInsensitive;
#else
    constexpr Qt::CaseSensitivity kPathCase = Qt::CaseSensitive;
#endif
    for (const usd::StageRefPtr& stage : stages.stages()) {
        const QString open =
            QFileInfo(QString::fromStdString(stage->usdStage()->GetRootLayer()->GetRealPath())).canonicalFilePath();
        if (!open.isEmpty() && open.compare(wanted, kPathCase) == 0) return stage;
    }
    return nullptr;
}

void bringStageForward(AppContext& ctx, const usd::StageRefPtr& stage) {
    ui::MainWindow& window = *ctx.window;
    ui::ViewPanel* shown = nullptr;
    for (ads::CDockWidget* dockWidget : window.dockManager()->dockWidgetsMap()) {
        auto* viewportPanel = qobject_cast<usd::ViewportViewPanel*>(dockWidget);
        if (!viewportPanel || viewportPanel->currentStage() != stage) continue;
        shown = viewportPanel;
        if (!viewportPanel->isClosed()) break;  // one on screen first
    }
    if (shown) {
        if (shown->isClosed()) shown->toggleView(true);
        shown->setAsCurrentTab();
    } else {
        shown = ctx.panelTypes.open(QStringLiteral("viewport"), stage, window.dockManager(), &window);
    }
    if (shown) window.dockManager()->setDockWidgetFocused(shown);
    ctx.stageManager->setCurrentStage(stage);
}

}  // namespace usdcc::app
