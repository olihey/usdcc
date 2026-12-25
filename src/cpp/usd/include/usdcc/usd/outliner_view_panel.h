#pragma once

#include "usdcc/core/export.h"

#include "usdcc/core/signal.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>

#include <set>
#include <vector>

class QAction;
class QItemSelection;
class QLabel;
class QModelIndex;
class QMouseEvent;
class QTreeView;

namespace usdcc::usd {

class StageManager;
class PrimTreeFilterBar;
class PrimTreeFilterProxy;
class UsdPrimTreeModel;
class UndoManager;

// ViewPanel subclass showing a USD stage's prim hierarchy as a tree: rename
// (double-click/F2), toggle active/inactive ("disable" — the row's
// checkbox), select — see docs/PLAN.md milestone M4 — and a right-click menu
// on the rows (prim_context_menu.h, docs/done/OUTLINER_CONTEXT_MENU.md): Active,
// Visibility, Load/Unload Payload, Variants, Move Up/Down, Copy Path, Prim
// Info. Dragging rows reorders and reparents them (docs/done/OUTLINER_REPARENT.md). Every edit, the
// checkbox and rename included, is an undo step. Selection is written to
// StageManager::setSelectedPaths() so other panels showing the same stage (e.g.
// AttributesViewPanel) stay in sync. The selected prims' ancestors are tinted, and with "Expand to
// Selection" (in the options menu; on by default, saved in the settings) a selection made anywhere,
// e.g. by picking in the viewport, expands the tree down to it and scrolls it into view.
class USDCC_USD_UI_API OutlinerViewPanel : public usdcc::ui::ViewPanel {
    Q_OBJECT

public:
    explicit OutlinerViewPanel(StageManager* stageManager, StageRefPtr stage, std::shared_ptr<UndoManager> undoManager,
                               const QString& title = QStringLiteral("Outliner"), QWidget* parent = nullptr);

    ViewPanel* duplicate(QWidget* parent = nullptr) const override;
    // Expanded prims, the search and type filter, and the scroll position
    // (docs/done/SESSIONS.md §2.4).
    QJsonObject saveSessionState() const override;
    void restoreSessionState(const QJsonObject& state) override;

    // What a drop does, once it's allowed: asks first if it changes other layers
    // (docs/done/OUTLINER_REPARENT.md §6). `keepWorldPosition` unless Alt was held.
    void performDrop(const std::vector<PXR_NS::SdfPath>& paths, const PXR_NS::SdfPath& parent, int row, bool keepWorldPosition);

    // Expands, or collapses, `index` (a tree view index) and every prim below
    // it. Shift / Ctrl clicking a row's expand arrow does this.
    void setSubtreeExpanded(const QModelIndex& index, bool expanded);

    // What the Delete key does: the selection, asking first if need be (docs/done/PRIM_DELETE.md).
    void deleteSelected();

    // Expands down to the prims and scrolls to the first.
    void expandToSelection(const std::vector<PXR_NS::SdfPath>& paths);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void populateOptionsMenu(QMenu* menu) override;

    // Points the tree model at the new stage and restores its selection.
    void onStageChanged(const StageRefPtr& stage) override;

private Q_SLOTS:
    void onTreeSelectionChanged();
    void onStageSelectionChanged(StageRefPtr stage, std::vector<PXR_NS::SdfPath> paths);

private:
    void moveSelectedPrim(int direction);  // -1 = up, +1 = down
    // The rows' context menu, for the selection (the row under `pos` is
    // selected first if it isn't). On empty space, a menu to create at the root.
    void showPrimMenu(const QPoint& pos);
    // After Unload: drops selected prims that are gone with it.
    void dropMissingSelection();
    // Updates the tree where the stage's prim hierarchy may have changed (a
    // prim path resynced: added, removed, renamed, reordered, (de)activated,
    // or one of those undone). Value-only edits — attribute changes, gizmo
    // drags — leave the tree alone. Coalesced into one update per event loop
    // turn, since a single edit can send several notices.
    void onStageObjectsChanged(const StageChanges& changes);
    // The queued resyncs: the model reads those subtrees again
    // (UsdPrimTreeModel::resync()). What was open there opens again, following
    // moved prims, and the selected prims there are selected again.
    void applyResyncs();
    // The tree's selection of these prims: a range per run of neighbouring rows.
    QItemSelection selectionFor(const std::vector<PXR_NS::SdfPath>& paths);
    // Expands every ancestor of the prims; the first prim's row.
    QModelIndex expandAncestors(const std::vector<PXR_NS::SdfPath>& paths);
    // Around a model reset (a new stage): remember which prims are expanded (and the
    // scroll position), then expand them again and reselect, so a rebuild
    // doesn't collapse the tree. A stage with a single root prim shows it
    // expanded: on a new stage, and after a rebuild that leaves a lone root
    // that wasn't the lone root before. Collapsing it sticks until then.
    void saveViewState();
    void restoreViewState();
    // The stage's only root prim as the tree shows it, or empty if there are none or several.
    PXR_NS::SdfPath singleRootPath() const;
    // Expands every ancestor of the selected prims and scrolls the first one
    // into view.
    // A Shift (expand) or Ctrl (collapse) click on a row's expand arrow:
    // the whole subtree. False for any other click, which the tree handles.
    bool handleSubtreeClick(const QMouseEvent* event);

    QTreeView* m_treeView;
    UsdPrimTreeModel* m_model;
    PrimTreeFilterProxy* m_proxy = nullptr;
    PrimTreeFilterBar* m_filterBar = nullptr;
    QLabel* m_dropNote;  // while hovering a drop: why it's refused, or what dropped files will do
    QAction* m_expandToSelection;
    bool m_updatingSelection = false;
    bool m_filterChanging = false;  // the filter hides rows: the stage's selection stays
    std::shared_ptr<UndoManager> m_undoManager;
    bool m_refreshQueued = false;
    std::vector<PXR_NS::SdfPath> m_pendingResyncs;
    // While the tree's own selection goes to the stage, which sends it back.
    const std::vector<PXR_NS::SdfPath>* m_selectionFromTree = nullptr;
    PXR_NS::SdfPath m_revealAfterRefresh;  // a prim just created or moved
    PrimMoves m_movesToRestore;            // for the expanded rows saved by their old paths
    // View state carried across a model reset; not across a stage switch,
    // whose paths belong to another stage.
    bool m_keepViewState = true;
    std::set<PXR_NS::SdfPath> m_expandedPaths;
    PXR_NS::SdfPath m_singleRootBefore;  // the lone root before a model reset, if there was one
    int m_scrollPosition = 0;
    bool m_eatRelease = false;  // the release of a press handleSubtreeClick took

    // Kept alive for as long as this panel wants to keep receiving
    // StageManager's (Qt-free) notifications — see usdcc::core::Signal.
    usdcc::core::Signal<StageRefPtr, std::vector<PXR_NS::SdfPath>>::Connection m_selectionChangedConnection;
    usdcc::core::Signal<const StageChanges&>::Connection m_stageChangedConnection;
    usdcc::core::Signal<const PXR_NS::SdfPath&>::Connection m_primCreatedConnection;
    usdcc::core::Signal<const PrimMoves&>::Connection m_primsMovedConnection;
};

}  // namespace usdcc::usd
