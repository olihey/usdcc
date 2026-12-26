#pragma once

// The Render menu (docs/done/FINAL_RENDER.md §5): Render Frame, Render Animation, Render All
// Passes, Render Settings, Render Queue, Swarm; and submitRender(), which the menu, the Render
// Settings panel and Python share.

#include "usdcc/core/export.h"
#include "usdcc/usd/render/render_job.h"
#include "usdcc/usd/stage.h"

#include <QMenu>

#include <functional>
#include <string>
#include <vector>

namespace ads {
class CDockManager;
}

namespace usdcc::ui {
class ViewPanelRegistry;
}

namespace usdcc::usd {
class StageManager;
}

namespace usdcc::render {

// Makes a job for `stage` (its RenderSettings `settings`, or its default; with `pass`, that
// RenderPass prim's) and queues it: the frame the stage shows, or the frame range. The camera, when
// the settings name none, is the active viewport's, if it shows this stage. On failure, says why:
// in a message box with `parent`, or only in `error` without one. Returns the job, or null.
USDCC_USD_UI_API RenderJobPtr submitRender(const usdcc::usd::StageRefPtr& stage, const PXR_NS::SdfPath& settings,
                                           bool animation, QWidget* parent, std::string* error = nullptr,
                                           const std::string& rendererOverride = {}, const PXR_NS::SdfPath& pass = {});

// submitRender() for each of the stage's passes that this stage renders (passesToRender()), each
// with its own settings and renderer. Asks about the stage's validation once, and says in one
// message which passes couldn't be queued. Returns the jobs.
USDCC_USD_UI_API std::vector<RenderJobPtr> submitAllPasses(const usdcc::usd::StageRefPtr& stage, bool animation, QWidget* parent);

// How the viewport draws `stage`, as a job's display (docs/done/FINAL_RENDER.md §2.4): the active
// viewport's, when it shows the stage, else Settings > Viewport's defaults.
USDCC_USD_UI_API RenderDisplay viewportRenderDisplay(const usdcc::usd::StageRefPtr& stage);

// What submitRender() calls once a job is queued: shows the Render Queue (main.cpp's).
USDCC_USD_UI_API void setShowRenderQueue(std::function<void()> show);
// What Render > Swarm calls: shows the Swarm panel (main.cpp's).
USDCC_USD_UI_API void setShowSwarm(std::function<void()> show);

// The Render menu, for the current stage. "renderSettings" opens with `panelTypes`.
USDCC_USD_UI_API QMenu* createRenderMenu(usdcc::usd::StageManager* stageManager, usdcc::ui::ViewPanelRegistry* panelTypes,
                                         ads::CDockManager* dockManager, QWidget* parent);

}  // namespace usdcc::render
