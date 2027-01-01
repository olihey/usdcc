// The Variant Editor (docs/done/VARIANT_EDITOR.md): the Attribute Editor's set rows, the
// panel with its opinion tree and the set it shows, and variant edit mode as the panels show
// it. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/attributes_view_panel.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/properties/property_row.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usd_prim_tree_model.h"
#include "usdcc/usd/variant_actions.h"
#include "usdcc/usd/variant_editor_view_panel.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/variantSets.h>

#include <DockManager.h>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSplitter>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUndoStack>

#include <functional>
#include <memory>

using usdcc::usd::AttributesViewPanel;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
using usdcc::usd::VariantEditorViewPanel;
using usdcc::usd::properties::PropertyRow;
namespace actions = usdcc::usd::variant_actions;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
const SdfPath kChair("/Chair");
const SdfPath kSeat("/Chair/Seat");

// At least 150 ms (past the panels' refresh delay, DeferredRefresh::kDelayMs), then on
// until a pass of the event loop finds little to do. A queued call (the + menu's Variant
// Set...) can run a modal dialog, a loop of its own, and what's posted meanwhile, such as the
// panel's rebuild, only runs on the next pass: a fixed wait could end before it, as it did on
// Linux CI after a slow test.
void settle() {
    QElapsedTimer timer;
    timer.start();
    QElapsedTimer pass;
    do {
        pass.start();
        QApplication::processEvents();
    } while ((timer.elapsed() < 150 || pass.elapsed() > 5) && timer.elapsed() < 5000);
}

// Answers the name dialog that opens next with these names.
void answerNames(std::vector<QString> names) {
    auto* poll = new QTimer(qApp);
    poll->setInterval(5);
    QObject::connect(poll, &QTimer::timeout, qApp, [poll, names]() {
        QWidget* modal = QApplication::activeModalWidget();
        if (!modal || modal->objectName() != QStringLiteral("variantNameDialog")) return;
        poll->stop();
        poll->deleteLater();
        const QList<QLineEdit*> edits = modal->findChildren<QLineEdit*>();
        for (std::size_t i = 0; i < names.size() && int(i) < edits.size(); ++i) edits[int(i)]->setText(names[i]);
        modal->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
    });
    poll->start();
}

// The poll comes back so that it can be stopped when no question came.
QTimer* answerQuestion(QMessageBox::StandardButton answer, bool* asked = nullptr) {
    auto* poll = new QTimer(qApp);
    poll->setInterval(5);
    QObject::connect(poll, &QTimer::timeout, qApp, [poll, answer, asked]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box) return;
        poll->stop();
        poll->deleteLater();
        if (asked) *asked = true;
        box->button(answer)->click();
    });
    poll->start();
    return poll;
}

PropertyRow* rowLabelled(QWidget& panel, const QString& label) {
    for (auto* row : panel.findChildren<PropertyRow*>()) {
        if (row->labelText() == label && row->isVisibleTo(&panel)) return row;
    }
    return nullptr;
}

// By property path: the Bounding Volume section has a Size row too.
PropertyRow* rowOf(QWidget& panel, const QString& path) {
    for (auto* row : panel.findChildren<PropertyRow*>()) {
        if (row->propertyPath() == path && row->isVisibleTo(&panel)) return row;
    }
    return nullptr;
}

QStringList listTexts(QListWidget* list) {
    QStringList texts;
    for (int i = 0; i < list->count(); ++i) texts << list->item(i)->text();
    return texts;
}

QTreeWidgetItem* treeRow(QTreeWidget* tree, const QString& name) {
    const QList<QTreeWidgetItem*> found = tree->findItems(name, Qt::MatchExactly | Qt::MatchRecursive, 0);
    return found.isEmpty() ? nullptr : found.front();
}

struct Scene {
    // Its own, as UI tests have: one left behind would stand in for a later test's.
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale{*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini"))};
    UsdStageRefPtr usd = UsdStage::CreateInMemory();
    std::unique_ptr<StageManager> manager = std::make_unique<StageManager>();
    std::shared_ptr<UndoManager> undo = std::make_shared<UndoManager>();
    StageRefPtr stage;
    Scene() {
        QStandardPaths::setTestModeEnabled(true);
        usd->DefinePrim(kChair, TfToken("Xform"));
        usd->DefinePrim(kSeat, TfToken("Cube"));
        usd->DefinePrim(SdfPath("/Table"), TfToken("Cube"));
        stage = manager->adoptStage(usd);
    }
    ~Scene() { QStandardPaths::setTestModeEnabled(false); }
    SdfLayerHandle root() const { return usd->GetRootLayer(); }
    UsdVariantSet look() const { return usd->GetPrimAtPath(kChair).GetVariantSet("look"); }
    void addLook() {
        actions::addSet(*undo, stage, kChair, "look", "red");
        actions::addVariant(*undo, stage, kChair, "look", "blue");
    }
    // On screen by itself, showing the nearest set to the selected prim.
    std::unique_ptr<VariantEditorViewPanel> editor() {
        auto panel = std::make_unique<VariantEditorViewPanel>(manager.get(), stage, undo);
        panel->show();
        settle();
        return panel;
    }
};

// A window the Variant Editors dock in, and the hook that opens them there, as the app has it.
struct Docks {
    Scene& scene;
    QMainWindow window;
    ads::CDockManager* manager = new ads::CDockManager(&window);
    int opened = 0;
    explicit Docks(Scene& s) : scene(s) {
        window.resize(1200, 700);
        window.show();
        VariantEditorViewPanel::setOpenHook([this](const StageRefPtr& stage) { return open(stage); });
    }
    ~Docks() { VariantEditorViewPanel::setOpenHook({}); }
    VariantEditorViewPanel* open(const StageRefPtr& stage) {
        auto* panel = new VariantEditorViewPanel(scene.manager.get(), stage, scene.undo);
        panel->setObjectName(QStringLiteral("variantEditor%1").arg(++opened));
        manager->addDockWidget(ads::RightDockWidgetArea, panel);
        return panel;
    }
};

// Picks an entry of the Set list, as the user does.
void pickSet(const VariantEditorViewPanel& panel, const QString& name) {
    const int index = panel.setCombo()->findText(name);
    panel.setCombo()->setCurrentIndex(index);
    Q_EMIT panel.setCombo()->activated(index);
}
}  // namespace

USDCC_TEST(variant_row_add_set_from_the_plus_menu) {
    Scene s;
    const Docks docks(s);
    AttributesViewPanel panel(s.manager.get(), s.stage, s.undo, QStringLiteral("Attributes"));
    s.manager->setSelectedPaths(s.stage, {kChair});
    panel.show();
    settle();
    CHECK(!rowLabelled(panel, QStringLiteral("Variant: look")), "no set yet");

    QAction* add = nullptr;
    for (auto* button : panel.findChildren<QToolButton*>()) {
        if (button->toolTip() != QStringLiteral("Add a composition arc")) continue;
        for (QAction* action : button->menu()->actions()) {
            if (action->text() == QStringLiteral("Variant Set...")) add = action;
        }
    }
    CHECK(add, "the + menu offers it");
    if (!add) return;
    answerNames({QStringLiteral("look"), QStringLiteral("red")});
    add->trigger();
    settle();
    CHECK(s.look().GetVariantSelection() == "red", "it's made, and selected");
    PropertyRow* row = rowLabelled(panel, QStringLiteral("Variant: look"));
    CHECK(row, "with a row");
    QToolButton* pencil = nullptr;
    QToolButton* more = nullptr;
    if (row) {
        for (auto* button : row->findChildren<QToolButton*>()) {
            if (button->toolTip() == QStringLiteral("Edit the variants of look")) pencil = button;
            if (button->toolTip() == QStringLiteral("Variant set actions")) more = button;
        }
    }
    CHECK(pencil && more, "with its pencil and actions");
    if (!pencil) return;

    pencil->click();
    settle();
    const QList<VariantEditorViewPanel*> editors = docks.window.findChildren<VariantEditorViewPanel*>();
    CHECK(editors.size() == 1, "the pencil opens the Variant Editor");
    if (editors.isEmpty()) return;
    CHECK(editors.front()->prim() == kChair && editors.front()->set() == "look", "on that set");
    CHECK(editors.front()->variantList()->count() == 1, "with its variants");
    pencil = nullptr;
    for (auto* button : rowLabelled(panel, QStringLiteral("Variant: look"))->findChildren<QToolButton*>()) {
        if (button->toolTip() == QStringLiteral("Edit the variants of look")) pencil = button;
    }
    CHECK(pencil, "the pencil again");
    if (pencil) pencil->click();
    settle();
    CHECK(docks.opened == 1, "one per set");
    panel.close();
}

USDCC_TEST(variant_panel_manages_variants) {
    Scene s;
    s.addLook();
    s.manager->setSelectedPaths(s.stage, {kChair});
    const auto panel = s.editor();
    QListWidget* list = panel->variantList();
    CHECK(list->count() == 2, "lists them");
    CHECK(listTexts(list).contains(QStringLiteral("red  (selected)")), "says which is selected");

    answerNames({QStringLiteral("green")});
    panel->addButton()->click();
    settle();
    CHECK(s.look().HasAuthoredVariant("green"), "Add");
    CHECK(list->selectedItems().size() == 1 && list->selectedItems().front()->text() == QStringLiteral("green"), "and it's selected");

    answerNames({QStringLiteral("lime")});
    panel->renameButton()->click();
    settle();
    CHECK(s.look().HasAuthoredVariant("lime") && !s.look().HasAuthoredVariant("green"), "Rename");

    answerNames({QStringLiteral("olive")});
    panel->duplicateButton()->click();
    settle();
    CHECK(s.look().HasAuthoredVariant("olive") && s.look().HasAuthoredVariant("lime"), "Duplicate");

    // Empty: no question.
    bool asked = false;
    panel->selectVariant("olive");
    QTimer* unasked = answerQuestion(QMessageBox::Cancel, &asked);
    panel->removeButton()->click();
    settle();
    CHECK(!s.look().HasAuthoredVariant("olive") && !asked, "Remove, unasked when it's empty");
    delete unasked;

    // Holding something: asked, and Cancel keeps it.
    s.stage->enterVariantEdit(kChair, "look", "lime");
    s.usd->GetPrimAtPath(kSeat).GetAttribute(TfToken("size")).Set(2.0);
    s.stage->exitVariantEdit();
    settle();
    panel->selectVariant("lime");
    bool asked2 = false;
    answerQuestion(QMessageBox::Cancel, &asked2);
    panel->removeButton()->click();
    settle();
    CHECK(asked2 && s.look().HasAuthoredVariant("lime"), "asked first when it holds opinions");
    answerQuestion(QMessageBox::Yes);
    panel->removeButton()->click();
    settle();
    CHECK(!s.look().HasAuthoredVariant("lime"), "and removed on yes");
}

USDCC_TEST(variant_panel_refuses_bad_names) {
    Scene s;
    s.addLook();
    s.manager->setSelectedPaths(s.stage, {kChair});
    const auto panel = s.editor();
    bool okEnabledForBad = true;
    bool okEnabledForTaken = true;
    auto* poll = new QTimer(qApp);
    poll->setInterval(5);
    QObject::connect(poll, &QTimer::timeout, qApp, [&, poll]() {
        QWidget* modal = QApplication::activeModalWidget();
        if (!modal || modal->objectName() != QStringLiteral("variantNameDialog")) return;
        poll->stop();
        poll->deleteLater();
        auto* edit = modal->findChild<QLineEdit*>();
        QPushButton* ok = modal->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
        edit->setText(QStringLiteral("not ok"));
        okEnabledForBad = ok->isEnabled();
        edit->setText(QStringLiteral("blue"));
        okEnabledForTaken = ok->isEnabled();
        modal->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Cancel)->click();
    });
    poll->start();
    panel->addButton()->click();
    settle();
    CHECK(!okEnabledForBad, "a name USD would refuse");
    CHECK(!okEnabledForTaken, "a name the set has");
}

USDCC_TEST(variant_edit_mode_from_the_panel) {
    Scene s;
    s.addLook();
    const UsdPrim seat = s.usd->GetPrimAtPath(kSeat);
    std::string file;
    s.root()->ExportToString(&file);
    auto editor = std::make_unique<VariantEditorViewPanel>(s.manager.get(), s.stage, s.undo);
    AttributesViewPanel panel(s.manager.get(), s.stage, s.undo, QStringLiteral("Attributes"));
    s.manager->setSelectedPaths(s.stage, {kSeat});
    editor->show();
    panel.show();
    settle();
    CHECK(!editor->banner()->isVisible(), "no banner before");
    CHECK(editor->editButton()->text() == QStringLiteral("Edit Variant"), "offers to enter");

    editor->selectVariant("blue");
    editor->editButton()->click();
    settle();
    CHECK(s.stage->variantEdit() && s.stage->variantEdit()->variant == "blue", "enters it");
    CHECK(s.look().GetVariantSelection() == "blue", "shown selected");
    CHECK(editor->banner()->isVisible(), "the banner says so");
    CHECK(editor->banner()->label()->text() == QStringLiteral("Editing look=blue on /Chair"), "in words");
    CHECK(editor->editButton()->text() == QStringLiteral("Exit Variant"), "the button leaves");
    CHECK(!editor->removeButton()->isEnabled() && !editor->renameButton()->isEnabled(), "it can't be removed while edited");
    std::string now;
    s.root()->ExportToString(&now);
    CHECK(now == file, "entering didn't touch the file");

    // The Attribute Editor authors into it, and the Variant Editor shows that.
    auto* banner = panel.findChild<usdcc::usd::VariantEditBanner*>();
    CHECK(banner && banner->isVisible(), "the panel's banner too");
    PropertyRow* size = rowOf(panel, QStringLiteral("/Chair/Seat.size"));
    CHECK(size && size->editor(), "the Seat's size row");
    if (size && size->editor()) Q_EMIT size->editor()->valueEdited(VtValue(4.0));
    settle();
    CHECK(s.root()->GetAttributeAtPath(SdfPath("/Chair{look=blue}Seat.size")), "its edit goes in the variant");
    QTreeWidgetItem* row = treeRow(editor->opinionTree(), QStringLiteral("size"));
    CHECK(row && row->text(1).contains(QStringLiteral("4")), "the tree shows it");

    // Outside it, the panel is read-only, and says so.
    s.manager->setSelectedPaths(s.stage, {SdfPath("/Table")});
    settle();
    PropertyRow* tableSize = rowOf(panel, QStringLiteral("/Table.size"));
    CHECK(tableSize && tableSize->editor()->isReadOnly(), "the row's read-only");
    CHECK(banner->label()->text().contains(QStringLiteral("/Table is outside it")), "and says why");

    // Removing it from the tree.
    QTreeWidget* tree = editor->opinionTree();
    row = treeRow(tree, QStringLiteral("size"));
    CHECK(row, "the opinion");
    if (row) Q_EMIT tree->itemClicked(row, 2);
    settle();
    CHECK(!s.root()->GetAttributeAtPath(SdfPath("/Chair{look=blue}Seat.size")), "× removes it");
    CHECK(!s.root()->GetPrimAtPath(SdfPath("/Chair{look=blue}Seat")), "and the over it leaves");

    editor->editButton()->click();
    settle();
    CHECK(!s.stage->variantEdit() && !editor->banner()->isVisible() && !banner->isVisible(), "Exit Variant leaves");
    CHECK(s.look().GetVariantSelection() == "red", "and the authored selection's back");

    // The last Variant Editor going leaves too.
    editor->selectVariant("blue");
    editor->editButton()->click();
    settle();
    CHECK(s.stage->variantEdit().has_value(), "in again");
    editor.reset();
    CHECK(!s.stage->variantEdit() && s.look().GetVariantSelection() == "red", "it left");
    panel.close();
}

USDCC_TEST(variant_panel_follows_the_combo_and_undo) {
    Scene s;
    s.addLook();
    s.manager->setSelectedPaths(s.stage, {kChair});
    const auto panel = s.editor();
    panel->selectVariant("red");
    panel->editButton()->click();
    settle();
    usdcc::usd::prim_actions::setVariant(*s.undo, s.stage, kChair, "look", "blue");
    settle();
    CHECK(s.stage->variantEdit()->variant == "blue", "the combo moved the mode");
    CHECK(panel->variantList()->selectedItems().front()->text() == QStringLiteral("blue  (editing)"), "the panel followed");

    // A variant added and then undone, while it's being edited: the mode can't stay.
    actions::addVariant(*s.undo, s.stage, kChair, "look", "green");
    settle();
    panel->selectVariant("green");
    panel->editButton()->click();
    settle();
    CHECK(s.stage->variantEdit()->variant == "green", "editing the new one");
    s.undo->stack(s.stage)->undo();
    settle();
    settle();
    CHECK(!s.stage->variantEdit(), "undoing it leaves the mode");
    CHECK(s.usd->GetEditTarget().GetMapFunction().IsIdentity(), "back in the plain layer");
    CHECK(!s.look().HasAuthoredVariant("green"), "it's gone");
    CHECK(panel->variantList()->count() == 2, "from the list as well");
}

USDCC_TEST(variant_panel_outlives_its_set) {
    Scene s;
    s.addLook();
    actions::addSet(*s.undo, s.stage, kChair, "size", "big");
    s.manager->setSelectedPaths(s.stage, {kChair});
    const auto panel = s.editor();
    pickSet(*panel, QStringLiteral("look"));
    CHECK(panel->set() == "look" && panel->variantList()->count() == 2, "on look");
    actions::removeSet(*s.undo, s.stage, kChair, "look");
    settle();
    CHECK(panel->set() == "size" && !panel->isEmpty(), "its set gone: the prim's other one");
    actions::removeSet(*s.undo, s.stage, kChair, "size");
    settle();
    CHECK(panel->isEmpty() && panel->prim().IsEmpty() && panel->variantList()->count() == 0, "none left: it says so");
    s.undo->stack(s.stage)->undo();
    settle();
    CHECK(panel->set() == "size" && !panel->isEmpty(), "the selected prim's again, once it's back");

    // Pinned, it waits for the one it's pinned to.
    panel->setPinned(true);
    actions::removeSet(*s.undo, s.stage, kChair, "size");
    settle();
    CHECK(panel->isEmpty() && panel->isPinned() && panel->set() == "size", "pinned: it waits");
    s.undo->stack(s.stage)->undo();
    settle();
    CHECK(!panel->isEmpty() && panel->variantList()->count() == 1, "and shows it again");
}

USDCC_TEST(variant_panel_follows_the_selection) {
    Scene s;
    s.addLook();
    const SdfPath table("/Table");
    const SdfPath lamp("/Lamp");
    s.usd->DefinePrim(lamp, TfToken("Xform"));
    actions::addSet(*s.undo, s.stage, table, "finish", "matt");
    actions::addSet(*s.undo, s.stage, table, "look", "oak");
    const auto panel = s.editor();
    CHECK(panel->isEmpty(), "nothing selected, nothing shown");
    s.manager->setSelectedPaths(s.stage, {kSeat});
    CHECK(panel->prim() == kChair && panel->set() == "look" && !panel->isEmpty(), "the nearest set above the selected prim");
    CHECK(panel->variantList()->selectedItems().size() == 1 && panel->variantList()->selectedItems().front()->text() == QStringLiteral("red  (selected)"),
          "on the variant in the scene");
    s.manager->setSelectedPaths(s.stage, {table});
    CHECK(panel->prim() == table && panel->set() == "look", "the next prim's set of the same name");
    CHECK(panel->setCombo()->count() == 2 && panel->setCombo()->currentText() == QStringLiteral("look"), "its sets to pick from");
    pickSet(*panel, QStringLiteral("finish"));
    CHECK(panel->set() == "finish" && panel->variantList()->count() == 1, "another one picked");
    s.manager->setSelectedPaths(s.stage, {lamp});
    CHECK(panel->prim() == table, "a prim without one changes nothing");

    panel->setPinned(true);
    s.manager->setSelectedPaths(s.stage, {kChair});
    CHECK(panel->prim() == table && panel->set() == "finish", "pinned, it stays");
    panel->setPinned(false);
    CHECK(panel->prim() == kChair && panel->set() == "look", "unpinned, it catches up");

    usdcc::usd::prim_actions::rename(*s.undo, s.stage, kChair, "Stool");
    settle();
    CHECK(panel->prim() == SdfPath("/Stool") && panel->set() == "look" && !panel->isEmpty(), "a renamed prim is followed");
    panel->setPinned(true);
    s.undo->stack(s.stage)->undo();
    settle();
    CHECK(panel->prim() == kChair && !panel->isEmpty(), "back again, pinned");
}

USDCC_TEST(variant_panel_keeps_the_mode_while_one_is_open) {
    Scene s;
    s.addLook();
    actions::addSet(*s.undo, s.stage, SdfPath("/Table"), "finish", "matt");
    Docks docks(s);
    VariantEditorViewPanel* first = docks.open(s.stage);
    VariantEditorViewPanel* second = docks.open(s.stage);
    first->showSet(kChair, "look");
    second->showSet(SdfPath("/Table"), "finish");
    settle();
    first->editButton()->click();
    settle();
    CHECK(s.stage->isEditingVariantSet(kChair, "look"), "editing");
    CHECK(second->banner()->isVisibleTo(second) && !second->editButton()->isEnabled(), "the other one says so, and can't enter its own");
    s.manager->setSelectedPaths(s.stage, {SdfPath("/Table")});
    CHECK(first->prim() == kChair, "it stays on what it's editing, unpinned");

    first->toggleView(false);
    CHECK(s.stage->variantEdit().has_value(), "closed, with another one open: still editing");
    second->toggleView(false);
    CHECK(!s.stage->variantEdit(), "the last one closed: it's over");

    first->toggleView(true);
    first->showSet(kChair, "look");
    settle();
    first->editButton()->click();
    settle();
    CHECK(s.stage->variantEdit().has_value(), "editing again");
    const StageRefPtr other = s.manager->createStage();
    first->setStage(other);
    CHECK(!s.stage->variantEdit(), "switched to another stage: over too");
    settle();
    CHECK(first->isEmpty(), "with nothing of the old stage's");
}

USDCC_TEST(variant_panel_shown_for_a_set) {
    Scene s;
    s.addLook();
    const SdfPath table("/Table");
    actions::addSet(*s.undo, s.stage, table, "finish", "matt");
    Docks docks(s);
    CHECK(!VariantEditorViewPanel::showFor(s.stage, table, "look") && docks.opened == 0, "no such set, no panel");
    VariantEditorViewPanel* first = VariantEditorViewPanel::showFor(s.stage, kChair, "look");
    CHECK(first && docks.opened == 1 && first->prim() == kChair, "opened");
    CHECK(VariantEditorViewPanel::showFor(s.stage, table, "finish") == first && first->prim() == table, "the same one for another set");
    if (!first) return;
    first->setPinned(true);
    VariantEditorViewPanel* second = VariantEditorViewPanel::showFor(s.stage, kChair, "look");
    CHECK(second && second != first && docks.opened == 2 && first->prim() == table, "a pinned one is left alone");
    CHECK(VariantEditorViewPanel::showFor(s.stage, table, "finish") == first, "unless it shows that set");
    settle();
    second->editButton()->click();
    settle();
    CHECK(s.stage->isEditingVariantSet(kChair, "look"), "editing in the second");
    actions::addSet(*s.undo, s.stage, kChair, "size", "big");
    CHECK(VariantEditorViewPanel::showFor(s.stage, table, "finish") == first && second->set() == "look", "one that edits is left alone");
    s.stage->exitVariantEdit();
    first->toggleView(false);
    CHECK(VariantEditorViewPanel::showFor(s.stage, table, "finish") == second, "a closed one isn't used");
}

USDCC_TEST(variant_panel_session_and_duplicate) {
    Scene s;
    s.addLook();
    const auto panel = s.editor();
    CHECK(panel->saveSessionState().isEmpty(), "nothing shown, nothing kept");
    panel->showSet(kChair, "look");
    panel->setPinned(true);
    panel->selectVariant("blue");
    const auto restored = s.editor();
    restored->restoreSessionState(panel->saveSessionState());
    CHECK(restored->prim() == kChair && restored->set() == "look" && restored->isPinned(), "a session brings back the set and the pin");
    const auto bare = s.editor();
    bare->restoreSessionState({{QStringLiteral("prim"), QStringLiteral("/Gone")}, {QStringLiteral("set"), QStringLiteral("look")}, {QStringLiteral("pinned"), true}});
    CHECK(bare->isEmpty() && !bare->isPinned(), "a prim that's gone is skipped");

    const std::unique_ptr<usdcc::ui::ViewPanel> copy(panel->duplicate());
    copy->show();
    settle();
    const auto* twin = qobject_cast<VariantEditorViewPanel*>(copy.get());
    CHECK(twin && twin->prim() == kChair && twin->isPinned(), "Duplicate copies them");
    CHECK(twin && twin->variantList()->selectedItems().size() == 1 && twin->variantList()->selectedItems().front()->text() == QStringLiteral("blue"),
          "and the variant picked in the list");
}

USDCC_TEST(variant_panel_is_laid_out_for_its_shape) {
    Scene s;
    s.addLook();
    s.manager->setSelectedPaths(s.stage, {kChair});
    const auto panel = s.editor();
    const auto* splitter = panel->variantList()->parentWidget()->parentWidget();
    const auto orientation = [&]() { return qobject_cast<const QSplitter*>(splitter)->orientation(); };
    panel->resize(300, 700);
    settle();
    CHECK(orientation() == Qt::Vertical, "a column: one above the other");
    CHECK(panel->opinionTree()->height() > panel->variantList()->height(), "with more room for what the variant changes");
    panel->resize(700, 900);
    settle();
    CHECK(orientation() == Qt::Vertical, "portrait, however wide");
    CHECK(panel->opinionTree()->height() > panel->variantList()->height(), "and still, grown from a small one");
    panel->resize(900, 400);
    settle();
    CHECK(orientation() == Qt::Horizontal, "landscape: side by side");
    panel->resize(360, 300);
    settle();
    CHECK(orientation() == Qt::Vertical, "too narrow for that");

    QFont large = panel->font();
    large.setPixelSize(20);
    panel->resize(1200, 400);
    settle();
    CHECK(orientation() == Qt::Horizontal, "side by side again");
    panel->setFont(large);
    settle();
    CHECK(orientation() == Qt::Horizontal, "there is room for a large font too");
    panel->resize(360, 300);
    settle();
    CHECK(orientation() == Qt::Vertical, "a large font doesn't keep it side by side");
    // How much room they need depends on the style.
    bool fits = true;
    for (int width = 400; width <= 800; width += 20) {
        panel->resize(width, 300);
        settle();
        fits = fits && (orientation() == Qt::Vertical || splitter->width() >= splitter->minimumSizeHint().width());
    }
    CHECK(fits && orientation() == Qt::Horizontal, "side by side only once both fit");
}

USDCC_TEST(variant_outliner_during_edit_mode) {
    Scene s;
    s.addLook();
    usdcc::usd::UsdPrimTreeModel model;
    model.setStage(s.usd);
    auto rowOf = [&](const QString& name) {
        for (int i = 0; i < model.rowCount(); ++i) {
            if (model.index(i, 0).data().toString() == name) return model.index(i, 0);
        }
        return QModelIndex();
    };
    const QModelIndex chair = rowOf(QStringLiteral("Chair"));
    const QModelIndex table = rowOf(QStringLiteral("Table"));
    CHECK((model.flags(chair) & Qt::ItemIsEditable) && (model.flags(table) & Qt::ItemIsUserCheckable), "normally both can be edited");
    s.stage->enterVariantEdit(kChair, "look", "red");
    CHECK(!(model.flags(chair) & Qt::ItemIsEditable), "no rename inside it");
    CHECK(model.flags(chair) & Qt::ItemIsUserCheckable, "but it can be activated");
    CHECK(!(model.flags(table) & Qt::ItemIsUserCheckable) && !(model.flags(table) & Qt::ItemIsEditable), "nothing outside it");
    CHECK(model.flags(table) & Qt::ItemIsSelectable, "though it can still be looked at");
    s.stage->exitVariantEdit();
}
