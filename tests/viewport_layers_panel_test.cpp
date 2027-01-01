// The Viewport Layers panel (docs/in-progress/VIEWPORT_LAYERS.md §6): whose layers it shows as
// the current stage changes and viewports are used, picked, closed and deleted, which panel Edit
// Layers brings up, a duplicate and a session. Its fields are viewport_layers_test's.
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/tools/tool_set.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_layers_view_panel.h"
#include "usdcc/usd/viewport_renderer_view_panel.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <DockManager.h>

#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QEvent>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>

#include <memory>
#include <string>
#include <vector>

using usdcc::usd::StageRefPtr;
using usdcc::usd::ViewportLayer;
using usdcc::usd::ViewportLayersViewPanel;
using usdcc::usd::ViewportRendererViewPanel;
using usdcc::usd::ViewportViewPanel;
using Target = usdcc::usd::ViewportLayersViewPanel::Target;

namespace {
const PXR_NS::TfToken kStorm("HdStormRendererPlugin");

struct Fixture {
    TestSettings settings;
    usdcc::usd::StageManager stages;
    std::shared_ptr<usdcc::tools::ToolSet> tools = std::make_shared<usdcc::tools::ToolSet>();
    QMainWindow window;  // never shown: a viewport on screen would want OpenGL
    ads::CDockManager* docks = new ads::CDockManager(&window);
    std::vector<std::unique_ptr<ViewportLayersViewPanel>> shown;

    // With one layer, "1" in every viewport, of the name given.
    ViewportViewPanel* viewport(const StageRefPtr& stage, const char* layer) {
        auto* made = new ViewportViewPanel(&stages, stage, tools, nullptr);
        made->setObjectName(QString::fromLatin1(layer));
        made->hydraWindow()->setLayers({ViewportLayer{.id = "1", .name = layer, .renderer = kStorm}});
        docks->addDockWidget(ads::LeftDockWidgetArea, made);
        return made;
    }
    // On screen by itself, as it follows only while it can be seen.
    ViewportLayersViewPanel* panel(const StageRefPtr& stage) {
        shown.push_back(std::make_unique<ViewportLayersViewPanel>(&stages, stage));
        shown.back()->show();
        return shown.back().get();
    }
};

Target targetOf(const ViewportViewPanel* viewport) { return {viewport->id(), {}}; }

// As a click in it does, but for the focus.
void use(ViewportViewPanel* viewport) { Q_EMIT viewport->hydraWindow()->pressed(); }

QListWidget* listOf(const ViewportLayersViewPanel* panel) { return panel->findChild<QListWidget*>(QStringLiteral("layersList")); }

// The layer on top, by its name.
QString topOf(const ViewportLayersViewPanel* panel) { return listOf(panel)->item(0)->text(); }
}  // namespace

USDCC_TEST(viewport_layers_panel_follows) {
    Fixture f;
    const StageRefPtr one = f.stages.createStage();
    const StageRefPtr two = f.stages.createStage();
    f.stages.setCurrentStage(one);
    ViewportViewPanel* a = f.viewport(one, "a");
    ViewportViewPanel* b = f.viewport(one, "b");
    ViewportViewPanel* c = f.viewport(two, "c");
    ViewportLayersViewPanel* panel = f.panel(one);

    CHECK(panel->followsCurrentStage() && !panel->isPinned() && panel->target() == targetOf(a) && topOf(panel) == "a",
          "it follows the current stage from the start");
    f.stages.setCurrentStage(two);
    CHECK(panel->currentStage() == two && panel->target() == targetOf(c) && topOf(panel) == "c", "and shows the next one's layers");
    f.stages.setCurrentStage(one);
    listOf(panel)->setCurrentRow(1);
    use(b);
    CHECK(panel->target() == targetOf(b) && topOf(panel) == "b" && listOf(panel)->currentRow() == 0,
          "the viewport used last, with its top layer picked");

    // An edit is for the viewport shown, though both have a layer "1".
    auto* name = panel->findChild<QLineEdit*>(QStringLiteral("layerName"));
    name->setText("edited");
    Q_EMIT name->textEdited("edited");
    CHECK(b->hydraWindow()->layer("1")->name == "edited" && a->hydraWindow()->layer("1")->name == "a", "an edit is its alone");

    a->toggleView(false);
    b->toggleView(false);
    const auto* note = panel->findChild<QLabel*>(QStringLiteral("viewportLayersNote"));
    CHECK(panel->target() == Target{} && note && !note->isHidden() && !listOf(panel)->isVisible(), "none open on the stage: it says so");
    a->toggleView(true);
    CHECK(topOf(panel) == "a" && note->isHidden() && listOf(panel)->isVisible(), "and shows it once it's open again");

    ViewportLayersViewPanel* other = f.panel(two);
    CHECK(!other->followsCurrentStage() && topOf(other) == "c", "a panel for another stage stays on that stage");
}

USDCC_TEST(viewport_layers_panel_pinned) {
    Fixture f;
    const StageRefPtr one = f.stages.createStage();
    const StageRefPtr two = f.stages.createStage();
    f.stages.setCurrentStage(one);
    ViewportViewPanel* a = f.viewport(one, "a");
    ViewportViewPanel* b = f.viewport(one, "b");
    ViewportLayersViewPanel* panel = f.panel(one);
    auto* showing = panel->findChild<QComboBox*>(QStringLiteral("viewportLayersShowing"));
    CHECK(showing && showing->count() == 3, "the one used last and two viewports, without their layers (%d)", showing ? showing->count() : 0);
    if (!showing || showing->count() != 3) return;

    showing->setCurrentIndex(1);
    Q_EMIT showing->activated(1);
    use(b);
    f.stages.setCurrentStage(two);
    CHECK(panel->isPinned() && !panel->followsCurrentStage() && panel->currentStage() == one && topOf(panel) == "a",
          "a viewport that is picked stays, whatever is used");

    const std::unique_ptr<usdcc::ui::ViewPanel> copy(panel->duplicate());
    CHECK(static_cast<ViewportLayersViewPanel*>(copy.get())->target() == targetOf(a) && !copy->followsCurrentStage(),
          "a duplicate stays on it too");
    ViewportLayersViewPanel* restored = f.panel(two);
    restored->restoreSessionState(panel->saveSessionState());
    CHECK(restored->isPinned() && restored->target() == targetOf(a), "and a session brings it back");

    a->deleteDockWidget();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(!panel->isPinned() && panel->followsCurrentStage() && panel->currentStage() == two, "deleted: the current stage's again");
}

USDCC_TEST(viewport_layers_panel_shown_for) {
    Fixture f;
    const StageRefPtr stage = f.stages.createStage();
    ViewportViewPanel* a = f.viewport(stage, "a");
    ViewportViewPanel* b = f.viewport(stage, "b");
    CHECK(!a->showLayersPanel(), "nothing opens one without a hook");

    // A Viewport Renderer panel on the same viewport isn't taken for one.
    auto* settings = new ViewportRendererViewPanel(&f.stages, stage);
    settings->setObjectName(QStringLiteral("settings"));
    f.docks->addDockWidget(ads::RightDockWidgetArea, settings);
    int opened = 0;
    ViewportLayersViewPanel::setOpenHook([&](const StageRefPtr& of) {
        auto* made = new ViewportLayersViewPanel(&f.stages, of);
        made->setObjectName(QStringLiteral("opened%1").arg(++opened));
        f.docks->addDockWidget(ads::RightDockWidgetArea, made);
        return made;
    });
    struct HookCleared {
        ~HookCleared() { ViewportLayersViewPanel::setOpenHook({}); }
    } cleared;

    // populateOptionsMenu() is protected: reached through a subclass.
    struct Opener : ViewportViewPanel {
        static void populate(ViewportViewPanel* p, QMenu* m) { (p->*(&Opener::populateOptionsMenu))(m); }
    };
    QMenu menu;
    Opener::populate(a, &menu);
    auto* edit = menu.findChild<QAction*>(QStringLiteral("editLayers"));
    CHECK(edit != nullptr, "Edit Layers is in the viewport's menu");
    if (!edit) return;
    edit->trigger();
    CHECK(opened == 1, "and opens one");
    ViewportLayersViewPanel* first = a->showLayersPanel();
    CHECK(first && opened == 1 && first->target() == targetOf(a) && !first->isPinned() && first->followsCurrentStage(),
          "one at a time, which follows");
    CHECK(b->showLayersPanel() == first && opened == 1 && first->target() == targetOf(b) && !first->isPinned(),
          "and shows the viewport whose menu is used next");
    first->setTarget(targetOf(a));
    ViewportLayersViewPanel* second = b->showLayersPanel();
    CHECK(second && second != first && opened == 2 && first->target() == targetOf(a), "one that was picked keeps it: another is opened");
}
