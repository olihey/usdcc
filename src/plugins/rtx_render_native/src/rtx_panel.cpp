#include "usdcc/plugin/plugin.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QCloseEvent>
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QPointer>
#include <QProgressDialog>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QThreadPool>
#include <QTimer>
#include <algorithm>
#include <limits>
#include <utility>

#include "rtx_panel.h"
#include "rtx_final.h"
#include "navigation.h"
#include "stage_bridge.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/core/settings.h"
#include "usdcc/core/worker.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/scene_bounds.h"
#include "usdcc/usd/stage_manager.h"
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>

namespace usdcc::rtx {
namespace {
struct Roots {
    QString rtx, stage;
};
class RtxRenderPanel;
std::vector<QPointer<RtxRenderPanel>> panels;
Roots roots(const std::filesystem::path& folder) {
    QFile file(usdcc::core::toQString(folder / "runtime.json"));
    QJsonObject config;
    if (file.open(QIODevice::ReadOnly)) config = QJsonDocument::fromJson(file.readAll()).object();
    Roots result{qEnvironmentVariable("USDCC_RTX_OVRTX_ROOT"), qEnvironmentVariable("USDCC_RTX_OVSTAGE_ROOT")};
    if (result.rtx.isEmpty()) result.rtx = config.value("ovrtx").toString();
    if (result.stage.isEmpty()) result.stage = config.value("ovstage").toString();
    if (result.rtx.isEmpty()) result.rtx = QDir::toNativeSeparators(usdcc::core::toQString(folder / "runtime/ovrtx"));
    if (result.stage.isEmpty()) result.stage = QDir::toNativeSeparators(usdcc::core::toQString(folder / "runtime/ovstage"));
    return result;
}
// The panel's own Render Settings keys; light matching shares final renders' attributes.
constexpr const char* kModeKey = "rtx:mode";
constexpr const char* kFramesKey = "rtx:frames";
constexpr const char* kSamplesKey = "rtx:samples";
constexpr const char* kTonemapKey = "rtx:tonemap";

class RtxRenderPanel final : public usdcc::usd::RenderViewPanel {
public:
    RtxRenderPanel(usdcc::plugin::Host& host, usdcc::usd::StageRefPtr stage, const QString& title, QWidget* parent, EngineFactory engineFactory, PresentationFactory presentationFactory)
        : RenderViewPanel(host.stageManager, std::move(stage), title, parent), m_host(host), m_engineFactory(std::move(engineFactory)), m_presentationFactory(std::move(presentationFactory)) {
        setRendererName("RTX");
        setUndoManager(host.undoManager);
        m_window = m_presentationFactory();
        auto* container = m_window->widget();
        container->setObjectName("nativeRtxSurface");
        container->setFocusPolicy(Qt::StrongFocus);
        setPresentationWidget(container);
        // The mode, as Render Settings' Mode has it (kModeKey); not shown. Setting it sets that.
        m_mode = new QComboBox(this);
        m_mode->hide();
        m_mode->setObjectName("nativeRtxMode");
        m_mode->addItems({"Real-Time", "Path Tracing", "Minimal"});
        auto& settings = usdcc::core::Settings::instance();
        setEditDelay(settings.get<int>("RtxRender/editDelay", 30));
        connect(m_mode, &QComboBox::currentTextChanged, this, [this](const QString& text) {
            setSetting(PXR_NS::TfToken(kModeKey), PXR_NS::VtValue(text.toStdString()));
        });
        if (auto* inputWindow = m_window->window()) {
            m_input = new NavigationInput(inputWindow, this);
            m_input->imageSize = [this] { return m_lastFrame ? m_lastFrame->size() : renderSize(); };
            m_input->begin = [this](bool orbit) { prepareNavigation(); if (orbit) m_navigation.beginOrbit(); };
            m_input->orbit = [this](QPointF delta) { m_navigation.orbit(delta); publishNavigation(); };
            m_input->pan = [this](QPointF delta) { m_navigation.pan(delta); publishNavigation(); };
            m_input->zoom = [this](double steps) { m_navigation.zoom(steps); publishNavigation(); };
            m_input->fit = [this] { frameScene(); };
            m_input->reset = [this] { m_navigation.reset(); publishNavigation(); };
        }
        m_selectionTimer.setSingleShot(true);
        m_selectionTimer.setInterval(kCameraIntervalMs);
        connect(&m_selectionTimer, &QTimer::timeout, this, [this] { refreshSelection(); });
        m_selectionConnection = m_host.stageManager->selectionChanged.connect(
            [this](const auto& changedStage, const auto&) { if (changedStage == currentStage()) refreshSelection(); });
        bindSelection();
        // The budgets, the mode and light matching are Render Settings' defaults: RenderViewPanel
        // asks settingsSchema() again when Settings change, and settingsChanged() reloads.
        m_settings = settings.changed.connect([this](const std::string& key) {
            if (key == "RtxRender/editDelay") setEditDelay(usdcc::core::Settings::instance().get<int>(key, 30));
        });
        m_window->presented = [this](QSize size, const QString& error) {
            if (!error.isEmpty()) {
                fail(error);
                return;
            }
            showPresentedFrame(size);
            m_lastFrame = m_window->currentFrame();
            setProperty("nativeRtxImageSize", size);
            readBack();
        };
        // A broadcast of this view (docs/done/VIEWPORT_BROADCAST.md §11.10): the frame shown now
        // at once, then each one presented, while it watches.
        connect(this, &RenderViewPanel::imageReadersChanged, this, [this] { readBack(); });
        m_readBackPace.setSingleShot(true);
        connect(&m_readBackPace, &QTimer::timeout, this, [this] { readBack(); });
        // The view transform for HdrColor: the panel's view or Settings', as a LUT.
        connect(this, &RenderViewPanel::colorTransformChanged, this, [this] { sendLut(); });
        sendLut();
        m_poll.setInterval(30);
        connect(&m_poll, &QTimer::timeout, this, [this] { poll(); });
        setProperty("nativeRtxImageSize", QSize());
        setProperty("nativeRtxFrameSerial", qulonglong(0));
        finishSetup();
        showMode();
        setSettingsCategory("RTX");
        panels.push_back(this);
        m_host.log(usdcc::core::LogLevel::Info, "Native RTX registered; SDK and GPU loading deferred until Render");
    }
    ~RtxRenderPanel() override {
        std::erase_if(panels, [this](const auto& panel) { return !panel || panel == this; });
        closePanel();
    }
    void quiesce() {
        m_poll.stop();
        dropSnapshot();
        m_engine.reset();
        m_lastFrame.reset();
        m_window->releaseResources();
        setRendering(false);
        setState("Stopped");
        showPresentedFrame({});
        showMessage("Stopped — press Render to restart RTX.");
        setProperty("nativeRtxImageSize", QSize());
        m_dirty = true;
    }
    usdcc::ui::ViewPanel* duplicate(QWidget* parent) const override {
        auto* panel = new RtxRenderPanel(m_host, currentStage(), windowTitle(), parent, m_engineFactory, m_presentationFactory);
        panel->setSettingOverrides(settingOverrides());
        panel->setColorView(colorView());
        if (usesLocalCamera()) {
            panel->m_navigation = m_navigation;
            panel->publishNavigation();
        } else {
            auto* from = findChild<QComboBox*>("renderCamera");
            auto* to = panel->findChild<QComboBox*>("renderCamera");
            to->setCurrentIndex(std::max(0, to->findData(from->currentData())));
        }
        return panel;
    }

protected:
    // Fit to View and Reset Camera, after the app's Camera, Resolution and Update on Edits; Mode,
    // the budgets, light matching and Tonemap are Render Settings (settingsSchema()).
    void populateRendererOptions(QMenu* menu) override {
        QAction* fit = menu->addAction("Fit to View", this, [this] { frameScene(); });
        fit->setToolTip("Frame the whole scene in this RTX camera (F over the image)");
        QAction* reset = menu->addAction("Reset Camera", this, [this] { m_navigation.reset(); publishNavigation(); });
        reset->setToolTip("Reset this RTX camera (Home over the image)");
    }
    std::optional<QString> setupProblem() override { return runtimeProblem(runtimeRoots(m_host.folder)); }
    // docs/done/RTX_RENDER.md: the defaults are Settings > RTX's, which only new panels used to
    // read.
    std::vector<usdcc::render::RenderSettingField> settingsSchema() override {
        using Field = usdcc::render::RenderSettingField;
        auto& settings = usdcc::core::Settings::instance();
        const auto field = [](const char* key, const char* label, Field::Type type, PXR_NS::VtValue value) {
            Field made;
            made.attribute = key;
            made.rendererKey = PXR_NS::TfToken(key);
            made.label = label;
            made.type = type;
            made.defaultValue = std::move(value);
            return made;
        };
        std::vector<Field> fields;
        Field mode = field(kModeKey, "Mode", Field::Type::Choice,
                           PXR_NS::VtValue(settings.get<std::string>("RtxRender/mode", "Real-Time")));
        mode.choices = {"Real-Time", "Path Tracing", "Minimal"};
        if (std::find(mode.choices.begin(), mode.choices.end(), mode.defaultValue.Get<std::string>()) == mode.choices.end())
            mode.defaultValue = PXR_NS::VtValue(std::string("Real-Time"));
        mode.help = "Path Tracing refines toward its samples; the others render their frames";
        fields.push_back(mode);
        Field frames = field(kFramesKey, "Real-Time / Minimal frames", Field::Type::Int,
                             PXR_NS::VtValue(std::clamp(settings.get<int>("RtxRender/frameBudget", 128), 1, 4096)));
        frames.hasRange = true;
        frames.minimum = 1;
        frames.maximum = 4096;
        frames.help = "Frames rendered in Real-Time and Minimal before it stops";
        fields.push_back(frames);
        Field samples = field(kSamplesKey, "Path Tracing samples", Field::Type::Int,
                              PXR_NS::VtValue(std::clamp(settings.get<int>("RtxRender/sampleBudget", 128), 1, 4096)));
        samples.hasRange = true;
        samples.minimum = 1;
        samples.maximum = 4096;
        samples.help = "Samples per pixel Path Tracing refines toward";
        samples.role = usdcc::render::roles::samples;  // shared with other renderers (docs/done/FINAL_RENDER.md §2.2)
        fields.push_back(samples);
        Field match = field(kRtxMatchLightsAttribute, "Match Storm light intensities", Field::Type::Bool,
                            PXR_NS::VtValue(settings.get<bool>(kMatchStormLightsKey, true)));
        match.group = "Lighting";
        match.help = "The viewport's brightness: the camera gets unit exposure instead of ovrtx's default";
        fields.push_back(match);
        Field multiplier = field(kRtxLightMultiplierAttribute, "Intensity multiplier", Field::Type::Float,
                                 PXR_NS::VtValue(std::clamp(settings.get<double>(kLightMultiplierKey, 1.0),
                                                            kMinLightMultiplier, kMaxLightMultiplier)));
        multiplier.group = "Lighting";
        multiplier.hasRange = true;
        multiplier.minimum = kMinLightMultiplier;
        multiplier.maximum = kMaxLightMultiplier;
        multiplier.help = "While matching Storm: 2 is one stop brighter, 0.5 one stop darker";
        fields.push_back(multiplier);
        Field tonemap = field(kTonemapKey, "RTX Tonemap", Field::Type::Bool, PXR_NS::VtValue(false));
        tonemap.group = "Image";
        tonemap.help =
            "ovrtx's own tonemapped image (LdrColor), as Omniverse shows it, instead of the linear one "
            "through usdcc's view transform";
        fields.push_back(tonemap);
        return fields;
    }
    void settingsChanged(const SettingValues& values, const std::vector<PXR_NS::TfToken>& changed) override {
        showMode();
        RenderViewPanel::settingsChanged(values, changed);  // a new snapshot
    }
    void startRender() override {
        try {
            if (m_engine && m_engine->isClosed()) m_engine.reset();
            if (!m_engine) {
                const auto device = m_window->initialize();
                if (device.isEmpty()) {
                    fail(m_window->error());
                    return;
                }
                m_host.log(usdcc::core::LogLevel::Info, device.toStdString());
                auto runtime = roots(m_host.folder);
                m_engine = m_engineFactory(runtime.rtx, runtime.stage, m_window->bridge());
                m_engine->setSelection(m_selection);
                m_engine->setVisible(!isHidden());
                reload();
            } else if (m_dirty)
                reload();
            if (m_engine) m_engine->setActive(true);
            m_elapsed.start();
            m_lastStatus.clear();
            m_poll.start();
            setState("Starting RTX…");
        } catch (const std::exception& error) {
            fail(QString::fromUtf8(error.what()));
        }
    }
    void stopRender() override {
        if (m_engine) m_engine->setActive(false);
        setState("Stopped");
    }
    void reload() override {
        m_dirty = true;
        if (!m_engine || !currentStage()) return;
        try {
            const auto camera = currentCamera();
            // Flattened here, where the stage is edited; written out for ovrtx on a worker
            // (finishSnapshot()), the longer part for a large stage. Asking again drops it.
            SnapshotSource source =
                takeSnapshotSource(currentStage(), camera, renderSize(), mode(), lightMatch(), tonemap(), renderTime());
            m_orthographic = camera.orthographic;
            m_dirty = false;
            m_snapshotting = true;
            m_pendingTransforms.clear();
            m_pendingValues.clear();
            setState("Taking a snapshot of the scene…");
            struct Made {
                std::shared_ptr<Snapshot> snapshot;
                QString error;
            };
            usdcc::core::runOnWorker(
                this, {.category = "usdcc.rtx", .what = "Making the RTX snapshot", .ticket = m_snapshots.next()},
                [source = std::move(source)]() mutable {
                    Made made;
                    try {
                        made.snapshot = finishSnapshot(std::move(source));
                    } catch (const std::exception& error) {
                        made.error = QString::fromUtf8(error.what());
                    }
                    return made;
                },
                [this](std::optional<Made> made) {
                    m_snapshotting = false;
                    if (!made || !made->snapshot) {
                        fail(made ? made->error : QStringLiteral("Making the RTX snapshot failed"));
                        return;
                    }
                    adopt(std::move(made->snapshot));
                });
        } catch (const std::exception& error) {
            fail(QString::fromUtf8(error.what()));
        }
    }
    // A snapshot made: to the engine, with what changed since it was flattened.
    void adopt(std::shared_ptr<Snapshot> scene) {
        if (!m_engine) {
            m_dirty = true;
            return;
        }
        try {
            if (!scene->emission.skipped.empty())
                m_host.log(usdcc::core::LogLevel::Warning,
                           QStringLiteral("Matching Storm's lights: %1 emissive input(s) not scaled, as they feed "
                                          "something else too or come from a node it doesn't know, e.g. %2")
                               .arg(scene->emission.skipped.size())
                               .arg(QString::fromStdString(scene->emission.skipped.front().GetString()))
                               .toStdString());
            if (!scene->missingMdl.empty())
                m_host.log(usdcc::core::LogLevel::Warning,
                           QStringLiteral("MDL: %1 module(s) aren't in usdcc's MDL search folders (Settings > Materials > MDL), "
                                          "so RTX finds them only in its own library, e.g. %2")
                               .arg(scene->missingMdl.size())
                               .arg(QString::fromStdString(scene->missingMdl.front()))
                               .toStdString());
            const Camera view = scene->view;
            const QSize size = scene->size;
            m_engine->replace(std::move(scene), budget());
            // The camera moved, or transforms and values were edited, while it was being made.
            const Camera now = cameraValues(currentCamera());
            if (!(now == view) || renderSize() != size || !m_pendingTransforms.empty() || !m_pendingValues.empty())
                m_engine->update(now, renderSize(), m_pendingTransforms, m_pendingValues);
            m_pendingTransforms.clear();
            m_pendingValues.clear();
            m_engine->setActive(isRendering());
            m_lastStatus.clear();
            m_elapsed.restart();
            setState(isRendering() ? "Loading the scene…" : "Stopped — changes queued");
        } catch (const std::exception& error) {
            fail(QString::fromUtf8(error.what()));
        }
    }
    void cameraChanged(const usdcc::usd::RenderCamera& camera) override {
        if (!m_engine) {
            m_dirty = true;
            return;
        }
        if (camera.orthographic != m_orthographic) {
            reload();
            return;
        }
        m_engine->update(cameraValues(camera), renderSize());
        m_elapsed.restart();
    }
    void sizeChanged(const QSize&) override { cameraChanged(currentCamera()); }
    void stageEdited(const usdcc::usd::StageChanges& changes) override {
        if (!m_engine) {
            m_dirty = true;
            return;
        }
        auto edits = liveEdits(currentStage(), changes, renderTime());
        if (!edits || currentCamera().orthographic != m_orthographic) {
            reload();
            return;
        }
        if (m_snapshotting) {
            // The snapshot being made was flattened before this edit: given again once it's there.
            for (const auto& [path, matrix] : edits->transforms) m_pendingTransforms[path] = matrix;
            for (const auto& [key, value] : edits->values) m_pendingValues[key] = value;
        }
        m_engine->update(cameraValues(currentCamera()), renderSize(), edits->transforms, edits->values);
        m_elapsed.restart();
    }
    void onStageChanged(const usdcc::usd::StageRefPtr& stage) override {
        dropSnapshot();
        if (m_engine) {
            m_engine->close();
            m_engine.reset();
        }
        m_window->clear();
        m_lastFrame.reset();
        showPresentedFrame({});
        setProperty("nativeRtxImageSize", QSize());
        m_dirty = true;
        bindSelection();
        RenderViewPanel::onStageChanged(stage);
        if (stage && isRendering()) startRender();
    }
    void closing() override {
        dropSnapshot();
        m_selectionTimer.stop();
        m_selectionConnection = {};
        m_selectionStageConnection = {};
        delete std::exchange(m_input, nullptr);
        m_poll.stop();
        if (m_engine) m_engine->close();
        m_engine.reset();
        m_lastFrame.reset();
        m_window->presented = {};
        m_window->close();
        m_settings = {};
    }
    // The frame presented last, read back for the view's image readers: copied from the GPU
    // and made display colors on a worker thread, never the UI's; one at a time, the newest
    // frame next, at most kReadBackFps a second; only while someone reads.
    void readBack() {
        if (imageReaders() == 0 || !m_lastFrame) return;
        if (m_reading) {
            m_readAgain = true;
            return;
        }
        const qint64 wait = m_readBackClock.isValid() ? 1000 / kReadBackFps - m_readBackClock.elapsed() : 0;
        if (wait > 0) {
            if (!m_readBackPace.isActive()) m_readBackPace.start(int(wait));
            return;
        }
        // A pace timer still pending (this read came from a frame presented once the wait
        // was over, before the timer fired) would read the same frame a second time.
        m_readBackPace.stop();
        m_reading = true;
        m_readBackClock.restart();
        // Holding the frame keeps the bridge from writing the next one into it meanwhile.
        const std::shared_ptr<GpuFrame> frame = m_lastFrame;
        const std::shared_ptr<const usdcc::usd::ImageTransform> transform =
            usdcc::usd::ColorManagement::instance().imageTransform(colorView());
        QPointer<RtxRenderPanel> self(this);
        QThreadPool::globalInstance()->start([self, frame, transform] {
            QImage image;
            QString error;
            try {
                image = frame->readDisplay(transform);
            } catch (const std::exception& e) {
                error = QString::fromUtf8(e.what());
            }
            QMetaObject::invokeMethod(
                qApp, [self, image, error] {
                    if (self) self->readBackDone(image, error);
                },
                Qt::QueuedConnection);
        });
    }
    void readBackDone(const QImage& image, const QString& error) {
        m_reading = false;
        if (!error.isEmpty()) {
            if (!m_readBackWarned) m_host.log(usdcc::core::LogLevel::Warning, "RTX read-back for a broadcast failed: " + error.toStdString());
            m_readBackWarned = true;
        } else if (!image.isNull() && imageReaders() > 0 && m_lastFrame) {
            showReadBackImage(image);
        }
        if (std::exchange(m_readAgain, false)) readBack();
    }
    void saveRenderedImage(const QString& path) override {
        if (m_engine && m_lastFrame) {
            m_lastFrame->saveTransform = usdcc::usd::ColorManagement::instance().imageTransform(colorView());
            m_engine->save(path, m_lastFrame);
            setState("Saving Image…");
            m_poll.start();
        }
    }
    void hideEvent(QHideEvent* event) override {
        if (m_engine) m_engine->setVisible(false);
        RenderViewPanel::hideEvent(event);
    }
    void showEvent(QShowEvent* event) override {
        RenderViewPanel::showEvent(event);
        refreshSelection();
        if (m_engine) m_engine->setVisible(true);
    }

private:
    double cameraAspect() const {
        const auto size = renderSize();
        return double(size.width()) / std::max(1, size.height());
    }
    // The local camera orbits about the stage's up axis, as the viewport's does.
    bool stageIsZUp() const {
        return currentStage() && PXR_NS::UsdGeomGetStageUpAxis(currentStage()->usdStage()) == PXR_NS::UsdGeomTokens->z;
    }
    void prepareNavigation() {
        m_navigation.setZUp(stageIsZUp());
        if (!usesLocalCamera())
            m_navigation.seed(currentCamera(), currentStage() ? usdcc::usd::sceneBounds(currentStage()->usdStage(), {})
                                                              : std::nullopt);
        m_navigation.setAspect(cameraAspect());
    }
    void publishNavigation() {
        m_navigation.setZUp(stageIsZUp());
        setLocalCamera(m_navigation.camera(cameraAspect()));
    }
    void frameScene() {
        if (!currentStage()) return;
        const auto bounds = usdcc::usd::sceneBounds(currentStage()->usdStage(), {});
        if (!bounds) {
            setState("The scene has no visible geometry to frame");
            return;
        }
        prepareNavigation();
        m_navigation.frame(*bounds);
        publishNavigation();
    }
    void refreshSelection() {
        m_selection = selectionGeometry(currentStage(), m_host.stageManager->selectedPaths(currentStage()));
        if (m_engine) m_engine->setSelection(m_selection);
    }
    void bindSelection() {
        m_selectionTimer.stop();
        m_selectionStageConnection = {};
        if (currentStage())
            m_selectionStageConnection = currentStage()->changed.connect([this](const auto& changes) {
                if (!changes.resyncedPaths.empty()) m_selectionTimer.start();
            });
        refreshSelection();
    }
    // Render Settings' value of `key`, as T.
    template <typename T>
    T setting(const char* key, T fallback) const {
        const SettingValues values = settingValues();
        const auto found = values.find(PXR_NS::TfToken(key));
        if (found == values.end()) return fallback;
        const PXR_NS::VtValue cast = PXR_NS::VtValue::Cast<T>(found->second);
        return cast.IsHolding<T>() ? cast.UncheckedGet<T>() : fallback;
    }
    Mode mode() const {
        const std::string text = setting<std::string>(kModeKey, "Real-Time");
        return text == "Path Tracing" ? Mode::PathTracing : text == "Minimal" ? Mode::Minimal
                                                                              : Mode::RealTime;
    }
    int budget() const {
        return std::clamp(setting<int>(mode() == Mode::PathTracing ? kSamplesKey : kFramesKey, 128), 1, 4096);
    }
    LightMatch lightMatch() const {
        return {.on = setting<bool>(kRtxMatchLightsAttribute, true),
                .multiplier = std::clamp(setting<double>(kRtxLightMultiplierAttribute, 1.0), kMinLightMultiplier,
                                         kMaxLightMultiplier)};
    }
    bool tonemap() const { return setting<bool>(kTonemapKey, false); }
    // The hidden Mode box, as the setting has it.
    void showMode() {
        const QSignalBlocker block(m_mode);
        m_mode->setCurrentText(QString::fromStdString(setting<std::string>(kModeKey, "Real-Time")));
    }
    void sendLut() {
        m_window->setLut(usdcc::usd::ColorManagement::instance().bakeLut(kRtxLutSize, colorView()));
    }
    // A snapshot being made is no longer wanted.
    void dropSnapshot() {
        m_snapshots.drop();
        m_snapshotting = false;
        m_pendingTransforms.clear();
        m_pendingValues.clear();
    }
    void fail(const QString& error) {
        m_dirty = true;
        if (m_engine) m_engine->setActive(false);
        reportError(error, true);
        m_host.log(usdcc::core::LogLevel::Error, error.toStdString());
    }
    void poll() {
        if (!m_engine) return;
        auto update = m_engine->poll();
        if (update.reloadNeeded) {
            m_host.log(usdcc::core::LogLevel::Warning,
                       "An in-place RTX update failed; replacing the scene from a fresh snapshot");
            reload();
            return;
        }
        if (!update.error.isEmpty()) {
            fail(update.error);
            return;
        }
        if (!update.saveError.isEmpty()) {
            reportError(update.saveError, false);
            m_host.log(usdcc::core::LogLevel::Error, update.saveError.toStdString());
            return;
        }
        if (!update.saved.isEmpty()) {
            setState("Saved " + update.saved);
            return;
        }
        if (update.frame) {
            setProperty("nativeRtxFrameSerial", ++m_frameSerial);
            showMessage({});
            m_window->setFrame(std::move(update.frame));
        }
        if (!update.status.isEmpty() && isRendering()) {
            const bool changed = update.status != m_lastStatus;
            if (changed) {
                m_lastStatus = update.status;
                m_elapsed.restart();
            }
            if (changed || !update.done) setState(update.status);
            if (!update.done && m_elapsed.isValid() && m_elapsed.elapsed() >= 10000 && update.status != m_slowPhase) {
                m_slowPhase = update.status;
                m_host.log(usdcc::core::LogLevel::Warning,
                           (update.status + ": still pending in the native SDK").toStdString());
            }
        }
    }
    usdcc::plugin::Host& m_host;
    std::unique_ptr<Presentation> m_window;
    EngineFactory m_engineFactory;
    PresentationFactory m_presentationFactory;
    QComboBox* m_mode{};
    QTimer m_poll;
    QElapsedTimer m_elapsed;
    QString m_slowPhase, m_lastStatus;
    bool m_dirty = true, m_orthographic = false;
    qulonglong m_frameSerial = 0;
    std::unique_ptr<Engine> m_engine;
    // The snapshot being made on a worker (reload()), and what was edited meanwhile.
    usdcc::core::Latest m_snapshots;
    bool m_snapshotting = false;
    std::map<QString, std::array<double, 16>> m_pendingTransforms;
    AttributeEdits m_pendingValues;
    NavigationCamera m_navigation;
    NavigationInput* m_input{};
    QStringList m_selection;
    QTimer m_selectionTimer;
    usdcc::core::Signal<usdcc::usd::StageRefPtr, std::vector<PXR_NS::SdfPath>>::Connection m_selectionConnection;
    usdcc::core::Signal<const usdcc::usd::StageChanges&>::Connection m_selectionStageConnection;
    std::shared_ptr<GpuFrame> m_lastFrame;
    usdcc::core::Signal<const std::string&>::Connection m_settings;
    // Read-back for a broadcast (readBack()).
    static constexpr int kReadBackFps = 30;
    bool m_reading = false, m_readAgain = false, m_readBackWarned = false;
    QElapsedTimer m_readBackClock;
    QTimer m_readBackPace;
};
} // namespace
void defineRtxSettings() {
    using namespace usdcc::core;
    auto& settings = Settings::instance();
    auto stored = usdcc::ui::appSettings();
    bool valid = false;
    const int oldBudget = stored.value("RtxRender/maxFrames", 128).toInt(&valid);
    const int legacy = valid ? std::clamp(oldBudget, 1, 4096) : 128;
    // Seed persisted new keys once, preserving existing choices on later runs.
    for (const auto* key : {"RtxRender/frameBudget", "RtxRender/sampleBudget"})
        if (!stored.contains(key)) {
            stored.setValue(key, legacy);
            // A panel test or reactivation may have already defined these keys.
            // Keep the registry consistent with the newly migrated backend value.
            settings.setValue(key, legacy);
        }
    settings.define({.key = "RtxRender/mode",
                     .category = "RTX",
                     .group = "Rendering",
                     .label = "Mode",
                     .description = "The mode of RTX Render panels that leave Mode at its default (options > Render Settings).",
                     .type = SettingType::Choice,
                     .defaultValue = std::string("Real-Time"),
                     .choices = {"Real-Time", "Path Tracing", "Minimal"}});
    settings.define({.key = "RtxRender/frameBudget",
                     .category = "RTX",
                     .group = "Rendering",
                     .label = "Real-Time / Minimal frames",
                     .type = SettingType::Int,
                     .defaultValue = 128,
                     .minimum = 1,
                     .maximum = 4096});
    settings.define({.key = "RtxRender/sampleBudget",
                     .category = "RTX",
                     .group = "Rendering",
                     .label = "Path Tracing samples",
                     .type = SettingType::Int,
                     .defaultValue = 128,
                     .minimum = 1,
                     .maximum = 4096});
    settings.define({.key = "RtxRender/editDelay",
                     .category = "RTX",
                     .group = "Rendering",
                     .label = "Update after edits (ms)",
                     .type = SettingType::Int,
                     .defaultValue = 30,
                     .minimum = 0,
                     .maximum = 10000});
    settings.define({.key = kMatchStormLightsKey,
                     .category = "RTX",
                     .group = "Lighting",
                     .label = "Match Storm light intensities",
                     .description = "Render at the viewport's brightness: the RTX camera gets unit exposure "
                                    "(f/1, 1 s, ISO 100) instead of ovrtx's default, which is about 1/1134 as "
                                    "bright. Lights aren't changed. Off suits scenes lit for Omniverse.",
                     .type = SettingType::Bool,
                     .defaultValue = true});
    settings.define({.key = kLightMultiplierKey,
                     .category = "RTX",
                     .group = "Lighting",
                     .label = "Intensity multiplier",
                     .description = "While matching Storm: 1 is the viewport's brightness, 2 one stop brighter, "
                                    "0.5 one stop darker.",
                     .type = SettingType::Float,
                     .defaultValue = 1.0,
                     .minimum = kMinLightMultiplier,
                     .maximum = kMaxLightMultiplier});
}
usdcc::usd::RenderViewPanel* createRtxPanel(usdcc::plugin::Host& host, usdcc::usd::StageRefPtr stage,
                                            const QString& title, QWidget* parent, EngineFactory engine, PresentationFactory presentation) {
    return new RtxRenderPanel(host, std::move(stage), title, parent, std::move(engine), std::move(presentation));
}
void quiesceRtxPanels() {
    for (auto& panel : panels)
        if (panel) panel->quiesce();
}
RuntimeRoots runtimeRoots(const std::filesystem::path& pluginFolder) {
    const Roots found = roots(pluginFolder);
    return {found.rtx, found.stage};
}
QStringList runtimeMdlFolders(const RuntimeRoots& runtime) {
    QStringList folders;
    if (runtime.rtx.isEmpty()) return folders;
    for (const char* relative : {"bin/library/mdl", "library/mdl"}) {
        const QString folder = QDir(runtime.rtx).filePath(QString::fromLatin1(relative));
        if (QFileInfo(folder).isDir()) folders << QDir::cleanPath(folder);
    }
    return folders;
}
std::optional<QString> runtimeProblem(const RuntimeRoots& runtime) {
    for (auto& [name, root] : {std::pair{QString("ovrtx"), runtime.rtx}, std::pair{QString("ovstage"), runtime.stage}})
        if (!QFile::exists(root + "/bin/" + name + "-dynamic.dll"))
            return QStringLiteral("Native RTX runtime missing: %1. Set %2 in runtime.json or USDCC_RTX_%3_ROOT.")
                .arg(root, name, name.toUpper());
    return std::nullopt;
}
} // namespace usdcc::rtx
