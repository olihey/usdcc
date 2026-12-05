// A hierarchy too deep for the Outliner's width scrolls sideways: the name column grows to
// the widest row and shrinks back to the view once the deep rows close, the eye stays at
// the view's right edge, and selecting a deep prim shows its row's start rather than
// throwing the view back to the roots. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/outliner_item_delegate.h"
#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usd_prim_tree_model.h"

#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <QApplication>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QScrollBar>
#include <QSortFilterProxyModel>
#include <QTemporaryDir>
#include <QTreeView>

#include <memory>
#include <string>

using usdcc::usd::OutlinerItemDelegate;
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
    while (timer.elapsed() < 60) QApplication::processEvents();
}
}  // namespace

USDCC_TEST(outliner_scrolls_sideways_for_deep_rows) {
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    StageManager manager;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr stage = manager.createStage();
    // /Root/Level_1_with_a_long_name/... thirty deep, and a shallow sibling.
    std::string path = "/Root";
    stage->usdStage()->DefinePrim(SdfPath(path), TfToken("Xform"));
    stage->usdStage()->DefinePrim(SdfPath("/Root/Shallow"), TfToken("Xform"));
    for (int i = 1; i <= 30; ++i) {
        path += "/Level_" + std::to_string(i) + "_with_a_long_name";
        stage->usdStage()->DefinePrim(SdfPath(path), TfToken("Xform"));
    }
    const SdfPath deep(path);
    manager.setCurrentStage(stage);

    OutlinerViewPanel panel(&manager, stage, undo, QStringLiteral("Outliner"));
    panel.resize(420, 400);
    panel.show();
    settle();
    auto* view = panel.findChild<QTreeView*>();
    auto* proxy = static_cast<QSortFilterProxyModel*>(view->model());
    auto* model = static_cast<UsdPrimTreeModel*>(proxy->sourceModel());
    auto row = [&](const SdfPath& p) { return proxy->mapFromSource(model->fetchPath(p)); };
    QScrollBar* bar = view->horizontalScrollBar();

    CHECK(view->header()->sectionSize(0) == view->viewport()->width() && bar->maximum() == 0,
          "shallow rows: the column fills the view, no sideways scrolling (%d vs %d)", view->header()->sectionSize(0),
          view->viewport()->width());

    // Selecting the deepest prim opens its ancestors (Expand to Selection).
    manager.setSelectedPaths(stage, {deep});
    settle();
    const QModelIndex deepRow = row(deep);
    CHECK(view->isExpanded(deepRow.parent()), "the deep prim's ancestors are open");
    CHECK(view->header()->sectionSize(0) > view->viewport()->width() && bar->maximum() > 0,
          "deep rows widen the column past the view: %d > %d", view->header()->sectionSize(0), view->viewport()->width());
    const QRect deepRect = view->visualRect(deepRow);
    CHECK(bar->value() > 0 && deepRect.left() - view->indentation() >= 0 && deepRect.left() < view->viewport()->width(),
          "the view scrolled to the deep row's start: scroll %d, row at %d", bar->value(), deepRect.left());

    // The column is wide enough for the whole name beside the eye.
    auto* delegate = static_cast<OutlinerItemDelegate*>(view->itemDelegate());
    QStyleOptionViewItem option;
    option.initFrom(view);
    option.widget = view;
    option.rect = deepRect;
    const QRect eye = delegate->checkRect(option, deepRow);
    CHECK(eye.isValid() && eye.right() < view->viewport()->width() && eye.left() > 0,
          "the eye is at the view's right edge: %d..%d of %d", eye.left(), eye.right(), view->viewport()->width());
    bar->setValue(bar->maximum());
    settle();
    CHECK(view->header()->sectionViewportPosition(0) + view->header()->sectionSize(0) == view->viewport()->width(),
          "scrolled to the end, the column ends at the view's edge");

    // A row whose start shows keeps the view where it is; the root brings it back left.
    const int before = bar->value();
    manager.setSelectedPaths(stage, {deep.GetParentPath()});
    settle();
    CHECK(bar->value() == before, "the deep prim's parent shows already: no jump (%d, was %d)", bar->value(), before);
    manager.setSelectedPaths(stage, {SdfPath("/Root")});
    settle();
    CHECK(bar->value() == 0, "the root brings the view back left: %d", bar->value());

    // Closing the deep rows shrinks the column back to the view.
    view->collapse(row(SdfPath("/Root/Level_1_with_a_long_name")));
    settle();
    CHECK(view->header()->sectionSize(0) == view->viewport()->width() && bar->maximum() == 0,
          "closed again: no sideways scrolling (%d vs %d)", view->header()->sectionSize(0), view->viewport()->width());
}
