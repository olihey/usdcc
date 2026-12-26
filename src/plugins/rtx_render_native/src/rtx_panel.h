#pragma once
#include "rtx_engine.h"
#include "usdcc/plugin/plugin.h"
#include "usdcc/usd/color_management.h"
#include "usdcc/usd/render_view_panel.h"
#include <QWindow>
namespace usdcc::rtx {
class Presentation {
public:
    virtual ~Presentation() = default;
    virtual QWidget* widget() = 0; // owned by RenderViewPanel
    virtual QWindow* window() = 0;
    virtual QString initialize() = 0;
    virtual QString error() const = 0;
    virtual std::shared_ptr<GpuBridge> bridge() const = 0;
    virtual void setFrame(std::shared_ptr<GpuFrame>) = 0;
    // The view transform for linear frames (docs/done/COLOR_MANAGEMENT.md §5).
    virtual void setLut(const usdcc::usd::DisplayLut&) {}
    virtual std::shared_ptr<GpuFrame> currentFrame() const = 0;
    virtual void clear() = 0;
    virtual void releaseResources() = 0;
    virtual void close() = 0;
    std::function<void(QSize, const QString&)> presented;
};
using EngineFactory = std::function<std::unique_ptr<Engine>(QString, QString, std::shared_ptr<GpuBridge>)>;
using PresentationFactory = std::function<std::unique_ptr<Presentation>()>;
std::unique_ptr<Presentation> createVulkanPresentation();
usdcc::usd::RenderViewPanel* createRtxPanel(usdcc::plugin::Host&, usdcc::usd::StageRefPtr,
                                            const QString&, QWidget*, EngineFactory, PresentationFactory);
// Settings > RTX > Lighting (docs/in-progress/RTX_LIGHT_INTENSITY.md §4).
inline constexpr const char* kMatchStormLightsKey = "RtxRender/matchStormLights";
// The LUT the window applies a linear frame's view transform with: size³ texels.
inline constexpr int kRtxLutSize = 65;
inline constexpr const char* kLightMultiplierKey = "RtxRender/lightMultiplier";
// ±10 stops; the dialog shows three decimals.
inline constexpr double kMinLightMultiplier = 0.001;
inline constexpr double kMaxLightMultiplier = 1000.0;
void defineRtxSettings();
void quiesceRtxPanels();
// Where ovrtx and ovstage are: USDCC_RTX_*_ROOT, runtime.json beside the plugin, or runtime/
// under its folder (docs/done/RTX_RENDER.md, Setup).
struct RuntimeRoots {
    QString rtx, stage;
};
RuntimeRoots runtimeRoots(const std::filesystem::path& pluginFolder);
// Why RTX can't load from `roots`, or nothing.
std::optional<QString> runtimeProblem(const RuntimeRoots& roots);
// The MDL library folders of an ovrtx package that exist (bin/library/mdl, as the ovrtx wheel
// has it, or library/mdl): what the Material Editor searches besides its own folders
// (docs/done/MATERIAL_EDITOR.md §3.5, milestone B). Read from the user's install, not shipped.
QStringList runtimeMdlFolders(const RuntimeRoots& roots);
}  // namespace usdcc::rtx
