// Dragging prims in the Outliner (docs/done/OUTLINER_REPARENT.md §3.9): what can be dropped
// where and why not, the request a drop makes, the question before changing other layers,
// and the selection and expanded rows following. Runs in usdcc_ui_tests (offscreen). A
// real mouse drag can't run here: Qt's drag has its own blocking loop, so these go in
// through what the view calls.
#include "test_harness.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/prim_clipboard.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usd_prim_tree_model.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <QApplication>
#include <QCheckBox>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QAction>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QSortFilterProxyModel>
#include <QTreeView>
#include <QUndoStack>
#include <QUrl>

#include <fstream>
#include <memory>

using usdcc::usd::OutlinerViewPanel;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
using usdcc::usd::UsdPrimTreeModel;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
void settle() {
    QElapsedTimer timer;
    timer.start();
    // Some rounds however slow they are: a refresh queues its next step, and on a busy machine one
    // round alone can take the 60 ms.
    for (int round = 0; round < 10 || timer.elapsed() < 60; ++round) QApplication::processEvents();
}

struct Scene {
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale{*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini"))};
    StageManager manager;
    std::shared_ptr<UndoManager> undo = std::make_shared<UndoManager>();
    StageRefPtr stage;
    Scene() {
        QStandardPaths::setTestModeEnabled(true);
        // The test config file is shared: "Don't ask again" mustn't carry over.
        usdcc::ui::appSettings().remove(QStringLiteral("Outliner/askBeforeMovingAcrossLayers"));
        stage = manager.createStage();
    }
    ~Scene() { QStandardPaths::setTestModeEnabled(false); }
    UsdStageRefPtr usd() const { return stage->usdStage(); }
    void define(const char* path, const char* type = "Xform") { usd()->DefinePrim(SdfPath(path), TfToken(type)); }
    bool has(const char* path) const { return static_cast<bool>(usd()->GetPrimAtPath(SdfPath(path))); }
};

// Drops these rows on `parent`, as the view does, through the panel's own signals.
bool drop(UsdPrimTreeModel* model, const std::vector<const char*>& paths, const char* parent, int row = -1) {
    QModelIndexList indexes;
    for (const char* path : paths) indexes << model->fetchPath(SdfPath(path));
    std::unique_ptr<QMimeData> data(model->mimeData(indexes));
    const QModelIndex on = std::string(parent) == "/" ? QModelIndex() : model->fetchPath(SdfPath(parent));
    return model->dropMimeData(data.get(), Qt::MoveAction, row, 0, on);
}

bool canDrop(UsdPrimTreeModel* model, const char* path, const char* parent) {
    std::unique_ptr<QMimeData> data(model->mimeData({model->fetchPath(SdfPath(path))}));
    const QModelIndex on = std::string(parent) == "/" ? QModelIndex() : model->fetchPath(SdfPath(parent));
    return model->canDropMimeData(data.get(), Qt::MoveAction, -1, 0, on);
}

void answerQuestion(QMessageBox::StandardButton answer, bool dontAskAgain, bool* asked, QString* text) {
    auto* poll = new QTimer(qApp);
    poll->setInterval(5);
    QObject::connect(poll, &QTimer::timeout, qApp, [=]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box) return;
        poll->stop();
        poll->deleteLater();
        *asked = true;
        *text = box->text();
        if (dontAskAgain) box->checkBox()->setChecked(true);
        box->button(answer)->click();
    });
    poll->start();
}
}  // namespace

USDCC_TEST(outliner_drag_model) {
    Scene s;
    for (const char* path : {"/A", "/A/Kid", "/B", "/Off"}) s.define(path);
    s.usd()->GetPrimAtPath(SdfPath("/Off")).SetActive(false);
    UsdPrimTreeModel model;
    model.setStage(s.usd());
    const QModelIndex a = model.fetchPath(SdfPath("/A"));
    CHECK(model.flags(a) & Qt::ItemIsDragEnabled, "a row can be dragged");
    CHECK(model.flags(a) & Qt::ItemIsDropEnabled, "and dropped on");
    CHECK(model.flags(QModelIndex()) & Qt::ItemIsDropEnabled, "the empty space is the root");
    CHECK(model.supportedDragActions() == Qt::MoveAction, "its rows move, and are never copied");
    CHECK(model.supportedDropActions() == (Qt::MoveAction | Qt::CopyAction), "a copy is what dropped files are taken as");
    std::unique_ptr<QMimeData> row(model.mimeData({a}));
    CHECK(!model.canDropMimeData(row.get(), Qt::CopyAction, -1, 0, model.fetchPath(SdfPath("/B"))), "a row can't be copied by a drop");

    QString hint = QStringLiteral("unset");
    QObject::connect(&model, &UsdPrimTreeModel::dropHint, &model, [&](const QString& why) { hint = why; });
    CHECK(canDrop(&model, "/A/Kid", "/B") && hint.isEmpty(), "another parent");
    CHECK(canDrop(&model, "/A/Kid", "/"), "the root");
    CHECK(!canDrop(&model, "/A", "/A/Kid") && hint.contains(QStringLiteral("into itself")), "its own descendant, saying why");
    CHECK(!canDrop(&model, "/A/Kid", "/Off") && hint.contains(QStringLiteral("inactive")), "an inactive prim, saying why");

    QMimeData other;
    other.setText(QStringLiteral("/A"));
    CHECK(!model.canDropMimeData(&other, Qt::MoveAction, -1, 0, a), "not something from elsewhere");

    model.setReadOnly(true);
    CHECK(!(model.flags(a) & Qt::ItemIsDragEnabled) && !(model.flags(QModelIndex()) & Qt::ItemIsDropEnabled), "read-only: no dragging");
    std::unique_ptr<QMimeData> data(model.mimeData({a}));
    CHECK(!model.canDropMimeData(data.get(), Qt::MoveAction, -1, 0, QModelIndex()), "nor dropping");
}

USDCC_TEST(outliner_drag_reparents_and_reorders) {
    Scene s;
    for (const char* path : {"/A", "/A/Kid", "/A/Kid/Deep", "/B", "/B/One", "/B/Two"}) s.define(path);
    s.manager.setCurrentStage(s.stage);
    OutlinerViewPanel panel(&s.manager, s.stage, s.undo, QStringLiteral("Outliner"));
    panel.resize(300, 400);
    panel.show();
    settle();
    auto* tree = panel.findChild<QTreeView*>();
    auto* proxy = static_cast<QSortFilterProxyModel*>(tree->model());  // the search and type filter
    auto* model = static_cast<UsdPrimTreeModel*>(proxy->sourceModel());
    [[maybe_unused]] const auto view = [proxy](const QModelIndex& index) { return proxy->mapFromSource(index); };
    CHECK(tree->dragEnabled() && tree->acceptDrops() && tree->dragDropMode() == QAbstractItemView::DragDrop, "the tree drags");
    CHECK(tree->defaultDropAction() == Qt::MoveAction, "and a drag of its rows starts as a move");

    s.manager.setSelectedPaths(s.stage, {SdfPath("/A/Kid")});
    tree->expand(view(model->fetchPath(SdfPath("/A/Kid"))));
    tree->collapse(view(model->fetchPath(SdfPath("/B"))));
    settle();

    CHECK(drop(model, {"/A/Kid"}, "/B"), "the drop's accepted");
    CHECK(!s.has("/B/Kid"), "and nothing's changed yet, inside the view's drop");
    settle();
    CHECK(s.has("/B/Kid/Deep") && !s.has("/A/Kid"), "then it moves");
    CHECK(s.manager.selectedPaths(s.stage) == std::vector<SdfPath>{SdfPath("/B/Kid")}, "the selection follows");
    QModelIndex moved = model->fetchPath(SdfPath("/B/Kid"));
    CHECK(moved.isValid() && tree->isExpanded(view(moved)), "it stays expanded");
    CHECK(tree->isExpanded(view(model->fetchPath(SdfPath("/B")))), "and shows, under a parent that was collapsed");
    CHECK(tree->selectionModel()->isSelected(view(moved)), "selected in the tree");

    s.undo->stack(s.stage)->undo();
    settle();
    CHECK(s.has("/A/Kid") && !s.has("/B/Kid"), "undo");
    CHECK(s.manager.selectedPaths(s.stage) == std::vector<SdfPath>{SdfPath("/A/Kid")}, "the selection goes back too");
    CHECK(tree->isExpanded(view(model->fetchPath(SdfPath("/A/Kid")))), "still expanded");

    // Between rows: the row is where among the parent's children.
    CHECK(drop(model, {"/B/Two"}, "/B", 0), "between rows");
    settle();
    const auto order = s.usd()->GetPrimAtPath(SdfPath("/B")).GetChildren();
    CHECK((*order.begin()).GetName() == TfToken("Two"), "reorders");

    CHECK(drop(model, {"/A/Kid"}, "/B", 1), "into a position");
    settle();
    std::vector<std::string> names;
    for (const UsdPrim& child : s.usd()->GetPrimAtPath(SdfPath("/B")).GetChildren()) names.push_back(child.GetName());
    CHECK(names == std::vector<std::string>({"Two", "Kid", "One"}), "in another parent");

    CHECK(drop(model, {"/B/Kid"}, "/"), "onto the empty space");
    settle();
    CHECK(s.has("/Kid"), "to the root");
}

USDCC_TEST(outliner_drag_shows_why_not) {
    Scene s;
    for (const char* path : {"/A", "/A/Kid"}) s.define(path);
    OutlinerViewPanel panel(&s.manager, s.stage, s.undo, QStringLiteral("Outliner"));
    panel.show();
    settle();
    auto* tree = panel.findChild<QTreeView*>();
    auto* proxy = static_cast<QSortFilterProxyModel*>(tree->model());  // the search and type filter
    auto* model = static_cast<UsdPrimTreeModel*>(proxy->sourceModel());
    [[maybe_unused]] const auto view = [proxy](const QModelIndex& index) { return proxy->mapFromSource(index); };
    QLabel* note = nullptr;
    for (auto* label : panel.findChildren<QLabel*>(QStringLiteral("propertyNote"))) note = label;
    CHECK(note && !note->isVisible(), "no note at first");
    if (!note) return;
    canDrop(model, "/A", "/A/Kid");
    CHECK(note->isVisible() && note->text().contains(QStringLiteral("into itself")), "a refused hover says why");
    canDrop(model, "/A/Kid", "/");
    CHECK(!note->isVisible(), "an allowed one hides it");
    canDrop(model, "/A", "/A/Kid");
    QEvent leave(QEvent::DragLeave);
    QApplication::sendEvent(tree->viewport(), &leave);
    CHECK(!note->isVisible(), "leaving hides it");
}

USDCC_TEST(outliner_drag_asks_before_changing_other_layers) {
    Scene s;
    const SdfLayerRefPtr weak = SdfLayer::CreateAnonymous("weak.usda");
    s.usd()->GetRootLayer()->GetSubLayerPaths().push_back(weak->GetIdentifier());
    s.usd()->SetEditTarget(weak);
    s.define("/G");
    s.define("/G/K", "Cube");
    s.define("/G/L", "Cube");
    s.define("/G/M", "Cube");
    s.usd()->SetEditTarget(s.usd()->GetRootLayer());
    s.define("/N");
    s.define("/Mine");
    OutlinerViewPanel panel(&s.manager, s.stage, s.undo, QStringLiteral("Outliner"));
    panel.show();
    settle();
    auto* model = static_cast<UsdPrimTreeModel*>(static_cast<QSortFilterProxyModel*>(panel.findChild<QTreeView*>()->model())->sourceModel());

    bool asked = false;
    QString text;
    answerQuestion(QMessageBox::Cancel, false, &asked, &text);
    drop(model, {"/G/K"}, "/N");
    settle();
    CHECK(asked && text.contains(QString::fromStdString(weak->GetDisplayName())), "asks, naming the layer");
    CHECK(s.has("/G/K"), "and Cancel leaves it");

    asked = false;
    answerQuestion(QMessageBox::Yes, false, &asked, &text);
    drop(model, {"/G/K"}, "/N");
    settle();
    CHECK(asked && s.has("/N/K"), "Yes moves it");

    // A prim only in the edit target has nothing to ask.
    QTimer* poll = new QTimer(qApp);
    bool asked2 = false;
    poll->setInterval(5);
    QObject::connect(poll, &QTimer::timeout, qApp, [&asked2]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            asked2 = true;
            box->button(QMessageBox::Cancel)->click();
        }
    });
    poll->start();
    drop(model, {"/Mine"}, "/N");
    settle();
    delete poll;
    CHECK(!asked2 && s.has("/N/Mine"), "a prim only here isn't asked about");

    // Don't ask again.
    asked = false;
    answerQuestion(QMessageBox::Yes, true, &asked, &text);
    drop(model, {"/G/L"}, "/N");
    settle();
    CHECK(asked && s.has("/N/L"), "asked once more");
    // Answered if it does ask: that's a failure, not a dialog nobody closes.
    asked = false;
    QTimer unexpected;
    QObject::connect(&unexpected, &QTimer::timeout, &unexpected, [&asked]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            asked = true;
            box->button(QMessageBox::Cancel)->click();
        }
    });
    unexpected.start(5);
    panel.performDrop({SdfPath("/G/M")}, SdfPath("/N"), -1, true);
    CHECK(!asked && s.has("/N/M"), "and then not again");
}

USDCC_TEST(outliner_rename_follows_on_undo) {
    Scene s;
    s.define("/A");
    s.define("/A/Kid");
    OutlinerViewPanel panel(&s.manager, s.stage, s.undo, QStringLiteral("Outliner"));
    panel.show();
    settle();
    auto* tree = panel.findChild<QTreeView*>();
    auto* proxy = static_cast<QSortFilterProxyModel*>(tree->model());  // the search and type filter
    auto* model = static_cast<UsdPrimTreeModel*>(proxy->sourceModel());
    [[maybe_unused]] const auto view = [proxy](const QModelIndex& index) { return proxy->mapFromSource(index); };
    s.manager.setSelectedPaths(s.stage, {SdfPath("/A")});
    tree->expand(view(model->fetchPath(SdfPath("/A"))));
    settle();
    CHECK(model->setData(model->fetchPath(SdfPath("/A")), QStringLiteral("Z"), Qt::EditRole), "renames");
    settle();
    CHECK(s.manager.selectedPaths(s.stage) == std::vector<SdfPath>{SdfPath("/Z")}, "the selection follows");
    CHECK(tree->isExpanded(view(model->fetchPath(SdfPath("/Z")))), "stays expanded");
    s.undo->stack(s.stage)->undo();
    settle();
    CHECK(s.manager.selectedPaths(s.stage) == std::vector<SdfPath>{SdfPath("/A")}, "undo: the selection comes back");
    CHECK(tree->isExpanded(view(model->fetchPath(SdfPath("/A")))), "still expanded");
}

namespace {
void clickArrow(QTreeView* tree, const QModelIndex& index, Qt::KeyboardModifiers modifiers) {
    const QRect rect = tree->visualRect(index);
    const QPoint at(rect.left() - tree->indentation() / 2, rect.center().y());
    for (QEvent::Type type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent event(type, at, tree->viewport()->mapToGlobal(at), Qt::LeftButton,
                          type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, modifiers);
        QApplication::sendEvent(tree->viewport(), &event);
    }
}
}  // namespace

// Shift clicking a row's expand arrow expands its whole subtree; Ctrl clicking collapses it.
USDCC_TEST(outliner_shift_ctrl_click_expands_subtree) {
    Scene s;
    for (const char* path : {"/A", "/A/Kid", "/A/Kid/Deep", "/A/Kid/Deep/Leaf", "/A/Other", "/A/Other/X", "/B", "/B/One"}) s.define(path);
    s.manager.setCurrentStage(s.stage);
    OutlinerViewPanel panel(&s.manager, s.stage, s.undo, QStringLiteral("Outliner"));
    panel.resize(300, 400);
    panel.show();
    settle();
    auto* tree = panel.findChild<QTreeView*>();
    auto* proxy = static_cast<QSortFilterProxyModel*>(tree->model());
    auto* model = static_cast<UsdPrimTreeModel*>(proxy->sourceModel());
    const auto view = [proxy, model](const char* path) { return proxy->mapFromSource(model->fetchPath(SdfPath(path))); };
    tree->collapse(view("/A"));
    settle();

    clickArrow(tree, view("/A"), Qt::ShiftModifier);
    settle();
    for (const char* path : {"/A", "/A/Kid", "/A/Kid/Deep", "/A/Other"})
        CHECK(tree->isExpanded(view(path)), "Shift click expands %s", path);
    CHECK(tree->selectionModel()->selectedIndexes().isEmpty(), "and selects nothing");

    clickArrow(tree, view("/A"), Qt::ControlModifier);
    settle();
    for (const char* path : {"/A", "/A/Kid", "/A/Kid/Deep", "/A/Other"})
        CHECK(!tree->isExpanded(view(path)), "Ctrl click collapses %s", path);

    clickArrow(tree, view("/A"), Qt::NoModifier);
    settle();
    CHECK(tree->isExpanded(view("/A")) && !tree->isExpanded(view("/A/Kid")), "a plain click opens one level, as before");
}

// With Alt held the drop opens the menu (docs/done/FILE_DROP.md §5), and the entry chosen does
// what the plain drop wouldn't: an arc on the row itself.
USDCC_TEST(outliner_alt_drop_opens_the_menu) {
    Scene s;
    for (const char* path : {"/A", "/B"}) s.define(path);
    QTemporaryDir files;
    const QString chair = files.filePath(QStringLiteral("chair.usda"));
    {
        std::ofstream out(chair.toStdString());
        out << "#usda 1.0\n(\n    defaultPrim = \"Chair\"\n)\n\ndef Xform \"Chair\"\n{\n    def Cube \"Seat\"\n    {\n    }\n}\n";
    }
    OutlinerViewPanel panel(&s.manager, s.stage, s.undo, QStringLiteral("Outliner"));
    panel.resize(400, 400);
    panel.show();
    settle();
    auto* tree = panel.findChild<QTreeView*>();
    auto* proxy = static_cast<QSortFilterProxyModel*>(tree->model());
    auto* model = static_cast<UsdPrimTreeModel*>(proxy->sourceModel());
    QLabel* note = nullptr;
    for (auto* label : panel.findChildren<QLabel*>(QStringLiteral("propertyNote"))) note = label;
    if (!note) return;

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(chair)});
    const QPoint onA = tree->visualRect(proxy->mapFromSource(model->fetchPath(SdfPath("/A")))).center();
    const Qt::DropActions offered = Qt::CopyAction | Qt::MoveAction;
    QDragEnterEvent enter(onA, offered, &mime, Qt::LeftButton, Qt::AltModifier);
    QApplication::sendEvent(tree->viewport(), &enter);
    QDragMoveEvent over(onA, offered, &mime, Qt::LeftButton, Qt::AltModifier);
    QApplication::sendEvent(tree->viewport(), &over);
    CHECK(over.isAccepted() && note->text() == QStringLiteral("Choose what to do with \"chair.usda\" → /A"), "the note says a menu comes: %s",
          qPrintable(note->text()));
    QDropEvent dropEvent(onA, offered, &mime, Qt::LeftButton, Qt::AltModifier);
    QApplication::sendEvent(tree->viewport(), &dropEvent);
    settle();
    CHECK(!s.has("/A/chair"), "nothing is done yet");
    QMenu* menu = nullptr;
    for (QMenu* candidate : panel.findChildren<QMenu*>()) {
        if (candidate->isVisible()) menu = candidate;
    }
    CHECK(menu, "the drop menu is open");
    if (!menu) return;
    QStringList texts;
    QAction* plain = nullptr;
    QAction* reference = nullptr;
    for (QAction* action : menu->actions()) {
        if (action->isSeparator()) continue;
        texts << action->text();
        if (action->font().bold()) plain = action;
        if (action->text() == QStringLiteral("Add reference to A")) reference = action;
    }
    CHECK(texts == QStringList({QStringLiteral("Drop \"chair.usda\" on /A"), QStringLiteral("Reference as child"), QStringLiteral("Payload as child"),
                                QStringLiteral("Add reference to A"), QStringLiteral("Add payload to A"), QStringLiteral("Add as sublayer"),
                                QStringLiteral("Open as stage")}),
          "%s", qPrintable(texts.join(QStringLiteral(" | "))));
    CHECK(!menu->actions().front()->isEnabled(), "the first line is a title");
    CHECK(plain && plain->text() == QStringLiteral("Reference as child"), "the plain drop is in bold");
    CHECK(reference, "an arc on the row itself is offered");
    if (!reference) return;
    reference->trigger();
    menu->close();
    settle();
    CHECK(s.usd()->GetPrimAtPath(SdfPath("/A")).HasAuthoredReferences() && s.has("/A/Seat") && !s.has("/A/chair"),
          "the file is referenced on the row, with no new prim");
    CHECK(s.undo->stack(s.stage)->undoText() == QStringLiteral("Add Reference to A"), "%s", qPrintable(s.undo->stack(s.stage)->undoText()));
}

// Files from the file manager (docs/done/FILE_DROP.md §2, §6): the tree takes them beside its
// own rows, as a copy whatever the drag offers, and says what the drop will do.
USDCC_TEST(outliner_takes_dropped_files) {
    Scene s;
    for (const char* path : {"/A", "/A/Kid", "/B", "/Off"}) s.define(path);
    s.usd()->GetPrimAtPath(SdfPath("/Off")).SetActive(false);
    QTemporaryDir files;
    const QString chair = files.filePath(QStringLiteral("chair.usda"));
    {
        std::ofstream out(chair.toStdString());
        out << "#usda 1.0\n(\n    defaultPrim = \"Chair\"\n)\n\ndef Xform \"Chair\"\n{\n    def Cube \"Seat\"\n    {\n    }\n}\n";
    }
    OutlinerViewPanel panel(&s.manager, s.stage, s.undo, QStringLiteral("Outliner"));
    panel.resize(400, 400);
    panel.show();
    settle();
    auto* tree = panel.findChild<QTreeView*>();
    auto* proxy = static_cast<QSortFilterProxyModel*>(tree->model());
    auto* model = static_cast<UsdPrimTreeModel*>(proxy->sourceModel());
    QLabel* note = nullptr;
    for (auto* label : panel.findChildren<QLabel*>(QStringLiteral("propertyNote"))) note = label;
    if (!note) return;

    CHECK(tree->dragDropMode() == QAbstractItemView::DragDrop, "the tree takes drops from outside");
    CHECK(model->supportedDragActions() == Qt::MoveAction, "its own rows are only moved");
    CHECK(model->mimeTypes().contains(QStringLiteral("text/uri-list")), "and files are among what it takes");

    QMimeData data;
    data.setUrls({QUrl::fromLocalFile(chair)});
    const QModelIndex a = model->fetchPath(SdfPath("/A"));
    const QModelIndex off = model->fetchPath(SdfPath("/Off"));

    // Through the model, as the view asks it: whatever the action.
    CHECK(model->canDropMimeData(&data, Qt::CopyAction, -1, 0, a), "files can be dropped on a row");
    CHECK(note->isVisible() && note->text() == QStringLiteral("Reference \"chair.usda\" → /A"), "and the note says what it does: %s",
          qPrintable(note->text()));
    CHECK(model->canDropMimeData(&data, Qt::MoveAction, -1, 0, a), "as a move too: it's taken as a copy");
    model->setDropModifiers(Qt::ShiftModifier);
    model->canDropMimeData(&data, Qt::CopyAction, -1, 0, a);
    CHECK(note->text() == QStringLiteral("Payload \"chair.usda\" → /A"), "Shift is a payload: %s", qPrintable(note->text()));
    model->setDropModifiers(Qt::NoModifier);
    CHECK(!model->canDropMimeData(&data, Qt::CopyAction, -1, 0, off), "not into an inactive prim");
    CHECK(note->isVisible() && note->text().contains(QStringLiteral("inactive")), "and the note says why: %s", qPrintable(note->text()));
    model->canDropMimeData(&data, Qt::CopyAction, -1, 0, QModelIndex());
    CHECK(note->text() == QStringLiteral("Reference \"chair.usda\" → the root"), "the empty space is the root: %s",
          qPrintable(note->text()));

    // A drop between rows: before row 1 of the root, so between A and B.
    CHECK(model->dropMimeData(&data, Qt::MoveAction, 1, 0, QModelIndex()), "the drop's accepted");
    CHECK(!s.has("/chair"), "and nothing's changed yet, inside the view's drop");
    settle();
    CHECK(s.has("/chair/Seat"), "then the file is referenced");
    std::vector<std::string> names;
    for (const UsdPrim& child : s.usd()->GetPseudoRoot().GetAllChildren()) names.push_back(child.GetName());
    CHECK(names == std::vector<std::string>({"A", "chair", "B", "Off"}), "at the position dropped on");
    CHECK(s.manager.selectedPaths(s.stage) == std::vector<SdfPath>{SdfPath("/chair")}, "and selected");
    CHECK(s.undo->stack(s.stage)->undoText() == QStringLiteral("Reference chair"), "%s", qPrintable(s.undo->stack(s.stage)->undoText()));
    s.undo->stack(s.stage)->undo();
    settle();
    CHECK(!s.has("/chair"), "one undo takes it away");

    // Through the view's own events: a drag that offers a move, as Explorer's does with
    // Shift held, is answered with a copy, so the file isn't deleted.
    const QPoint onA = tree->visualRect(proxy->mapFromSource(a)).center();
    const Qt::DropActions offered = Qt::CopyAction | Qt::MoveAction;
    QDragEnterEvent enter(onA, offered, &data, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tree->viewport(), &enter);
    CHECK(enter.isAccepted() && enter.dropAction() == Qt::CopyAction, "entering is accepted as a copy");
    QDragMoveEvent over(onA, offered, &data, Qt::LeftButton, Qt::ShiftModifier);
    QApplication::sendEvent(tree->viewport(), &over);
    CHECK(over.isAccepted() && over.dropAction() == Qt::CopyAction, "hovering a row too");
    CHECK(note->isVisible() && note->text() == QStringLiteral("Payload \"chair.usda\" → /A"), "with the keys of the event: %s",
          qPrintable(note->text()));
    QDropEvent dropEvent(onA, offered, &data, Qt::LeftButton, Qt::ShiftModifier);
    QApplication::sendEvent(tree->viewport(), &dropEvent);
    CHECK(dropEvent.isAccepted() && dropEvent.dropAction() == Qt::CopyAction, "the drop is a copy");
    CHECK(!note->isVisible(), "and the note goes");
    settle();
    const UsdPrim dropped = s.usd()->GetPrimAtPath(SdfPath("/A/chair"));
    CHECK(dropped && dropped.HasAuthoredPayloads(), "a payload under the row, with Shift held at the drop");

    // Its own rows still move, through the same events.
    std::unique_ptr<QMimeData> rows(model->mimeData({model->fetchPath(SdfPath("/A/Kid"))}));
    const QPoint onB = tree->visualRect(proxy->mapFromSource(model->fetchPath(SdfPath("/B")))).center();
    // Qt sends a move and a drop to whoever accepted the enter.
    QDragEnterEvent enterRows(onB, Qt::MoveAction, rows.get(), Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tree->viewport(), &enterRows);
    QDragMoveEvent overB(onB, Qt::MoveAction, rows.get(), Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tree->viewport(), &overB);
    CHECK(overB.isAccepted() && overB.dropAction() == Qt::MoveAction, "a row over a row is a move");
    CHECK(!note->isVisible(), "with nothing to say");
    QDropEvent dropRows(onB, Qt::MoveAction, rows.get(), Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tree->viewport(), &dropRows);
    settle();
    CHECK(s.has("/B/Kid") && !s.has("/A/Kid"), "and moves the prim");
    CHECK(!s.has("/B/chair"), "nothing else came along");
}

// A drag says which stage its rows are of (docs/in-progress/CROSS_STAGE.md §3). Another stage's
// tree, which takes drops from outside now, must not move its own prims of the same paths.
USDCC_TEST(outliner_drag_is_of_its_own_stage) {
    Scene s;
    for (const char* path : {"/A", "/A/Kid", "/B"}) s.define(path);
    const StageRefPtr second = s.manager.createStage();
    for (const char* path : {"/A", "/A/Kid", "/B"}) second->usdStage()->DefinePrim(SdfPath(path), TfToken("Xform"));
    UsdPrimTreeModel model;
    model.setStage(s.usd());
    UsdPrimTreeModel other;
    other.setStage(second->usdStage());
    QString hint = QStringLiteral("unset");
    QObject::connect(&model, &UsdPrimTreeModel::dropHint, &model, [&](const QString& why) { hint = why; });
    bool requested = false;
    QObject::connect(&model, &UsdPrimTreeModel::dropRequested, &model, [&]() { requested = true; });
    const QModelIndex b = model.fetchPath(SdfPath("/B"));
    const QString originType = QString::fromLatin1(usdcc::usd::prim_clipboard::kOriginMimeType);

    // Its own rows carry the stage they are of, and move.
    std::unique_ptr<QMimeData> own(model.mimeData({model.fetchPath(SdfPath("/A/Kid"))}));
    const usdcc::usd::prim_clipboard::Origin origin = usdcc::usd::prim_clipboard::originFromData(own->data(originType));
    CHECK(origin.fromThisProcess() && origin.stage == s.stage->cacheId() && origin.isStage(s.usd()) && !origin.isStage(second->usdStage()),
          "the drag names its stage");
    CHECK(origin.paths == std::vector<SdfPath>{SdfPath("/A/Kid")}, "and its prims");
    CHECK(model.canDropMimeData(own.get(), Qt::MoveAction, -1, 0, b) && hint.isEmpty(), "its own rows can be dropped");

    // The same paths from the other stage's tree. A model with no panel to say what they
    // do refuses them, and they are never taken for a move.
    std::unique_ptr<QMimeData> foreign(other.mimeData({other.fetchPath(SdfPath("/A/Kid"))}));
    CHECK(!model.canDropMimeData(foreign.get(), Qt::MoveAction, -1, 0, b), "another stage's rows aren't taken for its own");
    CHECK(hint == QStringLiteral("Copy and paste to bring prims from another stage"), "%s", qPrintable(hint));
    CHECK(!model.dropMimeData(foreign.get(), Qt::MoveAction, -1, 0, b) && !requested, "and their drop moves nothing");
    CHECK(!model.canDropMimeData(foreign.get(), Qt::CopyAction, -1, 0, b), "as a copy neither");

    // Another usdcc's rows, whose stage number means nothing here.
    usdcc::usd::prim_clipboard::Origin elsewhere = origin;
    elsewhere.process += 1;
    QMimeData remote;
    remote.setData(QString::fromLatin1(usdcc::usd::kPrimPathsMimeType), QByteArrayLiteral("/A/Kid"));
    remote.setData(originType, usdcc::usd::prim_clipboard::originData(elsewhere));
    CHECK(!model.canDropMimeData(&remote, Qt::MoveAction, -1, 0, b), "another usdcc's rows are refused");
    CHECK(hint == QStringLiteral("Copy and paste to bring prims from another usdcc"), "%s", qPrintable(hint));

    // Paths that say nothing of where they are from.
    QMimeData bare;
    bare.setData(QString::fromLatin1(usdcc::usd::kPrimPathsMimeType), QByteArrayLiteral("/A/Kid"));
    CHECK(!model.canDropMimeData(&bare, Qt::MoveAction, -1, 0, b) && !requested, "paths alone are refused too");
}
