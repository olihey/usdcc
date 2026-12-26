// The real panel controller with injected engine/presentation. No CUDA/Vulkan,
// vendor headers, runtime, Python RTX package, or GPU is needed.
#include "rtx_panel.h"
#include "runtime_identity.h"
#include "test_harness.h"
#include "test_settings.h"
#include "usdcc/core/settings.h"
#include "usdcc/usd/stage_manager.h"
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/cube.h>
#include <pxr/usd/usdLux/sphereLight.h>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QDir>
#include <QLabel>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <utility>

namespace {
using namespace usdcc::rtx;
struct Frame : GpuFrame {
    QSize size() const override { return {64, 36}; }
    bool copied() const override { return true; }
    void save(const QString&) const override {}
};
struct EngineState {
    Schedule schedule;
    EngineUpdate output;
    int replacements = 0, updates = 0;
};
class FakeEngine final : public Engine {
public:
    explicit FakeEngine(std::shared_ptr<EngineState> value) : state(std::move(value)) {}
    ~FakeEngine() override { close(); }
    uint64_t replace(std::shared_ptr<Snapshot> scene, int budget) override {
        ++state->replacements;
        state->schedule.replace(std::move(scene), budget);
        return generation();
    }
    void update(Camera camera, QSize size, const std::map<QString, std::array<double, 16>>& transforms,
                const AttributeEdits& values) override {
        ++state->updates;
        state->schedule.desired.camera = camera;
        state->schedule.desired.size = size;
        for (const auto& [path, matrix] : transforms) state->schedule.desired.transforms[path] = matrix;
        for (const auto& [key, value] : values) state->schedule.desired.values[key] = value;
    }
    void setSelection(QStringList paths) override { state->schedule.desired.selection = std::move(paths); }
    void setActive(bool value) override { state->schedule.active = value; }
    void setVisible(bool value) override { state->schedule.visible = value; }
    void save(QString file, std::shared_ptr<GpuFrame>) override { state->output.saved = file; }
    EngineUpdate poll() override { return std::exchange(state->output, {}); }
    uint64_t generation() const override { return state->schedule.desired.generation; }
    void close() override {
        state->schedule.closed = true;
        state->schedule.active = false;
    }
    bool isClosed() const override { return state->schedule.closed; }

private:
    std::shared_ptr<EngineState> state;
};
struct SurfaceState {
    int initialized = 0, frames = 0;
    bool closed = false;
};
class FakePresentation final : public Presentation {
public:
    explicit FakePresentation(std::shared_ptr<SurfaceState> value) : state(std::move(value)), content(new QWidget) {}
    QWidget* widget() override { return content; }
    QWindow* window() override { return nullptr; }
    QString initialize() override {
        ++state->initialized;
        return "Test presentation";
    }
    QString error() const override { return {}; }
    std::shared_ptr<GpuBridge> bridge() const override { return {}; }
    void setFrame(std::shared_ptr<GpuFrame> value) override {
        frame = std::move(value);
        ++state->frames;
        if (presented) presented(frame->size(), {});
    }
    std::shared_ptr<GpuFrame> currentFrame() const override { return frame; }
    void clear() override { frame.reset(); }
    void releaseResources() override { clear(); }
    void close() override {
        clear();
        state->closed = true;
        presented = {};
    }

private:
    std::shared_ptr<SurfaceState> state;
    QWidget* content; // owned by the actual RenderViewPanel
    std::shared_ptr<GpuFrame> frame;
};
// For what a timer of the panel does next: a slow machine's may be late, so not a fixed time.
template <typename Done>
void waitFor(Done done) { (void)QTest::qWaitFor(done, 10000); }
void file(const QString& path) {
    QFile f(path);
    CHECK(f.open(QIODevice::WriteOnly), "fake runtime locator file");
}
}  // namespace

USDCC_TEST(rtx_native_runtime_identity) {
    QTemporaryDir dir;
    QDir().mkpath(dir.path() + "/bin");
    const QByteArray payload("test loader");
    const auto hash = QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex();
    usdcc::rtx::RuntimePin pin{"ovrtx", "test-build", hash.constData()};
    CHECK(usdcc::rtx::runtimeProblem(dir.path(), pin).contains("metadata missing"), "missing runtime metadata is actionable");
    QFile metadata(dir.filePath("ovrtx-build-info.json"));
    CHECK(metadata.open(QIODevice::WriteOnly), "fake runtime metadata");
    metadata.write(QJsonDocument(QJsonObject{{"build_string", "wrong"}}).toJson());
    metadata.close();
    CHECK(usdcc::rtx::runtimeProblem(dir.path(), pin).contains("requires ovrtx build"), "same API version is insufficient when builds differ");
    CHECK(metadata.open(QIODevice::WriteOnly | QIODevice::Truncate), "fake runtime metadata");
    metadata.write(QJsonDocument(QJsonObject{{"build_string", "test-build"}}).toJson());
    metadata.close();
    QFile loader(dir.filePath("bin/ovrtx-dynamic.dll"));
    CHECK(loader.open(QIODevice::WriteOnly), "fake runtime loader");
    loader.write(payload);
    loader.close();
    CHECK(usdcc::rtx::runtimeProblem(dir.path(), pin).isEmpty(), "matching runtime metadata and loader hash pass without loading a DLL");
    CHECK(loader.open(QIODevice::WriteOnly | QIODevice::Truncate), "fake runtime loader");
    loader.write("modified");
    loader.close();
    CHECK(usdcc::rtx::runtimeProblem(dir.path(), pin).contains("does not match"), "a mismatched loader is refused before vendor code runs");
}

// The runtime's own MDL library, which the Material Editor searches too
// (docs/done/MATERIAL_EDITOR.md §3.5, milestone B): only the folders that are there.
USDCC_TEST(rtx_native_runtime_mdl_folders) {
    QTemporaryDir dir;
    CHECK(usdcc::rtx::runtimeMdlFolders({dir.path(), QString()}).isEmpty(), "none in a package without them");
    CHECK(usdcc::rtx::runtimeMdlFolders({QString(), QString()}).isEmpty(), "nor without a package");
    QDir().mkpath(dir.path() + "/bin/library/mdl");
    const QStringList folders = usdcc::rtx::runtimeMdlFolders({dir.path(), QString()});
    CHECK(folders == QStringList{QDir::cleanPath(dir.path() + "/bin/library/mdl")}, "bin/library/mdl: %s", qPrintable(folders.join(", ")));
}

USDCC_TEST(rtx_native_panel_controller_without_sdk) {
    const auto oldRtx = qgetenv("USDCC_RTX_OVRTX_ROOT"), oldStage = qgetenv("USDCC_RTX_OVSTAGE_ROOT");
    qunsetenv("USDCC_RTX_OVRTX_ROOT");
    qunsetenv("USDCC_RTX_OVSTAGE_ROOT");
    const auto restore = qScopeGuard([&] {
        if (oldRtx.isNull())
            qunsetenv("USDCC_RTX_OVRTX_ROOT");
        else
            qputenv("USDCC_RTX_OVRTX_ROOT", oldRtx);
        if (oldStage.isNull())
            qunsetenv("USDCC_RTX_OVSTAGE_ROOT");
        else
            qputenv("USDCC_RTX_OVSTAGE_ROOT", oldStage);
    });
    TestSettings settings;
    usdcc::rtx::defineRtxSettings();
    QTemporaryDir folder;
    QDir().mkpath(folder.path() + "/runtime/ovrtx/bin");
    QDir().mkpath(folder.path() + "/runtime/ovstage/bin");
    file(folder.path() + "/runtime/ovrtx/bin/ovrtx-dynamic.dll");
    file(folder.path() + "/runtime/ovstage/bin/ovstage-dynamic.dll");
    usdcc::usd::StageManager stages;
    auto stage = stages.createStage();
    PXR_NS::UsdGeomCube::Define(stage->usdStage(), PXR_NS::SdfPath("/Group/Cube"));
    stages.setSelectedPaths(stage, {PXR_NS::SdfPath("/Group")});
    usdcc::plugin::Host host;
    host.folder = std::filesystem::path(folder.path().toStdWString());
    host.stageManager = &stages;
    std::vector<std::shared_ptr<EngineState>> engines;
    auto surface = std::make_shared<SurfaceState>();
    EngineFactory factory = [&](QString, QString, std::shared_ptr<GpuBridge>) {
        auto state = std::make_shared<EngineState>();
        engines.push_back(state);
        return std::make_unique<FakeEngine>(state);
    };
    std::unique_ptr<usdcc::usd::RenderViewPanel> panel(createRtxPanel(host, stage, "RTX controller", nullptr,
                                                                      factory, [surface] { return std::make_unique<FakePresentation>(surface); }));
    panel->resize(600, 400);
    panel->show();
    QTest::qWait(180);
    CHECK(engines.empty() && surface->initialized == 0, "panel creation never initializes an engine or GPU");
    auto* render = panel->findChild<QToolButton*>("renderButton");
    render->click();
    waitFor([&] { return engines.size() == 1 && engines.back()->schedule.active && surface->initialized == 1; });
    CHECK(engines.size() == 1 && surface->initialized == 1, "Render creates the injected engine once");
    auto first = engines.back();
    // The snapshot is written out on a worker, and comes a moment later.
    waitFor([&] { return first->replacements == 1; });
    CHECK(first->schedule.active && first->schedule.desired.selection == QStringList({"/Group/Cube"}),
          "initial stage selection is expanded before rendering");
    CHECK(first->schedule.desired.snapshot && QFile::exists(first->schedule.desired.snapshot->file),
          "the real controller gives the engine an owned snapshot");
    auto& registry = usdcc::core::Settings::instance();
    CHECK(registry.get<bool>(kMatchStormLightsKey, false) && registry.get<double>(kLightMultiplierKey) == 1.0,
          "Match Storm light intensities is on by default, with multiplier 1");
    const LightMatch matched{.on = true, .multiplier = 1.0};
    CHECK(first->schedule.desired.snapshot && first->schedule.desired.snapshot->light == matched,
          "a default snapshot matches Storm");
    const int beforeLight = first->replacements;
    registry.setValue(kMatchStormLightsKey, false);
    waitFor([&] { return first->replacements == beforeLight + 1; });
    CHECK(first->replacements == beforeLight + 1 && !first->schedule.desired.snapshot->light.on,
          "turning light matching off reloads the snapshot without it");
    // Two reloads in a row: the second's snapshot is the one used, the first's maybe not at all.
    registry.setValue(kMatchStormLightsKey, true);
    registry.setValue(kLightMultiplierKey, 2.0);
    waitFor([&] {
        return first->schedule.desired.snapshot->light.on && first->schedule.desired.snapshot->light.multiplier == 2.0;
    });
    QTest::qWait(100);  // for a late one, which mustn't come
    CHECK(first->replacements > beforeLight + 1 && first->replacements <= beforeLight + 3 &&
              first->schedule.desired.snapshot->light.on && first->schedule.desired.snapshot->light.multiplier == 2.0,
          "turning it on again and changing the multiplier reload the snapshot with them");
    CHECK(!registry.setValue(kLightMultiplierKey, 5000.0) && registry.get<double>(kLightMultiplierKey) == 2.0,
          "a multiplier out of range is refused");
    registry.reset(kLightMultiplierKey);
    panel->findChild<QCheckBox*>("renderLive")->setChecked(false);
    stages.setSelectedPaths(stage, {});
    CHECK(first->schedule.desired.selection.isEmpty(), "selection follows the app with Update on Edits off");
    render->click();
    stages.setSelectedPaths(stage, {PXR_NS::SdfPath("/Group/Cube")});
    CHECK(!first->schedule.active && !first->schedule.desired.selection.isEmpty(), "Stop retains the newest desired selection");
    render->click();
    panel->hide();
    CHECK(first->schedule.active && !first->schedule.visible, "hiding suppresses submissions without losing Render state");
    panel->show();
    QTest::qWait(350); // drain the independent resize debounce first
    CHECK(first->schedule.visible, "show resumes the same engine");
    auto local = panel->currentCamera();
    local.cameraToWorld.SetTranslateOnly(PXR_NS::GfVec3d(2, 3, 12));
    const int updates = first->updates;
    panel->setLocalCamera(local);
    panel->setLocalCamera(local);
    waitFor([&] { return first->updates > updates; });
    QTest::qWait(80); // for a second one, which mustn't come
    CHECK(first->updates == updates + 1, "the controller coalesces camera moves before submitting them");
    const int replacements0 = first->replacements;
    first->output.frame = std::make_shared<Frame>();
    first->output.status = "Done";
    first->output.done = true;
    waitFor([&] { return surface->frames == 1 && panel->property("nativeRtxImageSize").toSize().isValid(); });
    CHECK(surface->frames == 1 && panel->property("nativeRtxImageSize").toSize() == QSize(64, 36),
          "completed engine output reaches the presentation and shared controls");
    first->output.saveError = "disk full";
    waitFor([&] { return first->output.saveError.isEmpty(); });
    CHECK(render->isChecked(), "a Save Image failure does not stop rendering");
    // A light's intensity edited: given to the engine as it is, without a new snapshot.
    {
        panel->findChild<QCheckBox*>("renderLive")->setChecked(true);
        auto lightPrim = PXR_NS::UsdLuxSphereLight::Define(stage->usdStage(), PXR_NS::SdfPath("/Light"));
        lightPrim.CreateIntensityAttr().Set(1.0f);
        waitFor([&] { return first->replacements > replacements0; });
        const int before = first->replacements;
        lightPrim.GetIntensityAttr().Set(5.0f);
        const std::pair<QString, QString> key{"/Light", "inputs:intensity"};
        waitFor([&] { return first->schedule.desired.values.contains(key); });
        QTest::qWait(100);
        CHECK(first->schedule.desired.values.contains(key) && first->replacements == before,
              "a light's value edit goes to the engine without a new snapshot");
    }
    const int replacements = first->replacements;
    first->output.reloadNeeded = true;
    waitFor([&] { return first->replacements > replacements; });
    CHECK(first->replacements == replacements + 1, "a failed incremental update requests a fresh snapshot");
    auto other = stages.createStage();
    panel->setStage(other);
    waitFor([&] { return first->schedule.closed && engines.size() == 2; });
    CHECK(first->schedule.closed && engines.size() == 2, "switching stages closes the old client and creates a new one");
    CHECK(!panel->property("nativeRtxImageSize").toSize().isValid(), "stage switching clears the old displayed image");
    auto second = engines.back();
    second->output.error = "renderer unavailable";
    waitFor([&] { return !render->isChecked() && !second->schedule.active; });
    CHECK(!render->isChecked() && !second->schedule.active, "an engine failure stops the panel and reports it");
    panel.reset();
    CHECK(second->schedule.closed && surface->closed, "deletion closes the client and detaches presentation callbacks");
}

namespace {
// A frame that can be read back (docs/done/VIEWPORT_BROADCAST.md §11.10): a plain color, counted.
struct ReadFrame : Frame {
    ReadFrame(QColor value, std::shared_ptr<std::atomic<int>> counter, bool failing = false)
        : color(value), reads(std::move(counter)), fails(failing) {}
    QImage readDisplay(const std::shared_ptr<const usdcc::usd::ImageTransform>&) const override {
        ++*reads;
        if (fails) throw std::runtime_error("the GPU went away");
        QImage image(64, 36, QImage::Format_RGBA8888);
        image.fill(color);
        return image;
    }
    QColor color;
    std::shared_ptr<std::atomic<int>> reads;
    bool fails;
};
}  // namespace

// RTX presents on its own; a broadcast of its view reads its frames back (§11.10): only while
// someone reads, the frame shown when the reader comes, then the newest, paced; a failing
// read is survived, and nothing is read once the reader has gone.
USDCC_TEST(rtx_native_panel_read_back) {
    const auto oldRtx = qgetenv("USDCC_RTX_OVRTX_ROOT"), oldStage = qgetenv("USDCC_RTX_OVSTAGE_ROOT");
    qunsetenv("USDCC_RTX_OVRTX_ROOT");
    qunsetenv("USDCC_RTX_OVSTAGE_ROOT");
    const auto restore = qScopeGuard([&] {
        if (oldRtx.isNull())
            qunsetenv("USDCC_RTX_OVRTX_ROOT");
        else
            qputenv("USDCC_RTX_OVRTX_ROOT", oldRtx);
        if (oldStage.isNull())
            qunsetenv("USDCC_RTX_OVSTAGE_ROOT");
        else
            qputenv("USDCC_RTX_OVSTAGE_ROOT", oldStage);
    });
    TestSettings settings;
    usdcc::rtx::defineRtxSettings();
    QTemporaryDir folder;
    QDir().mkpath(folder.path() + "/runtime/ovrtx/bin");
    QDir().mkpath(folder.path() + "/runtime/ovstage/bin");
    file(folder.path() + "/runtime/ovrtx/bin/ovrtx-dynamic.dll");
    file(folder.path() + "/runtime/ovstage/bin/ovstage-dynamic.dll");
    usdcc::usd::StageManager stages;
    auto stage = stages.createStage();
    PXR_NS::UsdGeomCube::Define(stage->usdStage(), PXR_NS::SdfPath("/Cube"));
    usdcc::plugin::Host host;
    host.folder = std::filesystem::path(folder.path().toStdWString());
    host.stageManager = &stages;
    std::vector<std::shared_ptr<EngineState>> engines;
    auto surface = std::make_shared<SurfaceState>();
    EngineFactory factory = [&](QString, QString, std::shared_ptr<GpuBridge>) {
        auto state = std::make_shared<EngineState>();
        engines.push_back(state);
        return std::make_unique<FakeEngine>(state);
    };
    std::unique_ptr<usdcc::usd::RenderViewPanel> panel(createRtxPanel(host, stage, "RTX read-back", nullptr,
                                                                      factory, [surface] { return std::make_unique<FakePresentation>(surface); }));
    panel->resize(600, 400);
    panel->show();
    int shown = 0;
    QObject::connect(panel.get(), &usdcc::usd::RenderViewPanel::imageShown, panel.get(), [&shown] { ++shown; });
    panel->findChild<QToolButton*>("renderButton")->click();
    waitFor([&] { return engines.size() == 1 && engines.back()->schedule.active; });
    if (engines.empty()) return;
    auto engine = engines.back();
    auto reads = std::make_shared<std::atomic<int>>(0);
    const auto present = [&](QColor color, bool failing = false) {
        const int before = surface->frames;
        engine->output.frame = std::make_shared<ReadFrame>(color, reads, failing);
        waitFor([&] { return surface->frames > before; });
    };

    present(Qt::red);
    QTest::qWait(100);
    CHECK(*reads == 0 && shown == 0 && panel->currentImage().isNull(), "read back with nobody reading (%d reads)",
          int(*reads));

    panel->addImageReader();
    waitFor([&] { return shown == 1; });
    CHECK(*reads == 1 && shown == 1 && panel->currentImage().pixelColor(1, 1) == QColor(Qt::red),
          "a reader doesn't get the frame shown now (%d reads, %d shown)", int(*reads), shown);

    // Frames faster than the pace: not each one, but the newest last.
    for (const QColor color : {QColor(Qt::green), QColor(Qt::blue), QColor(Qt::yellow), QColor(Qt::cyan)}) present(color);
    waitFor([&] { return panel->currentImage().pixelColor(1, 1) == QColor(Qt::cyan); });
    CHECK(panel->currentImage().pixelColor(1, 1) == QColor(Qt::cyan), "the newest frame isn't read back last");
    CHECK(*reads <= 5, "every frame read back, beyond the pace (%d)", int(*reads));

    // A read that fails: logged, nothing shown, the next one fine.
    const int beforeFailing = shown;
    present(Qt::black, true);
    QTest::qWait(150);
    CHECK(shown == beforeFailing && panel->currentImage().pixelColor(1, 1) == QColor(Qt::cyan),
          "a failed read changed the picture");
    present(Qt::magenta);
    waitFor([&] { return panel->currentImage().pixelColor(1, 1) == QColor(Qt::magenta); });
    CHECK(panel->currentImage().pixelColor(1, 1) == QColor(Qt::magenta), "no read back after a failed one");

    panel->removeImageReader();
    QTest::qWait(100);
    const int readsAfter = *reads;
    present(Qt::white);
    QTest::qWait(150);
    CHECK(*reads == readsAfter, "read back after the reader left");
    panel.reset();
}
