// The Viewport Renderer panel (docs/done/VIEWPORT_DISPLAY.md §7): whose settings it shows as
// viewports are used, closed, deleted and switched to other stages, staying on one that is
// picked or on one of its layers, which panel a viewport's menu brings up, a duplicate and a
// session. Its rows are renderer_settings_test's. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/tools/tool_set.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_renderer_view_panel.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <DockManager.h>

#include <QComboBox>
#include <QCoreApplication>
#include <QEvent>
#include <QJsonObject>
#include <QLabel>
#include <QMainWindow>
#include <QSpinBox>

#include <memory>
#include <string>
#include <vector>

using usdcc::usd::StageRefPtr;
using usdcc::usd::ViewportLayer;
using usdcc::usd::ViewportRendererViewPanel;
using usdcc::usd::ViewportViewPanel;
using Target = usdcc::usd::ViewportRendererViewPanel::Target;

namespace {
const PXR_NS::TfToken kEmbree("HdEmbreeRendererPlugin");
const PXR_NS::TfToken kStorm("HdStormRendererPlugin");
const PXR_NS::TfToken kAoSamples("ambientOcclusionSamples");

struct Fixture {
    TestSettings settings;
    usdcc::usd::StageManager stages;
    std::shared_ptr<usdcc::tools::ToolSet> tools = std::make_shared<usdcc::tools::ToolSet>();
    QMainWindow window;  // never shown: a viewport on screen would want OpenGL
    ads::CDockManager* docks = new ads::CDockManager(&window);
    std::vector<std::unique_ptr<ViewportRendererViewPanel>> shown;

    ViewportViewPanel* viewport(const StageRefPtr& stage, const PXR_NS::TfToken& renderer, const char* name) {
        auto* made = new ViewportViewPanel(&stages, stage, tools, nullptr);
        made->setObjectName(QString::fromLatin1(name));
        made->hydraWindow()->setRendererPlugin(renderer);  // what it starts with; no engine here
        docks->addDockWidget(ads::LeftDockWidgetArea, made);
        return made;
    }
    // On screen by itself, as its rows follow only while it can be seen.
    ViewportRendererViewPanel* panel(const StageRefPtr& stage) {
        shown.push_back(std::make_unique<ViewportRendererViewPanel>(&stages, stage));
        shown.back()->show();
        return shown.back().get();
    }
    ViewportRendererViewPanel* docked(const StageRefPtr& stage, const QString& name) {
        auto* made = new ViewportRendererViewPanel(&stages, stage);
        made->setObjectName(name);
        docks->addDockWidget(ads::RightDockWidgetArea, made);
        return made;
    }
};

Target targetOf(const ViewportViewPanel* viewport, const std::string& layer = {}) { return {viewport->id(), layer}; }

// As a click in it does, but for the focus.
void use(ViewportViewPanel* viewport) { Q_EMIT viewport->hydraWindow()->pressed(); }

QSpinBox* samplesOf(const ViewportRendererViewPanel* panel) {
    return panel->findChild<QSpinBox*>(QStringLiteral("rendererSetting_ambientOcclusionSamples"));
}

QComboBox* showingOf(const ViewportRendererViewPanel* panel) {
    return panel->findChild<QComboBox*>(QStringLiteral("viewportRendererShowing"));
}

// Picks an entry of Showing, as the user does.
void pick(const ViewportRendererViewPanel* panel, int index) {
    QComboBox* showing = showingOf(panel);
    showing->setCurrentIndex(index);
    Q_EMIT showing->activated(index);
}
}  // namespace

USDCC_TEST(viewport_renderer_panel_follows) {
    Fixture f;
    const StageRefPtr one = f.stages.createStage();
    const StageRefPtr two = f.stages.createStage();
    f.stages.setCurrentStage(one);
    ViewportViewPanel* a = f.viewport(one, kEmbree, "a");
    ViewportViewPanel* b = f.viewport(one, kStorm, "b");
    ViewportViewPanel* c = f.viewport(two, kEmbree, "c");
    ViewportRendererViewPanel* panel = f.panel(one);

    CHECK(panel->followsCurrentStage() && !panel->isPinned() && panel->target() == targetOf(a), "the oldest viewport of the current stage");
    CHECK(samplesOf(panel) != nullptr, "with its renderer's rows");
    use(b);
    CHECK(panel->target() == targetOf(b) && !samplesOf(panel), "the one used last, with other rows");
    b->setRenderer(kEmbree);
    CHECK(samplesOf(panel) != nullptr, "another renderer's rows once it switches");
    f.stages.setCurrentStage(two);
    CHECK(panel->currentStage() == two && panel->target() == targetOf(c), "the current stage's");
    c->toggleView(false);
    const auto* note = panel->findChild<QLabel*>(QStringLiteral("viewportRendererNote"));
    CHECK(panel->target() == Target{} && note && !samplesOf(panel), "none open on the stage: it says so");
    c->toggleView(true);
    CHECK(panel->target() == targetOf(c) && samplesOf(panel), "and shows it once it's open again");

    // One made for a stage that isn't the current one shows that stage.
    ViewportRendererViewPanel* other = f.panel(one);
    CHECK(!other->followsCurrentStage() && other->target() == targetOf(b), "a panel for another stage stays on that stage");
}

USDCC_TEST(viewport_renderer_panel_pinned) {
    Fixture f;
    const StageRefPtr one = f.stages.createStage();
    const StageRefPtr two = f.stages.createStage();
    f.stages.setCurrentStage(one);
    ViewportViewPanel* a = f.viewport(one, kEmbree, "a");
    ViewportViewPanel* b = f.viewport(one, kEmbree, "b");
    a->hydraWindow()->setLayers({ViewportLayer{.id = "1", .renderer = kStorm}, ViewportLayer{.id = "2", .renderer = kEmbree}});
    ViewportRendererViewPanel* panel = f.panel(one);
    QComboBox* showing = showingOf(panel);

    CHECK(showing && showing->count() == 5, "the one used last, two viewports and two layers (%d)", showing ? showing->count() : 0);
    if (!showing || showing->count() != 5) return;
    CHECK(showing->itemText(1).startsWith(QStringLiteral("Viewport 1")) && showing->itemText(4).startsWith(QStringLiteral("Viewport 2")),
          "viewports of one title are numbered");

    // The layer on top, second in the list after its viewport.
    pick(panel, 2);
    CHECK(panel->isPinned() && panel->target() == targetOf(a, "2") && !panel->followsCurrentStage(), "a layer is picked");
    use(b);
    f.stages.setCurrentStage(two);
    CHECK(panel->target() == targetOf(a, "2") && panel->currentStage() == one, "and stays, whatever is used");
    samplesOf(panel)->setValue(7);
    const ViewportLayer* layer = a->hydraWindow()->layer("2");
    CHECK(layer && layer->settings.contains(kAoSamples) && a->rendererOverrides().empty() && b->rendererOverrides().empty(),
          "an edit is the layer's alone");

    // Hidden, it can still be edited; removed, its viewport's own renderer is next.
    a->hydraWindow()->editLayer("2", [](ViewportLayer& l) { l.enabled = false; });
    CHECK(panel->target() == targetOf(a, "2"), "a hidden layer stays");
    a->hydraWindow()->removeLayer("2");
    CHECK(panel->isPinned() && panel->target() == targetOf(a) && !panel->isClosed(), "a removed one gives way to its viewport");
    a->hydraWindow()->setLayers({ViewportLayer{.id = "2", .renderer = kStorm}});
    CHECK(panel->target() == targetOf(a), "also when another gets its id");

    // Another stage in the picked viewport: the panel goes along.
    a->setStage(two);
    CHECK(panel->isPinned() && panel->currentStage() == two && panel->target() == targetOf(a), "it goes along with the viewport");
    a->setStage(one);

    // Closed, then deleted.
    a->toggleView(false);
    CHECK(!panel->isPinned() && panel->target() == targetOf(b), "closed: the one used last");
    a->toggleView(true);
    CHECK(panel->isPinned() && panel->target() == targetOf(a), "open again: back on it");
    a->deleteDockWidget();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(!panel->isPinned() && panel->followsCurrentStage() && panel->currentStage() == two, "deleted: the current stage's again");
    CHECK(panel->target() == Target{}, "which no viewport shows");

    // Last Used Viewport, picked, follows again too.
    panel->setTarget({b->id(), {}});
    CHECK(panel->isPinned() && panel->currentStage() == one && !panel->followsCurrentStage(), "a viewport is picked");
    pick(panel, 0);
    CHECK(!panel->isPinned() && panel->followsCurrentStage() && panel->currentStage() == two, "and let go");
    panel->setTarget({b->id(), "none"});
    CHECK(!panel->isPinned(), "a layer that isn't there can't be picked");
}

USDCC_TEST(viewport_renderer_panel_shown_for) {
    Fixture f;
    const StageRefPtr stage = f.stages.createStage();
    ViewportViewPanel* a = f.viewport(stage, kEmbree, "a");
    ViewportViewPanel* b = f.viewport(stage, kEmbree, "b");
    a->hydraWindow()->setLayers({ViewportLayer{.id = "1", .renderer = kEmbree}});
    CHECK(!a->showRendererSettings(), "nothing opens one without a hook");

    int opened = 0;
    ViewportRendererViewPanel::setOpenHook([&](const StageRefPtr& of) {
        ++opened;
        return f.docked(of, QStringLiteral("opened%1").arg(opened));
    });
    struct HookCleared {
        ~HookCleared() { ViewportRendererViewPanel::setOpenHook({}); }
    } cleared;

    ViewportRendererViewPanel* first = a->showRendererSettings();
    CHECK(first && opened == 1 && first->target() == targetOf(a) && !first->isPinned(), "one is opened, which follows");
    CHECK(b->showRendererSettings() == first && opened == 1 && first->target() == targetOf(b) && !first->isPinned(),
          "and shows the viewport whose menu is used next");
    CHECK(a->showRendererSettings("1") == first && opened == 1 && first->target() == targetOf(a, "1"), "a layer goes in the one that follows");
    ViewportRendererViewPanel* second = a->showRendererSettings();
    CHECK(second && second != first && opened == 2 && first->target() == targetOf(a, "1"), "which then keeps it: another is opened");
    CHECK(a->showRendererSettings("1") == first && opened == 2, "one that shows it already is brought forward");
    CHECK(!a->showRendererSettings("none") && opened == 2, "no layer, no panel");
    first->toggleView(false);
    second->toggleView(false);
    CHECK(a->showRendererSettings("1") != first && opened == 3, "a closed one isn't used");
}

USDCC_TEST(viewport_renderer_panel_without_stage) {
    Fixture f;
    ViewportViewPanel* viewport = f.viewport(nullptr, kEmbree, "a");
    ViewportRendererViewPanel* panel = f.panel(nullptr);
    CHECK(panel->followsCurrentStage() && panel->target() == targetOf(viewport) && samplesOf(panel), "a viewport without a stage has settings too");
    const StageRefPtr stage = f.stages.createStage();
    viewport->setStage(stage);
    CHECK(panel->currentStage() == stage && panel->target() == targetOf(viewport), "and with the first stage opened");
}

USDCC_TEST(viewport_renderer_panel_kept) {
    Fixture f;
    const StageRefPtr stage = f.stages.createStage();
    ViewportViewPanel* a = f.viewport(stage, kEmbree, "a");
    ViewportViewPanel* b = f.viewport(stage, kEmbree, "b");
    const std::vector<ViewportLayer> layers{ViewportLayer{.id = "1", .renderer = kStorm}};
    b->hydraWindow()->setLayers(layers);
    ViewportRendererViewPanel* panel = f.panel(stage);
    CHECK(panel->saveSessionState().isEmpty(), "nothing to keep on the one used last");
    panel->setTarget({b->id(), "1"});

    const std::unique_ptr<usdcc::ui::ViewPanel> copy(panel->duplicate());
    CHECK(static_cast<ViewportRendererViewPanel*>(copy.get())->target() == targetOf(b, "1") && !copy->followsCurrentStage(),
          "a duplicate stays on it too");

    const QJsonObject state = panel->saveSessionState();
    CHECK(state.value(QStringLiteral("viewport")).toString() == QStringLiteral("b") &&
              state.value(QStringLiteral("layer")).toString() == QStringLiteral("1"),
          "a session has the viewport and the layer");
    ViewportRendererViewPanel* restored = f.panel(stage);
    // As while a session loads: the viewport gets its layers afterwards.
    b->hydraWindow()->setLayers({});
    restored->restoreSessionState(state);
    b->hydraWindow()->setLayers(layers);
    QCoreApplication::processEvents();
    CHECK(restored->target() == targetOf(b, "1"), "and brings them back");
    ViewportRendererViewPanel* gone = f.panel(stage);
    gone->restoreSessionState({{QStringLiteral("viewport"), QStringLiteral("elsewhere")}});
    QCoreApplication::processEvents();
    CHECK(!gone->isPinned() && gone->target() == targetOf(a), "a viewport that isn't there is left");
}
