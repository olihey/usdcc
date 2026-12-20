// A view panel's options: the menu, or a panel of its own in a popup. Either can be pinned in
// a column on the panel's left, a menu as widgets, kept current, and remembered across a restart.
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/ui/options_menu_view.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/usd/stage_manager.h"

#include <DockManager.h>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QPushButton>
#include <QRadioButton>
#include <QTemporaryDir>
#include <QToolButton>
#include <QVBoxLayout>

#include <memory>

using usdcc::ui::ViewPanel;

namespace {
void settle() {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 80) QApplication::processEvents();
}

// A panel with the kinds of entries panels' menus have: an option kept by the panel, a
// group of one choice, and an action. And an options panel, when asked to have one.
class TestPanel : public ViewPanel {
public:
    TestPanel(usdcc::usd::StageManager* stages, bool withOptions) : ViewPanel(stages, nullptr, QStringLiteral("Test")), m_withOptions(withOptions) {
        auto* container = new QWidget(this);
        auto* layout = new QVBoxLayout(container);
        auto* toolbar = new QWidget(container);
        auto* toolbarLayout = new QHBoxLayout(toolbar);
        addPanelControls(toolbarLayout);
        layout->addWidget(toolbar);
        content = new QLabel(QStringLiteral("content"), container);
        layout->addWidget(content, 1);
        setContentWidget(container);
        flag = new QAction(QStringLiteral("Show Hidden"), this);
        flag->setCheckable(true);
        refreshStageCombo();
    }
    ViewPanel* duplicate(QWidget*) const override { return new TestPanel(stageManager(), m_withOptions); }
    QToolButton* optionsButton() const { return findChild<QToolButton*>(QStringLiteral("panelMenuButton")); }

    QLabel* content = nullptr;
    QLabel* options = nullptr;
    QAction* flag = nullptr;
    QString renderer = QStringLiteral("Storm");
    QString camera = QStringLiteral("Persp");
    int refreshes = 0;
    int newCameras = 0;

protected:
    void populateOptionsMenu(QMenu* menu) override {
        menu->addAction(flag);
        QMenu* renderers = menu->addMenu(QStringLiteral("Renderer"));
        auto* group = new QActionGroup(renderers);
        for (const QString& name : {QStringLiteral("Storm"), QStringLiteral("Embree")}) {
            QAction* action = renderers->addAction(name);
            action->setCheckable(true);
            action->setChecked(name == renderer);
            group->addAction(action);
            connect(action, &QAction::triggered, this, [this, name]() { renderer = name; });
        }
        // A choice with a separator in it, then entries that aren't part of it.
        QMenu* cameras = menu->addMenu(QStringLiteral("Camera"));
        auto* cameraGroup = new QActionGroup(cameras);
        for (const QString& name : {QStringLiteral("Persp"), QStringLiteral("Top"), QStringLiteral("shotCam")}) {
            if (name == "shotCam") cameras->addSeparator();
            QAction* action = cameras->addAction(name);
            action->setCheckable(true);
            action->setChecked(name == camera);
            cameraGroup->addAction(action);
            connect(action, &QAction::triggered, this, [this, name]() { camera = name; });
        }
        cameras->addSeparator();
        cameras->addAction(QStringLiteral("New Camera"), this, [this]() { ++newCameras; });
        // Two choices in one submenu: neither is the submenu's.
        QMenu* two = menu->addMenu(QStringLiteral("Two"));
        for (const QString& name : {QStringLiteral("First"), QStringLiteral("Second")}) {
            QAction* action = two->addAction(name);
            action->setCheckable(true);
            (new QActionGroup(two))->addAction(action);
        }
        menu->addSeparator();
        menu->addAction(QStringLiteral("Refresh"), this, [this]() { ++refreshes; });
    }
    QWidget* createOptionsPanel() override {
        if (!m_withOptions) return nullptr;
        options = new QLabel(QStringLiteral("options"));
        options->setObjectName(QStringLiteral("testOptions"));
        return options;
    }

private:
    bool m_withOptions;
};

struct Window {
    QMainWindow window;
    ads::CDockManager* docks = new ads::CDockManager(&window);
    TestPanel* panel;

    Window(usdcc::usd::StageManager* stages, bool withOptions) {
        panel = new TestPanel(stages, withOptions);
        panel->setObjectName(withOptions ? QStringLiteral("withOptions") : QStringLiteral("withMenu"));
        docks->addDockWidget(ads::CenterDockWidgetArea, panel);
        window.resize(800, 500);
        window.show();
        settle();
    }
};

template <typename T>
T* entry(ViewPanel* panel, const QString& text) {
    if (!panel->pinnedMenu()) return nullptr;
    for (T* widget : panel->pinnedMenu()->findChildren<T*>()) {
        if (widget->text() == text && widget->isVisible()) return widget;
    }
    return nullptr;
}

// The pinned drop-down for a submenu of one choice, by its title.
QComboBox* choice(ViewPanel* panel, const QString& title) {
    if (!panel->pinnedMenu()) return nullptr;
    for (QComboBox* combo : panel->pinnedMenu()->findChildren<QComboBox*>(QStringLiteral("optionsChoice"))) {
        if (combo->accessibleName() == title && combo->isVisible()) return combo;
    }
    return nullptr;
}

QString chosen(ViewPanel* panel, const QString& title) {
    QComboBox* combo = choice(panel, title);
    return combo ? combo->currentText() : QStringLiteral("(no drop-down)");
}

// As picking it from the open list does.
void choose(QComboBox* combo, const QString& text) {
    const int index = combo->findText(text);
    combo->setCurrentIndex(index);
    Q_EMIT combo->activated(index);
}

struct Scale {
    QTemporaryDir temp;
    usdcc::ui::UiScaleController controller{*static_cast<QApplication*>(QCoreApplication::instance()), temp.filePath(QStringLiteral("ui.ini"))};
};
}  // namespace

USDCC_TEST(view_panel_pinned_menu) {
    TestSettings settings;
    Scale scale;
    usdcc::usd::StageManager stages;
    {
        Window w(&stages, false);
        TestPanel* panel = w.panel;
        CHECK(!panel->hasOptionsPanel() && !panel->isOptionsPinned() && !panel->pinnedMenu(), "a menu, not pinned, at first");
        CHECK(panel->contentWidget() && panel->contentWidget()->isAncestorOf(panel->content), "the content is still the content");

        panel->setOptionsPinned(true);
        settle();
        CHECK(panel->isOptionsPinned() && panel->pinnedMenu() && panel->pinnedMenu()->isVisible(), "pinned, the menu shows beside the panel");
        CHECK(!panel->optionsButton()->isVisible(), "and the options button is hidden");
        CHECK(panel->pinnedMenu()->mapTo(panel, QPoint(0, 0)).x() < panel->content->mapTo(panel, QPoint(0, 0)).x(), "on the left");

        QCheckBox* hidden = entry<QCheckBox>(panel, "Show Hidden");
        QComboBox* renderers = choice(panel, "Renderer");
        QPushButton* refresh = entry<QPushButton>(panel, "Refresh");
        CHECK(hidden && !hidden->isChecked(), "an option is a checkbox");
        CHECK(renderers && renderers->count() == 2 && renderers->itemText(1) == "Embree" && renderers->currentText() == "Storm",
              "a submenu of one choice is a drop-down, showing the chosen one");
        CHECK(renderers && renderers->parentWidget()->findChild<QLabel*>(QStringLiteral("optionsChoiceTitle")) &&
                  renderers->parentWidget()->findChild<QLabel*>(QStringLiteral("optionsChoiceTitle"))->text() == "Renderer",
              "beside its title");
        CHECK(refresh != nullptr, "an action is a button");
        CHECK(!entry<QPushButton>(panel, "Pin to Side"), "and pinning isn't one of them");
        if (!hidden || !renderers || !refresh) return;

        // Using them does what the menu would. Each use builds them again, so they're looked up again.
        hidden->click();
        settle();
        CHECK(panel->flag->isChecked(), "ticking an option sets it");
        renderers = choice(panel, "Renderer");
        if (!renderers) return;
        choose(renderers, "Embree");
        settle();
        CHECK(panel->renderer == "Embree", "choosing in the drop-down chooses: %s", qPrintable(panel->renderer));
        CHECK(chosen(panel, "Renderer") == "Embree", "and shows it chosen: %s", qPrintable(chosen(panel, "Renderer")));
        refresh = entry<QPushButton>(panel, "Refresh");
        if (!refresh) return;
        refresh->click();
        settle();
        CHECK(panel->refreshes == 1, "a button runs its action");

        // A submenu with a choice and more: a drop-down, the rest below it.
        QComboBox* cameras = choice(panel, "Camera");
        QPushButton* newCamera = entry<QPushButton>(panel, "New Camera");
        CHECK(cameras && cameras->count() == 4 && cameras->currentText() == "Persp" && cameras->itemText(3) == "shotCam",
              "a submenu's choice is a drop-down beside its other entries, with its separator");
        CHECK(!entry<QRadioButton>(panel, "Persp"), "not radio buttons too");
        CHECK(newCamera && cameras && newCamera->mapTo(panel, QPoint(0, 0)).y() > cameras->mapTo(panel, QPoint(0, 0)).y(),
              "and the others are below it");
        CHECK(!choice(panel, "Two") && entry<QRadioButton>(panel, "First") && entry<QRadioButton>(panel, "Second"),
              "a submenu of two choices stays a group");
        if (!cameras || !newCamera) return;
        choose(cameras, "shotCam");
        settle();
        CHECK(panel->camera == "shotCam" && chosen(panel, "Camera") == "shotCam", "one after the separator is chosen: %s", qPrintable(panel->camera));
        newCamera = entry<QPushButton>(panel, "New Camera");
        if (newCamera) newCamera->click();
        settle();
        CHECK(panel->newCameras == 1, "and the button below runs its action");

        // Changes from elsewhere.
        panel->flag->setChecked(false);
        settle();
        CHECK(entry<QCheckBox>(panel, "Show Hidden") && !entry<QCheckBox>(panel, "Show Hidden")->isChecked(), "an option set elsewhere shows at once");
        panel->renderer = QStringLiteral("Storm");
        settle();
        CHECK(chosen(panel, "Renderer") == "Embree", "state the panel keeps doesn't show until it says so");
        if (!panel->pinnedMenu()) return;
        const int before = panel->pinnedMenu()->rebuildCount();
        panel->notifyOptionsChanged();
        panel->notifyOptionsChanged();
        settle();
        CHECK(chosen(panel, "Renderer") == "Storm", "and then does: %s", qPrintable(chosen(panel, "Renderer")));
        CHECK(panel->pinnedMenu()->rebuildCount() == before + 1, "built once for both: %d", panel->pinnedMenu()->rebuildCount() - before);

        panel->setOptionsPinned(false);
        settle();
        CHECK(!panel->isOptionsPinned() && !panel->pinnedMenu() && panel->optionsButton()->isVisible(), "unpinned, the options button is back");
        panel->setOptionsPinned(true);
    }
    {
        Window w(&stages, false);
        CHECK(w.panel->isOptionsPinned() && w.panel->pinnedMenu() && w.panel->pinnedMenu()->isVisible(), "pinned again after a restart");
        CHECK(!w.panel->optionsButton()->isVisible(), "without the options button");
        auto* unpin = w.panel->findChild<QToolButton*>(QStringLiteral("unpinOptions"));
        CHECK(unpin && unpin->isVisible(), "with a way to unpin it in the column");
        if (unpin) unpin->click();
        settle();
        CHECK(!w.panel->isOptionsPinned() && w.panel->optionsButton()->isVisible(), "which does, and brings the options button back");
    }
    {
        Window w(&stages, false);
        CHECK(!w.panel->isOptionsPinned(), "and stays unpinned after a restart");
    }
}

USDCC_TEST(view_panel_options_panel) {
    TestSettings settings;
    Scale scale;
    usdcc::usd::StageManager stages;
    {
        Window w(&stages, true);
        TestPanel* panel = w.panel;
        CHECK(panel->hasOptionsPanel(), "it has an options panel");
        CHECK(panel->options && !panel->options->isVisible(), "not shown at first");

        panel->optionsButton()->click();  // a menu would block here, until closed
        settle();
        QWidget* popup = panel->optionsPopup();
        CHECK(popup && popup->isVisible() && popup->isAncestorOf(panel->options) && panel->options->isVisible(), "the button opens it in a popup");
        CHECK(!panel->isOptionsPinned(), "not pinned");

        auto* pin = popup ? popup->findChild<QToolButton*>(QStringLiteral("pinOptions")) : nullptr;
        CHECK(pin != nullptr, "the popup can pin it");
        if (!pin) return;
        pin->click();
        settle();
        CHECK(panel->isOptionsPinned() && !popup->isVisible(), "pinned, the popup goes");
        CHECK(panel->options->isVisible() && !popup->isAncestorOf(panel->options), "and it's beside the panel");
        CHECK(!panel->pinnedMenu(), "itself, not the menu");
        CHECK(panel->options->mapTo(panel, QPoint(0, 0)).x() < panel->content->mapTo(panel, QPoint(0, 0)).x(), "on the left");

        CHECK(!panel->optionsButton()->isVisible(), "with the options button hidden");

        auto* unpin = panel->findChild<QToolButton*>(QStringLiteral("unpinOptions"));
        CHECK(unpin && unpin->isVisible(), "the column can unpin it");
        if (!unpin) return;
        unpin->click();
        settle();
        CHECK(!panel->isOptionsPinned() && !panel->options->isVisible() && panel->optionsButton()->isVisible(), "and does, with the options button back");
        panel->optionsButton()->click();
        settle();
        CHECK(panel->optionsPopup()->isVisible() && panel->options->isVisible(), "and then opens the popup again");
        panel->optionsPopup()->close();
    }
}
