// The render view panel (docs/done/RENDER_VIEW_PANEL.md) with a renderer written in C++:
// the image size from the Resolution choice and the panel's size, the camera from a
// camera prim, the camera list following the stage, edits after the delay (and not
// with Update on Edits off), errors, and closing once. The viewport's camera is
// checked in usdcc_python_tests (render_view_panel_python_test.cpp), which can make
// viewports. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/ui/options_menu_view.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/ui/view_panel_registry.h"
#include "usdcc/usd/render/render_settings_form.h"
#include "usdcc/usd/render/render_spec.h"
#include "usdcc/usd/render_camera.h"
#include "usdcc/usd/render_view_panel.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/usd/usd/stage.h>

#include <DockManager.h>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMainWindow>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QUndoStack>
#include <QToolButton>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using usdcc::usd::RenderCamera;
using usdcc::usd::RenderViewPanel;
using usdcc::usd::StageChanges;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;

namespace {
const char* kStage = R"(#usda 1.0
(
    upAxis = "Y"
)
def Cube "Box"
{
}
def Camera "Shot"
{
    float focalLength = 50
    float horizontalAperture = 36
    float verticalAperture = 24
    double3 xformOp:translate = (0, 1, 8)
    uniform token[] xformOpOrder = ["xformOp:translate"]
}
)";

// Records the hooks.
class TestRenderPanel : public RenderViewPanel {
public:
    TestRenderPanel(StageManager* stages, StageRefPtr stage, int* closings)
        : RenderViewPanel(stages, std::move(stage), QStringLiteral("Test Render")), m_closings(closings) {
        setRendererName(QStringLiteral("Test"));
        setEditDelay(20);
        finishSetup();
    }
    ~TestRenderPanel() override { closePanel(); }

    ViewPanel* duplicate(QWidget* /*parent*/ = nullptr) const override {
        return new TestRenderPanel(stageManager(), currentStage(), m_closings);
    }

    std::vector<std::string> calls;
    std::vector<RenderCamera> cameras;
    std::vector<QSize> sizes;
    std::vector<StageChanges> edits;
    std::optional<QString> problem;

protected:
    std::optional<QString> setupProblem() override { return problem; }
    void startRender() override { calls.push_back("start"); }
    void stopRender() override { calls.push_back("stop"); }
    void reload() override { calls.push_back("reload"); }
    void cameraChanged(const RenderCamera& camera) override {
        calls.push_back("camera");
        cameras.push_back(camera);
    }
    void sizeChanged(const QSize& size) override {
        calls.push_back("size");
        sizes.push_back(size);
    }
    void stageEdited(const StageChanges& changes) override {
        calls.push_back("edited");
        edits.push_back(changes);
    }
    void closing() override { ++*m_closings; }
    void populateRendererOptions(QMenu* menu) override {
        menu->addAction(QStringLiteral("Test Option"), [this] { calls.push_back("option"); });
    }

private:
    int* m_closings;
};

void settle(int ms) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 10);
}

bool closeTo(double a, double b, double tolerance = 1e-6) { return std::abs(a - b) < tolerance; }
}  // namespace

USDCC_TEST(render_view_panel) {
    TestSettings settings;
    QTemporaryDir dir;
    // As in the other panel tests: the panels' scaled metrics bind to it.
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       dir.filePath(QStringLiteral("ui.ini")));
    const std::string file = dir.filePath(QStringLiteral("render.usda")).toStdString();
    std::ofstream(file) << kStage;
    StageManager stages;
    const StageRefPtr stage = stages.openStage(file);
    CHECK(stage, "the stage opens");
    if (!stage) return;

    // Making and closing many, with nothing shown.
    int closings = 0;
    for (int i = 0; i < 50; ++i) {
        auto made = std::make_unique<TestRenderPanel>(&stages, stage, &closings);
        made->show();
        QApplication::processEvents();
    }
    CHECK(closings == 50, "each one closes once: %d", closings);

    // Docked in a window by the registry, closed and deleted, as the app does.
    {
        // A plain window with a dock manager: MainWindow would change the app's UI scale.
        QMainWindow window;
        auto* dockManager = new ads::CDockManager(&window);
        usdcc::ui::ViewPanelRegistry registry;
        registry.add(QStringLiteral("test.render"), QStringLiteral("Test Render"),
                     [&stages, &closings](const StageRefPtr& shown, const QString&, QWidget*) -> usdcc::ui::ViewPanel* {
                         return new TestRenderPanel(&stages, shown, &closings);
                     });
        closings = 0;
        for (int i = 0; i < 30; ++i) {
            usdcc::ui::ViewPanel* docked = registry.open(QStringLiteral("test.render"), stage, dockManager, &window);
            QApplication::processEvents();
            // As File > Close Stage does: out of the dock manager, then deleted.
            docked->deleteDockWidget();
            QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
        CHECK(closings == 30, "docked ones close once too: %d", closings);
    }

    closings = 0;
    auto panel = std::make_unique<TestRenderPanel>(&stages, stage, &closings);
    panel->resize(800, 600);
    panel->show();
    settle(50);
    auto* renderButton = panel->findChild<QToolButton*>(QStringLiteral("renderButton"));
    auto* cameras = panel->findChild<QComboBox*>(QStringLiteral("renderCamera"));
    auto* resolution = panel->findChild<QComboBox*>(QStringLiteral("renderResolution"));
    auto* live = panel->findChild<QCheckBox*>(QStringLiteral("renderLive"));
    auto* status = panel->findChild<QLabel*>(QStringLiteral("renderStatus"));
    CHECK(renderButton && cameras && resolution && live && status, "the toolbar and status line, by name");
    if (!renderButton || !cameras || !resolution || !live || !status) return;

    // The camera list.
    CHECK(cameras->count() == 2 && cameras->itemText(1) == "Shot", "Viewport Camera, then the stage's cameras");
    stage->usdStage()->DefinePrim(PXR_NS::SdfPath("/Close"), PXR_NS::TfToken("Camera"));
    settle(50);
    CHECK(cameras->count() == 3 && cameras->itemText(2) == "Close", "a new camera prim joins it");

    // Sizes.
    const QSize fit = panel->renderSize();
    CHECK(fit.width() > 100 && fit.height() > 100, "Fit Panel is about the image area's size: %dx%d", fit.width(), fit.height());
    resolution->setCurrentIndex(1);
    CHECK(std::abs(panel->renderSize().width() - fit.width() / 2) <= 1, "Fit Panel ½ is half that");
    resolution->setCurrentIndex(3);
    CHECK(panel->renderSize() == QSize(1280, 720), "1280 x 720 is that");
    CHECK(!panel->sizes.empty() && panel->sizes.back() == QSize(1280, 720), "sizeChanged() hears of it");
    CHECK(panel->calls.back() == "camera" && closeTo(panel->cameras.back().aspect, 1280.0 / 720.0),
          "and cameraChanged() follows, at the new aspect ratio");
    panel->resize(500, 400);
    settle(RenderViewPanel::kResizeDelayMs + 100);
    CHECK(panel->renderSize() == QSize(1280, 720), "a fixed size stays when the panel resizes");

    // With no viewport, a default camera back from the origin.
    const RenderCamera fallback = panel->currentCamera();
    CHECK(fallback.prim.IsEmpty() && closeTo(fallback.cameraToWorld.ExtractTranslation()[2], 10.0),
          "with no viewport, the camera is 10 back from the origin");
    CHECK(closeTo(fallback.fovY, 45.0) && closeTo(fallback.aspect, 1280.0 / 720.0), "with the viewport's field of view");

    // A camera prim: its horizontal field of view, from its aperture.
    cameras->setCurrentIndex(1);
    const RenderCamera shot = panel->cameras.back();
    CHECK(shot.prim == PXR_NS::SdfPath("/Shot"), "picking Shot sends it");
    CHECK(closeTo(shot.fovX, 2.0 * std::atan(18.0 / 50.0) * 180.0 / 3.14159265358979323846, 1e-4),
          "with its horizontal field of view: %f", shot.fovX);
    CHECK(closeTo(shot.cameraToWorld.ExtractTranslation()[1], 1.0) && closeTo(shot.cameraToWorld.ExtractTranslation()[2], 8.0),
          "from where it is");

    std::string sourceBefore;
    stage->usdStage()->GetRootLayer()->ExportToString(&sourceBefore);
    RenderCamera free = shot;
    free.cameraToWorld.SetTranslateOnly(PXR_NS::GfVec3d(3, 4, 12));
    panel->cameras.clear();
    panel->setLocalCamera(free);
    free.cameraToWorld.SetTranslateOnly(PXR_NS::GfVec3d(5, 4, 12));
    panel->setLocalCamera(free);
    settle(RenderViewPanel::kCameraIntervalMs + 50);
    CHECK(panel->usesLocalCamera() && cameras->currentText() == "Free Camera", "navigation explicitly chooses Free Camera");
    CHECK(panel->cameras.size() == 1 && panel->cameras.back().cameraToWorld == free.cameraToWorld,
          "rapid local camera changes are coalesced to the newest view");
    cameras->setCurrentIndex(cameras->findData(QStringLiteral("/Shot")));
    CHECK(!panel->usesLocalCamera() && panel->currentCamera().prim == PXR_NS::SdfPath("/Shot"),
          "the authored camera remains selectable after free navigation");
    std::string sourceAfter;
    stage->usdStage()->GetRootLayer()->ExportToString(&sourceAfter);
    CHECK(sourceBefore == sourceAfter, "free navigation does not edit an authored camera");

    // Render, edits.
    renderButton->setChecked(true);
    CHECK(panel->calls.back() == "start" && renderButton->text() == "Stop", "Render calls startRender()");
    panel->calls.clear();
    panel->edits.clear();  // the camera added above
    stage->usdStage()->DefinePrim(PXR_NS::SdfPath("/Added"), PXR_NS::TfToken("Sphere"));
    stage->usdStage()->DefinePrim(PXR_NS::SdfPath("/Added2"), PXR_NS::TfToken("Sphere"));
    CHECK(panel->edits.empty(), "not at once");
    settle(200);
    CHECK(panel->edits.size() == 1, "edits come together, after the delay: %d", int(panel->edits.size()));
    if (!panel->edits.empty()) {
        CHECK(panel->edits.back().resyncedPaths.size() == 2, "with what changed");
    }
    live->setChecked(false);
    stage->usdStage()->DefinePrim(PXR_NS::SdfPath("/Ignored"), PXR_NS::TfToken("Sphere"));
    settle(200);
    CHECK(panel->edits.size() == 1, "nothing with Update on Edits off");
    live->setChecked(true);

    // The renderer's calls.
    QImage image(40, 20, QImage::Format_RGBA8888);
    image.fill(Qt::red);
    panel->showImage(image);
    panel->setState(QStringLiteral("Done"));
    CHECK(panel->image().size() == QSize(40, 20), "an image is shown");
    CHECK(status->text().startsWith("Done") && status->text().contains("40 × 20"), "the status line: %s",
          qPrintable(status->text()));
    panel->calls.clear();
    panel->reportError(QStringLiteral("It broke"), true);
    CHECK(!renderButton->isChecked() && panel->calls.empty(), "a fatal error stops rendering without stopRender()");
    CHECK(status->text() == "It broke", "and says so");

    // A setup problem: Render does nothing.
    panel->problem = QStringLiteral("No SDK here.");
    renderButton->setChecked(true);
    CHECK(!renderButton->isChecked() && (panel->calls.empty() || panel->calls.back() != "start"),
          "a setup problem keeps Render off");
    CHECK(status->text() == "No SDK here.", "and says why");
    panel->problem.reset();

    // The toolbar holds icons only: Render (play, then stop), Refresh, Save Image and
    // Settings. The other controls are in the options menu.
    {
        QStringList shown;
        for (auto* button : panel->findChildren<QToolButton*>()) {
            if (button->isVisibleTo(panel.get()) && button->property("panelIcon").toBool()) shown << button->objectName();
        }
        CHECK(shown.contains("renderButton") && shown.contains("renderRefresh") && shown.contains("renderSave"),
              "Render, Refresh and Save Image are icon buttons: %s", qPrintable(shown.join(", ")));
        CHECK(!cameras->isVisibleTo(panel.get()) && !resolution->isVisibleTo(panel.get()) && !live->isVisibleTo(panel.get()),
              "Camera, Resolution and Update on Edits aren't on the toolbar");
        CHECK(!renderButton->icon().isNull() && renderButton->toolTip() == "Render", "Render shows its icon");
        renderButton->setChecked(true);
        CHECK(renderButton->toolTip() == "Stop rendering" && renderButton->text() == "Stop", "and becomes Stop while rendering");
        panel->setRendering(false);
        CHECK(renderButton->toolTip() == "Render", "and Render again when it stops");
    }
    {
        panel->setSettingsCategory(QStringLiteral("Test"));
        auto* settingsButton = panel->findChild<QToolButton*>(QStringLiteral("renderSettings"));
        CHECK(settingsButton && settingsButton->isVisibleTo(panel.get()) && settingsButton->property("panelIcon").toBool(),
              "Settings is an icon button too, once there's a category");
        panel->setOptionsPinned(true);
        auto* options = panel->pinnedMenu();
        CHECK(options, "the options can be pinned beside the panel");
        if (options) {
            QStringList titles, entries;
            QComboBox* cameraChoice = nullptr;
            QComboBox* resolutions = nullptr;
            for (auto* combo : options->findChildren<QComboBox*>(QStringLiteral("optionsChoice"))) {
                titles << combo->accessibleName();
                if (combo->accessibleName() == "Camera") cameraChoice = combo;
                if (combo->accessibleName() == "Resolution") resolutions = combo;
            }
            for (auto* entry : options->findChildren<QAbstractButton*>(QStringLiteral("optionsEntry"))) entries << entry->text();
            CHECK(cameraChoice && resolutions, "with Camera and Resolution drop-downs: %s", qPrintable(titles.join(", ")));
            CHECK(cameraChoice && cameraChoice->findText("Shot") >= 0 && resolutions && resolutions->findText(QString::fromUtf8("1920 × 1080")) >= 0,
                  "holding the choices");
            CHECK(entries.indexOf("Update on Edits") >= 0 && entries.indexOf("Update on Edits") < entries.indexOf("Test Option") &&
                      entries.indexOf("Test Option") < entries.indexOf(QString::fromUtf8("Test Settings…")),
                  "then Update on Edits, the renderer's own, and Settings… last: %s", qPrintable(entries.join(", ")));
            if (resolutions) {
                const int index = resolutions->findText(QString::fromUtf8("1920 × 1080"));
                resolutions->setCurrentIndex(index);
                Q_EMIT resolutions->activated(index);  // as picking it from the open list does
            }
            CHECK(panel->renderSize() == QSize(1920, 1080), "choosing a resolution there sets it");
            settle(50);
            options = panel->pinnedMenu();
            QString shown;
            for (auto* combo : options->findChildren<QComboBox*>(QStringLiteral("optionsChoice"))) {
                if (combo->accessibleName() == "Resolution") shown = combo->currentText();
            }
            CHECK(shown == QString::fromUtf8("1920 × 1080"), "and the pinned options show it chosen: %s", qPrintable(shown));
            for (auto* entry : options->findChildren<QCheckBox*>(QStringLiteral("optionsEntry"))) {
                if (entry->text() == "Update on Edits") entry->click();
            }
            CHECK(!panel->updatesOnEdits(), "Update on Edits there turns it off");
            panel->findChild<QCheckBox*>(QStringLiteral("renderLive"))->setChecked(true);
        }
        panel->setOptionsPinned(false);
    }

    // Duplicate.
    std::unique_ptr<usdcc::ui::ViewPanel> copy(panel->duplicate());
    auto* copyButton = copy->findChild<QToolButton*>(QStringLiteral("renderButton"));
    CHECK(copyButton && !copyButton->isChecked(), "a duplicate isn't rendering");
    copy.reset();

    panel.reset();
    CHECK(closings == 2, "closing calls closing() once each: %d", closings);
}

// For a broadcast of a Render View (docs/done/VIEWPORT_BROADCAST.md phase 5): each picture shown
// says so, and currentImage() is it.
USDCC_TEST(render_view_panel_image_shown) {
    TestSettings settings;
    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       dir.filePath(QStringLiteral("ui.ini")));
    const std::string file = dir.filePath(QStringLiteral("render.usda")).toStdString();
    std::ofstream(file) << kStage;
    StageManager stages;
    const StageRefPtr stage = stages.openStage(file);
    CHECK(stage, "the stage opens");
    if (!stage) return;
    int closings = 0;
    TestRenderPanel panel(&stages, stage, &closings);
    int shown = 0;
    QObject::connect(&panel, &RenderViewPanel::imageShown, [&shown] { ++shown; });
    CHECK(panel.currentImage().isNull(), "a picture before any was shown");
    QImage image(64, 32, QImage::Format_RGB32);
    image.fill(Qt::darkGreen);
    panel.showImage(image);
    CHECK(shown == 1, "showing a picture doesn't say so (%d)", shown);
    CHECK(panel.currentImage().size() == QSize(64, 32) && panel.currentImage().pixelColor(3, 3) == QColor(Qt::darkGreen),
          "currentImage() isn't the picture shown");

    // A renderer that presents on its own (RTX, docs/done/VIEWPORT_BROADCAST.md §11.10): a
    // presented frame isn't a picture to give; one read back is, while someone reads.
    int readerChanges = 0;
    QObject::connect(&panel, &RenderViewPanel::imageReadersChanged, [&readerChanges] { ++readerChanges; });
    panel.addImageReader();
    CHECK(panel.imageReaders() == 1 && readerChanges == 1, "a reader isn't counted");
    panel.showPresentedFrame(QSize(64, 32));
    CHECK(shown == 1, "a presented frame says a picture is there to read");
    QImage readBack(48, 24, QImage::Format_RGBA8888);
    readBack.fill(Qt::darkMagenta);
    panel.showReadBackImage(readBack);
    CHECK(shown == 2 && panel.currentImage().size() == QSize(48, 24), "a read-back picture isn't currentImage()");
    panel.showPresentedFrame({});
    CHECK(panel.currentImage().size() == QSize(64, 32), "a cleared presentation keeps what it read back");
    panel.showReadBackImage(readBack);
    panel.removeImageReader();
    panel.removeImageReader();  // One too many: nothing
    CHECK(panel.imageReaders() == 0 && readerChanges == 2 && panel.currentImage().size() == QSize(64, 32),
          "the last reader gone, the read-back picture still there (%d readers, %d changes)", panel.imageReaders(),
          readerChanges);
}

// The stage's time (docs/done/ANIMATION.md phase 5): a camera prim read at it, and a new time
// sending an animated stage again, coalesced, but not a still one.
USDCC_TEST(render_view_panel_time) {
    TestSettings settings;
    QTemporaryDir folder;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       folder.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    const PXR_NS::UsdStageRefPtr usd = stage->usdStage();
    const PXR_NS::UsdPrim camera = usd->DefinePrim(PXR_NS::SdfPath("/Shot"), PXR_NS::TfToken("Camera"));
    PXR_NS::UsdAttribute translate =
        camera.CreateAttribute(PXR_NS::TfToken("xformOp:translate"), PXR_NS::SdfValueTypeNames->Double3);
    translate.Set(PXR_NS::GfVec3d(0, 0, 0), 0.0);
    translate.Set(PXR_NS::GfVec3d(10, 0, 0), 10.0);
    camera.CreateAttribute(PXR_NS::TfToken("xformOpOrder"), PXR_NS::SdfValueTypeNames->TokenArray, false,
                           PXR_NS::SdfVariabilityUniform)
        .Set(PXR_NS::VtTokenArray{PXR_NS::TfToken("xformOp:translate")});

    const std::optional<RenderCamera> at0 = usdcc::usd::primRenderCamera(camera, 1.5, PXR_NS::UsdTimeCode(0.0));
    const std::optional<RenderCamera> at10 = usdcc::usd::primRenderCamera(camera, 1.5, PXR_NS::UsdTimeCode(10.0));
    CHECK(at0 && at10 && closeTo(at10->cameraToWorld.ExtractTranslation()[0], 10.0) &&
              closeTo(at0->cameraToWorld.ExtractTranslation()[0], 0.0),
          "a camera prim where it is at each time");

    int closings = 0;
    auto panel = std::make_unique<TestRenderPanel>(&stages, stage, &closings);
    panel->resize(640, 480);
    panel->show();
    settle(50);
    auto* cameras = panel->findChild<QComboBox*>(QStringLiteral("renderCamera"));
    if (!cameras) return;
    cameras->setCurrentIndex(cameras->findText(QStringLiteral("Shot")));
    settle(50);
    CHECK(panel->stageIsAnimated(), "the stage is animated");
    panel->calls.clear();
    panel->cameras.clear();
    // Several times quickly, as playing does: one call.
    for (double time : {3.0, 4.0, 5.0}) stage->setTime(time);
    settle(400);
    const auto count = [&panel](const char* name) { return std::count(panel->calls.begin(), panel->calls.end(), name); };
    CHECK(count("reload") == 1, "the stage sent again once: %d", int(count("reload")));
    CHECK(!panel->cameras.empty() && closeTo(panel->cameras.back().cameraToWorld.ExtractTranslation()[0], 5.0) &&
              closeTo(panel->renderTime(), 5.0),
          "the camera where it is at 5");

    translate.Clear();
    translate.Set(PXR_NS::GfVec3d(1, 2, 3));
    settle(50);
    CHECK(!panel->stageIsAnimated(), "nothing animated any more");
    panel->calls.clear();
    stage->setTime(8.0);
    settle(400);
    CHECK(count("reload") == 0, "a still stage isn't sent again for a new time");
}

namespace {
// A renderer with settings (docs/done/RENDER_VIEW_PANEL.md §9): what settingsChanged() is told.
class SettingsRenderPanel : public TestRenderPanel {
public:
    SettingsRenderPanel(StageManager* stages, StageRefPtr stage, int* closings, int samples = 64)
        : TestRenderPanel(stages, std::move(stage), closings), defaultSamples(samples) {
        refreshSettingFields();  // TestRenderPanel's finishSetup() asked before this class was made
        changes.clear();
    }
    using Field = usdcc::render::RenderSettingField;
    int defaultSamples;
    std::vector<std::vector<std::string>> changes;

protected:
    std::vector<Field> settingsSchema() override {
        const auto field = [](const char* key, Field::Type type, PXR_NS::VtValue value) {
            Field made;
            made.attribute = key;
            made.rendererKey = PXR_NS::TfToken(key);
            made.label = key;
            made.type = type;
            made.defaultValue = std::move(value);
            return made;
        };
        Field samples = field("test:samples", Field::Type::Int, PXR_NS::VtValue(defaultSamples));
        samples.hasRange = true;
        samples.minimum = 1;
        samples.maximum = 1000;
        Field mode = field("test:mode", Field::Type::Choice, PXR_NS::VtValue(std::string("Fast")));
        mode.choices = {"Fast", "Good"};
        return {samples, mode, field("test:denoise", Field::Type::Bool, PXR_NS::VtValue(true)),
                field("test:exposure", Field::Type::Float, PXR_NS::VtValue(0.0f)),
                field("test:tint", Field::Type::Color, PXR_NS::VtValue(PXR_NS::GfVec3f(1, 1, 1)))};
    }
    void settingsChanged(const SettingValues& values, const std::vector<PXR_NS::TfToken>& changed) override {
        std::vector<std::string> keys;
        for (const PXR_NS::TfToken& key : changed) keys.push_back(key.GetString());
        changes.push_back(keys);
        RenderViewPanel::settingsChanged(values, changed);
    }
};

std::string joined(const std::vector<std::string>& keys) {
    std::string text;
    for (const std::string& key : keys) text += (text.empty() ? "" : ",") + key;
    return text;
}
}  // namespace

USDCC_TEST(render_view_panel_settings) {
    TestSettings settings;
    QTemporaryDir folder;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       folder.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    int closings = 0;
    auto panel = std::make_unique<SettingsRenderPanel>(&stages, stage, &closings);
    const PXR_NS::TfToken samples("test:samples"), mode("test:mode"), denoise("test:denoise"),
        exposure("test:exposure"), tint("test:tint");
    const auto value = [&panel](const PXR_NS::TfToken& key) { return panel->settingValues().at(key); };

    CHECK(panel->settingFields().size() == 5, "the renderer's fields: %d", int(panel->settingFields().size()));
    CHECK(value(samples) == PXR_NS::VtValue(64) && value(mode) == PXR_NS::VtValue(std::string("Fast")) &&
              value(denoise) == PXR_NS::VtValue(true),
          "each at its default");
    CHECK(panel->changes.empty() && panel->settingOverrides().empty(), "and nothing set");

    panel->calls.clear();
    CHECK(panel->setSetting(samples, PXR_NS::VtValue(128.0)), "a whole number for an int field");
    CHECK(value(samples) == PXR_NS::VtValue(128), "kept as an int");
    CHECK(panel->changes.size() == 1 && joined(panel->changes.back()) == "test:samples", "settingsChanged() for it");
    CHECK(std::count(panel->calls.begin(), panel->calls.end(), "reload") == 1, "which reloads, by default");
    CHECK(panel->setSetting(samples, PXR_NS::VtValue(128)), "the same again");
    CHECK(panel->changes.size() == 1, "changes nothing, and says nothing");
    CHECK(!panel->setSetting(samples, PXR_NS::VtValue(5000)), "out of range: refused");
    CHECK(!panel->setSetting(samples, PXR_NS::VtValue(2.5)), "not whole: refused");
    CHECK(!panel->setSetting(mode, PXR_NS::VtValue(std::string("Best"))), "not a choice: refused");
    CHECK(!panel->setSetting(denoise, PXR_NS::VtValue(1)), "a number for a bool: refused");
    CHECK(!panel->setSetting(PXR_NS::TfToken("test:nothing"), PXR_NS::VtValue(1)), "a key it doesn't list: refused");
    CHECK(value(samples) == PXR_NS::VtValue(128) && panel->changes.size() == 1, "and none of those changed it");
    CHECK(panel->setSetting(exposure, PXR_NS::VtValue(1)), "an int for a float field");
    CHECK(value(exposure) == PXR_NS::VtValue(1.0f), "as a float");
    CHECK(panel->setSetting(tint, PXR_NS::VtValue(PXR_NS::GfVec3d(0.5, 0.25, 1.0))), "a color");
    CHECK(panel->setSetting(mode, PXR_NS::VtValue(PXR_NS::TfToken("Good"))), "a token for a choice");
    CHECK(value(mode) == PXR_NS::VtValue(std::string("Good")), "as the field's default has it");

    // A new default (as Settings change): it moves a value left at its default only.
    panel->changes.clear();
    panel->defaultSamples = 32;
    panel->refreshSettingFields();
    CHECK(panel->changes.empty(), "a default of a value set: nothing changes");
    CHECK(panel->resetSetting(samples), "back to the default");
    CHECK(value(samples) == PXR_NS::VtValue(32), "the new one");
    panel->changes.clear();
    panel->defaultSamples = 16;
    panel->refreshSettingFields();
    CHECK(panel->changes.size() == 1 && joined(panel->changes.back()) == "test:samples", "now a new default changes it");

    // Sessions and Duplicate.
    const QJsonObject state = panel->saveSessionState();
    CHECK(state.value(QStringLiteral("renderSettings")).toObject().size() == 3, "a session keeps the values set: %s",
          QJsonDocument(state).toJson(QJsonDocument::Compact).constData());
    auto restored = std::make_unique<SettingsRenderPanel>(&stages, stage, &closings);
    restored->restoreSessionState(state);
    CHECK(restored->settingOverrides() == panel->settingOverrides(), "and gives them back, of the same types");
    CHECK(restored->changes.size() == 1 && joined(restored->changes.back()) == "test:exposure,test:mode,test:tint",
          "in one settingsChanged(): %s", restored->changes.empty() ? "none" : joined(restored->changes.back()).c_str());
    QJsonObject odd = state;
    QJsonObject values = state.value(QStringLiteral("renderSettings")).toObject();
    values.insert(QStringLiteral("test:samples"), QStringLiteral("many"));
    values.insert(QStringLiteral("other:key"), 3);
    odd.insert(QStringLiteral("renderSettings"), values);
    restored->restoreSessionState(odd);
    CHECK(restored->settingOverrides().count(samples) == 0 && restored->settingValues().at(samples) == PXR_NS::VtValue(64),
          "a value that doesn't fit its field is dropped");
    CHECK(restored->settingOverrides().count(PXR_NS::TfToken("other:key")) == 1 &&
              restored->saveSessionState().value(QStringLiteral("renderSettings")).toObject().contains(QStringLiteral("other:key")),
          "one of a key it doesn't list now is kept, for the next save");

    // In the options: a form of them, here pinned beside the panel.
    panel->resize(640, 480);
    panel->show();
    panel->setOptionsPinned(true);
    settle(50);
    auto* form = panel->pinnedMenu() ? panel->pinnedMenu()->findChild<usdcc::render::RenderSettingsForm*>(
                                           QStringLiteral("renderSettingsForm"))
                                     : nullptr;
    CHECK(form, "Render Settings in the options");
    if (form) {
        auto* box = form->findChild<QWidget*>(QStringLiteral("renderSetting_test:samples"));
        auto* spin = box ? box->findChild<QSpinBox*>() : nullptr;
        auto* reset = box ? box->findChild<QToolButton*>() : nullptr;
        CHECK(spin && spin->value() == 16 && reset && !reset->isEnabled(), "Samples at its default, nothing to reset");
        if (spin && reset) {
            panel->changes.clear();
            spin->setValue(200);
            Q_EMIT spin->editingFinished();
            CHECK(value(samples) == PXR_NS::VtValue(200) && panel->changes.size() == 1, "an edit sets it");
            CHECK(reset->isEnabled(), "which can be reset");
            CHECK(panel->pinnedMenu()->findChild<usdcc::render::RenderSettingsForm*>(QStringLiteral("renderSettingsForm")) == form,
                  "and the form isn't built again (it keeps its focus)");
            reset->click();
            CHECK(value(samples) == PXR_NS::VtValue(16) && spin->value() == 16 && !reset->isEnabled(), "↺ resets it");
        }
        QPushButton* all = nullptr;
        for (auto* entry : panel->pinnedMenu()->findChildren<QPushButton*>(QStringLiteral("optionsEntry")))
            if (entry->text() == QStringLiteral("Reset All")) all = entry;
        CHECK(all, "Reset All");
        if (all) {
            all->click();
            settle(20);
            CHECK(panel->settingOverrides().empty(), "back to every default");
        }
    }
    panel->setOptionsPinned(false);

    // A renderer with none has no Render Settings.
    auto plain = std::make_unique<TestRenderPanel>(&stages, stage, &closings);
    plain->resize(640, 480);
    plain->show();
    plain->setOptionsPinned(true);
    settle(20);
    CHECK(plain->pinnedMenu() && !plain->pinnedMenu()->findChild<usdcc::render::RenderSettingsForm*>(),
          "a renderer without settings: no form");
}

// Save to Stage (docs/done/RENDER_VIEW_PANEL.md §9): the values set in the panel onto the stage's
// RenderSettings prim, as final renders read them, in one undo step.
USDCC_TEST(render_view_panel_save_to_stage) {
    TestSettings settings;
    QTemporaryDir folder;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       folder.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    usdcc::usd::UndoManager undo;
    const StageRefPtr stage = stages.createStage();
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    int closings = 0;
    auto panel = std::make_unique<SettingsRenderPanel>(&stages, stage, &closings);
    panel->setUndoManager(&undo);
    const auto attribute = [&usd](const PXR_NS::SdfPath& prim, const char* name) {
        PXR_NS::VtValue value;
        const PXR_NS::UsdPrim found = usd->GetPrimAtPath(prim);
        const PXR_NS::UsdAttribute attr = found ? found.GetAttribute(PXR_NS::TfToken(name)) : PXR_NS::UsdAttribute();
        if (attr && attr.HasAuthoredValue()) attr.Get(&value);
        return value;
    };

    CHECK(!panel->saveSettingsToStage(), "nothing set: nothing to save");
    CHECK(usdcc::render::defaultRenderSettings(usd).IsEmpty(), "and no prim made");

    // A stage without a RenderSettings prim: one is made, named in renderSettingsPrimPath.
    panel->setSetting(PXR_NS::TfToken("test:samples"), PXR_NS::VtValue(200));
    panel->setSetting(PXR_NS::TfToken("test:mode"), PXR_NS::VtValue(std::string("Good")));
    panel->setSetting(PXR_NS::TfToken("test:tint"), PXR_NS::VtValue(PXR_NS::GfVec3f(0.5f, 0.25f, 1.0f)));
    QUndoStack* history = undo.stack(stage);
    const int before = history->count();
    CHECK(panel->saveSettingsToStage(), "saved");
    const PXR_NS::SdfPath made = usdcc::render::defaultRenderSettings(usd);
    CHECK(!made.IsEmpty(), "onto a new RenderSettings prim");
    CHECK(attribute(made, "test:samples") == PXR_NS::VtValue(200), "an int, as set");
    CHECK(attribute(made, "test:mode") == PXR_NS::VtValue(PXR_NS::TfToken("Good")), "the choice, as a token");
    CHECK(attribute(made, "test:tint") == PXR_NS::VtValue(PXR_NS::GfVec3f(0.5f, 0.25f, 1.0f)), "the color");
    CHECK(attribute(made, "test:denoise").IsEmpty() && attribute(made, "test:exposure").IsEmpty(),
          "fields left at their default aren't written");
    CHECK(history->count() == before + 1, "one undo step: %d", history->count() - before);

    CHECK(usdcc::render::fieldValue(usd->GetPrimAtPath(made), panel->settingFields().front()) == PXR_NS::VtValue(200),
          "as final renders read it (render::fieldValue())");

    history->undo();
    CHECK(usdcc::render::defaultRenderSettings(usd).IsEmpty(), "undo takes the prim away again");
    history->redo();
    CHECK(attribute(made, "test:samples") == PXR_NS::VtValue(200), "redo brings it back");

    // A prim with values of its own: the panel's replace those it sets, and leave the others.
    const PXR_NS::UsdPrim prim = usd->GetPrimAtPath(made);
    prim.CreateAttribute(PXR_NS::TfToken("test:exposure"), PXR_NS::SdfValueTypeNames->Float, true).Set(2.0f);
    prim.CreateAttribute(PXR_NS::TfToken("test:samples"), PXR_NS::SdfValueTypeNames->Int, true).Set(8);
    panel->resetSetting(PXR_NS::TfToken("test:tint"));
    CHECK(panel->saveSettingsToStage(), "saved again");
    CHECK(attribute(made, "test:samples") == PXR_NS::VtValue(200), "a value set in the panel replaces the prim's");
    CHECK(attribute(made, "test:exposure") == PXR_NS::VtValue(2.0f), "one the panel doesn't set stays");
    CHECK(attribute(made, "test:tint") == PXR_NS::VtValue(PXR_NS::GfVec3f(0.5f, 0.25f, 1.0f)),
          "and so does one the panel went back to the default of");
    CHECK(usdcc::render::renderSettingsPrims(usd).size() == 1, "no second prim");

    // The menu entry, pinned beside the panel.
    panel->resize(640, 480);
    panel->show();
    panel->setOptionsPinned(true);
    settle(50);
    QPushButton* save = nullptr;
    for (auto* entry : panel->pinnedMenu()->findChildren<QPushButton*>(QStringLiteral("optionsEntry")))
        if (entry->text() == QStringLiteral("Save to Stage")) save = entry;
    CHECK(save && save->isEnabled(), "Save to Stage in Render Settings");
    if (save) {
        panel->setSetting(PXR_NS::TfToken("test:samples"), PXR_NS::VtValue(300));
        save->click();
        settle(20);
        CHECK(attribute(made, "test:samples") == PXR_NS::VtValue(300), "which saves");
    }
    panel->setOptionsPinned(false);

    // Without an undo manager it still writes.
    auto plain = std::make_unique<SettingsRenderPanel>(&stages, stage, &closings);
    plain->setSetting(PXR_NS::TfToken("test:samples"), PXR_NS::VtValue(5));
    CHECK(plain->saveSettingsToStage() && attribute(made, "test:samples") == PXR_NS::VtValue(5), "without undo too");
}

// Load from Stage (docs/done/RENDER_VIEW_PANEL.md §9): the panel's values become the stage's
// RenderSettings prim's; the stage doesn't change.
USDCC_TEST(render_view_panel_load_from_stage) {
    TestSettings settings;
    QTemporaryDir folder;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       folder.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    usdcc::usd::UndoManager undo;
    const StageRefPtr stage = stages.createStage();
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    int closings = 0;
    auto panel = std::make_unique<SettingsRenderPanel>(&stages, stage, &closings);
    panel->setUndoManager(&undo);
    const PXR_NS::TfToken samples("test:samples"), mode("test:mode"), denoise("test:denoise"),
        exposure("test:exposure"), tint("test:tint");
    const auto value = [&panel](const PXR_NS::TfToken& key) { return panel->settingValues().at(key); };

    CHECK(!panel->loadSettingsFromStage(), "no RenderSettings prim: nothing to load");

    const PXR_NS::SdfPath path = usdcc::render::createRenderSettings(usd);
    const PXR_NS::UsdPrim prim = usd->GetPrimAtPath(path);
    prim.CreateAttribute(samples, PXR_NS::SdfValueTypeNames->Int, true).Set(300);
    prim.CreateAttribute(mode, PXR_NS::SdfValueTypeNames->Token, true).Set(PXR_NS::TfToken("Good"));
    prim.CreateAttribute(exposure, PXR_NS::SdfValueTypeNames->Double, true).Set(1.5);  // another type than the field's
    prim.CreateAttribute(PXR_NS::TfToken("other:samples"), PXR_NS::SdfValueTypeNames->Int, true).Set(9);

    panel->setSetting(denoise, PXR_NS::VtValue(false));     // not on the prim: back to its default
    panel->setSetting(samples, PXR_NS::VtValue(5));         // on the prim: replaced
    panel->setSettingOverrides([&]() {                      // a key the renderer doesn't list: kept
        auto values = panel->settingOverrides();
        values[PXR_NS::TfToken("gone:key")] = PXR_NS::VtValue(1);
        return values;
    }());
    const std::string layerBefore = [&]() { std::string text; usd->GetRootLayer()->ExportToString(&text); return text; }();
    const int historyBefore = undo.stack(stage)->count();
    panel->changes.clear();
    std::vector<std::string> skipped;
    CHECK(panel->loadSettingsFromStage(&skipped), "loaded");
    CHECK(skipped.empty(), "nothing skipped");
    CHECK(value(samples) == PXR_NS::VtValue(300), "an int from the prim");
    CHECK(value(mode) == PXR_NS::VtValue(std::string("Good")), "a token as the choice's string");
    CHECK(value(exposure) == PXR_NS::VtValue(1.5f), "a double as the field's float");
    CHECK(value(denoise) == PXR_NS::VtValue(true) && panel->settingOverrides().count(denoise) == 0,
          "a field the prim doesn't set goes back to its default");
    CHECK(panel->settingOverrides().count(PXR_NS::TfToken("gone:key")) == 1, "an unlisted key the panel had is kept");
    CHECK(panel->settingOverrides().count(PXR_NS::TfToken("other:samples")) == 0, "other attributes on the prim aren't taken");
    CHECK(panel->changes.size() == 1 && joined(panel->changes.back()) == "test:denoise,test:exposure,test:mode,test:samples",
          "one settingsChanged() for what changed: %s", panel->changes.empty() ? "none" : joined(panel->changes.back()).c_str());
    const std::string layerAfter = [&]() { std::string text; usd->GetRootLayer()->ExportToString(&text); return text; }();
    CHECK(layerAfter == layerBefore && undo.stack(stage)->count() == historyBefore, "the stage isn't changed, nor its history");

    panel->changes.clear();
    CHECK(panel->loadSettingsFromStage(), "loading again");
    CHECK(panel->changes.empty(), "changes nothing, and says nothing");

    // Save then load gives the same values back.
    panel->setSetting(tint, PXR_NS::VtValue(PXR_NS::GfVec3f(0.5f, 0.25f, 1.0f)));
    panel->setSetting(samples, PXR_NS::VtValue(42));
    const auto saved = panel->settingValues();
    CHECK(panel->saveSettingsToStage(), "saved");
    panel->setSettingOverrides({});
    CHECK(panel->loadSettingsFromStage() && panel->settingValues() == saved, "and loaded back the same");

    // A value that doesn't fit is skipped and named.
    prim.GetAttribute(samples).Set(5000);  // out of range
    skipped.clear();
    CHECK(panel->loadSettingsFromStage(&skipped), "loaded with one that doesn't fit");
    CHECK(skipped == std::vector<std::string>{"test:samples"}, "named: %zu", skipped.size());
    CHECK(value(samples) == PXR_NS::VtValue(64), "its field at the default");
    CHECK(value(tint) == PXR_NS::VtValue(PXR_NS::GfVec3f(0.5f, 0.25f, 1.0f)), "the others still loaded");

    // The menu entry, pinned beside the panel.
    prim.GetAttribute(samples).Set(77);
    panel->resize(640, 480);
    panel->show();
    panel->setOptionsPinned(true);
    settle(50);
    QPushButton* load = nullptr;
    for (auto* entry : panel->pinnedMenu()->findChildren<QPushButton*>(QStringLiteral("optionsEntry")))
        if (entry->text() == QStringLiteral("Load from Stage")) load = entry;
    CHECK(load && load->isEnabled(), "Load from Stage in Render Settings");
    if (load) {
        load->click();
        settle(20);
        CHECK(value(samples) == PXR_NS::VtValue(77), "which loads");
    }
    panel->setOptionsPinned(false);

    // A stage without a RenderSettings prim: the entry is off.
    const StageRefPtr empty = stages.createStage();
    auto other = std::make_unique<SettingsRenderPanel>(&stages, empty, &closings);
    other->resize(640, 480);
    other->show();
    other->setOptionsPinned(true);
    settle(50);
    QPushButton* off = nullptr;
    for (auto* entry : other->pinnedMenu()->findChildren<QPushButton*>(QStringLiteral("optionsEntry")))
        if (entry->text() == QStringLiteral("Load from Stage")) off = entry;
    CHECK(off && !off->isEnabled(), "no prim: Load from Stage is off");
    other->setOptionsPinned(false);
}

namespace {
// A renderer whose settings have roles (docs/done/FINAL_RENDER.md §2.2): `ns`'s samples, and a time
// in minutes (A) or seconds (B).
class RoleRenderPanel : public TestRenderPanel {
public:
    RoleRenderPanel(StageManager* stages, StageRefPtr stage, int* closings, std::string ns, bool minutes)
        : TestRenderPanel(stages, std::move(stage), closings), m_ns(std::move(ns)), m_minutes(minutes) {
        refreshSettingFields();
    }

protected:
    std::vector<usdcc::render::RenderSettingField> settingsSchema() override {
        if (m_ns.empty()) return {};  // TestRenderPanel's finishSetup() asks before this class is made
        using Field = usdcc::render::RenderSettingField;
        Field samples;
        samples.attribute = m_ns + ":samples";
        samples.rendererKey = PXR_NS::TfToken(samples.attribute);
        samples.type = Field::Type::Int;
        samples.defaultValue = PXR_NS::VtValue(m_minutes ? 64 : 128);
        samples.hasRange = true;
        samples.minimum = 1;
        samples.maximum = 4096;
        samples.role = usdcc::render::roles::samples;
        Field time;
        time.attribute = m_ns + (m_minutes ? ":minutes" : ":seconds");
        time.rendererKey = PXR_NS::TfToken(time.attribute);
        time.type = Field::Type::Float;
        time.defaultValue = PXR_NS::VtValue(0.0f);
        time.role = usdcc::render::roles::timeLimit;
        time.roleScale = m_minutes ? 60.0 : 1.0;
        Field own;
        own.attribute = m_ns + ":own";
        own.rendererKey = PXR_NS::TfToken(own.attribute);
        own.type = Field::Type::Bool;
        own.defaultValue = PXR_NS::VtValue(false);
        return {samples, time, own};
    }

private:
    std::string m_ns;
    bool m_minutes;
};
}  // namespace

// Roles across renderers: what one panel saves, another loads as its own settings.
USDCC_TEST(render_view_panel_roles) {
    TestSettings settings;
    QTemporaryDir folder;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       folder.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    usdcc::usd::UndoManager undo;
    const StageRefPtr stage = stages.createStage();
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    int closings = 0;
    auto a = std::make_unique<RoleRenderPanel>(&stages, stage, &closings, "a", true);
    auto b = std::make_unique<RoleRenderPanel>(&stages, stage, &closings, "b", false);
    a->setUndoManager(&undo);
    const auto attribute = [&usd](const char* name) {
        PXR_NS::VtValue value;
        const PXR_NS::UsdPrim prim = usd->GetPrimAtPath(usdcc::render::defaultRenderSettings(usd));
        const PXR_NS::UsdAttribute attr = prim ? prim.GetAttribute(PXR_NS::TfToken(name)) : PXR_NS::UsdAttribute();
        if (attr && attr.HasAuthoredValue()) attr.Get(&value);
        return value;
    };

    CHECK(a->setSetting(PXR_NS::TfToken("a:samples"), PXR_NS::VtValue(512)) &&
              a->setSetting(PXR_NS::TfToken("a:minutes"), PXR_NS::VtValue(2.0)) &&
              a->setSetting(PXR_NS::TfToken("a:own"), PXR_NS::VtValue(true)),
          "renderer A's values");
    CHECK(a->saveSettingsToStage(), "saved");
    CHECK(attribute("a:samples") == PXR_NS::VtValue(512) && attribute("usdcc:render:samples") == PXR_NS::VtValue(512),
          "its own attribute, and the role's");
    CHECK(attribute("usdcc:render:timeLimit") == PXR_NS::VtValue(120.0), "2 minutes as the role's 120 seconds");
    CHECK(attribute("a:own").IsHolding<bool>() && attribute("usdcc:render:own").IsEmpty(), "a field without a role: its own only");

    std::vector<std::string> skipped;
    CHECK(b->loadSettingsFromStage(&skipped) && skipped.empty(), "renderer B loads");
    CHECK(b->settingValues().at(PXR_NS::TfToken("b:samples")) == PXR_NS::VtValue(512), "A's samples, by role");
    CHECK(b->settingValues().at(PXR_NS::TfToken("b:seconds")) == PXR_NS::VtValue(120.0f), "A's time, in B's seconds");
    CHECK(b->settingValues().at(PXR_NS::TfToken("b:own")) == PXR_NS::VtValue(false), "not A's own setting");

    // B's own attribute comes first; a role value out of B's range is skipped.
    usd->GetPrimAtPath(usdcc::render::defaultRenderSettings(usd))
        .CreateAttribute(PXR_NS::TfToken("b:samples"), PXR_NS::SdfValueTypeNames->Int, true)
        .Set(32);
    CHECK(b->loadSettingsFromStage() && b->settingValues().at(PXR_NS::TfToken("b:samples")) == PXR_NS::VtValue(32),
          "its own value over the role's");
    a->setSetting(PXR_NS::TfToken("a:samples"), PXR_NS::VtValue(4096));
    a->saveSettingsToStage();
    usd->GetPrimAtPath(usdcc::render::defaultRenderSettings(usd)).RemoveProperty(PXR_NS::TfToken("b:samples"));
    a->resetSetting(PXR_NS::TfToken("a:samples"));
    usd->GetPrimAtPath(usdcc::render::defaultRenderSettings(usd))
        .GetAttribute(PXR_NS::TfToken("usdcc:render:samples"))
        .Set(9000);  // more than either renderer takes
    CHECK(b->loadSettingsFromStage(&skipped) && skipped == std::vector<std::string>{"b:samples"},
          "a role value that doesn't fit is skipped and named");
    CHECK(b->settingValues().at(PXR_NS::TfToken("b:samples")) == PXR_NS::VtValue(128), "its field at the default");
}
