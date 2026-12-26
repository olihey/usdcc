#pragma once

#include "usdcc/core/signal.h"
#include "usdcc/core/export.h"

#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>

#include <QAbstractItemModel>
#include <QString>

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace usdcc::usd {

// What a drag from a prim tree carries, and the prims in it.
inline constexpr const char* kPrimPathsMimeType = "application/x-usdcc-prim-paths";
USDCC_USD_UI_API std::vector<PXR_NS::SdfPath> draggedPrimPaths(const QMimeData* data);

// Qt tree model over a UsdStage's prim hierarchy — includes inactive prims
// (shown visually dimmed, via a checkbox reflecting active state) rather
// than hiding them, since "disable" (deactivate) needs to stay visible and
// toggleable in the outliner. See docs/PLAN.md milestone M4. Each prim has
// its type's icon (prim_icons.h, docs/done/PRIM_ICONS.md) as Qt::DecorationRole.
//
// Names are colored and weighted as usdview's prim browser does them
// (docs/done/OUTLINER_NAMES.md): instances light sky blue, prims with composition
// arcs dark yellow, instance proxies slate blue, others the theme's text
// color, all darker when inactive; bold for a def, light italic for an
// over, normal for a class. The tooltip says the same in words.
//
// An instance's children are its instance proxies, as in usdview. They are
// read-only (no rename, no checkbox) and loaded only when the instance is
// first expanded (canFetchMore()/fetchMore()), since a heavily instanced
// stage would otherwise build the prototype's whole subtree under every
// instance; fetchPath() loads them down to a given path.
//
// Stage edits reach it through resync(): only the subtrees under the
// resynced paths are read again, with row inserts, removes and moves, so the
// view keeps its expansion and selection everywhere else. refresh() still
// rebuilds the whole tree (beginResetModel()/endResetModel()), for a new
// stage. Every loaded prim is in a path-to-node hash and each node knows its
// row, so indexForPath(), fetchPath() and parent() don't search: an
// Outliner on a stage of 100k+ prims stays fast.
//
// Each row signal costs a view and a filter proxy a pass over all they show,
// so a resync that changes rows under many parents (a large delete) sends
// the first few as row signals and the rest inside one layout change: the
// rows that stay keep their indexes, removed ones' indexes become invalid.
// A selection change repaints the tinted ancestors with one dataChanged per
// parent, in the tree's order.
class USDCC_USD_UI_API UsdPrimTreeModel : public QAbstractItemModel {
    Q_OBJECT

public:
    explicit UsdPrimTreeModel(QObject* parent = nullptr);

    void setStage(const PXR_NS::UsdStageRefPtr& stage);
    const PXR_NS::UsdStageRefPtr& stage() const { return m_stage; }
    // Only to look at (Show Prims): no rename, no active checkbox.
    void setReadOnly(bool readOnly) { m_readOnly = readOnly; }
    // Asked for each row when one is needed (a relationship's target dialog): one
    // not usable is dimmed and can't be selected, a warning amber, each with the
    // note in its tooltip.
    struct RowStatus {
        bool usable = true;
        bool warning = false;
        QString note;
    };
    using RowStatusFunction = std::function<RowStatus(const PXR_NS::UsdPrim&)>;
    void setRowStatus(RowStatusFunction status) { m_rowStatus = std::move(status); }
    // Rebuilds the tree from the stage's current state, as a model reset.
    void refresh();
    // Reads the stage again at and below these paths (a change notice's
    // resynced paths; property paths are skipped, the root path reads
    // everything): rows come and go, move, and update in place, rather than
    // the whole model resetting. Prims that kept their path keep their rows.
    void resync(const std::vector<PXR_NS::SdfPath>& paths);

    // Tints the ancestors of these (selected) prims, so a selection deep in a
    // collapsed or long tree can be traced from the top. Kept by path, so it
    // survives refresh().
    void setSelectedPaths(const std::vector<PXR_NS::SdfPath>& paths);
    bool isSelectionAncestor(const PXR_NS::SdfPath& path) const { return m_selectionAncestors.count(path) > 0; }
    // How many prims the tree has loaded.
    size_t loadedCount() const { return m_nodes.size(); }

    PXR_NS::SdfPath pathForIndex(const QModelIndex& index) const;
    // Only finds rows already loaded; fetchPath() loads instance proxies
    // down to `path` first.
    QModelIndex indexForPath(const PXR_NS::SdfPath& path) const;
    QModelIndex fetchPath(const PXR_NS::SdfPath& path);

    QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;
    QModelIndex parent(const QModelIndex& child) const override;
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    bool hasChildren(const QModelIndex& parent = QModelIndex()) const override;
    bool canFetchMore(const QModelIndex& parent) const override;
    void fetchMore(const QModelIndex& parent) override;
    QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    // Dragging rows (docs/done/OUTLINER_REPARENT.md). A drop doesn't change the tree: it asks,
    // as a rename does, and the stage's change notice rebuilds it.
    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QModelIndexList& indexes) const override;
    Qt::DropActions supportedDragActions() const override;
    Qt::DropActions supportedDropActions() const override;
    bool canDropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column, const QModelIndex& parent) const override;
    bool dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column, const QModelIndex& parent) override;

    // A drop of something other than this tree's rows: files (docs/in-progress/FILE_DROP.md §6).
    // The model doesn't know what they mean, so it asks: while hovering with `perform` false,
    // for whether it can be dropped and a note saying what it would do or why not, and at
    // the drop with `perform` true, to do it.
    struct ForeignDrop {
        const QMimeData* data = nullptr;
        PXR_NS::SdfPath parent;  // the prim dropped on, or whose child it becomes
        int row = -1;            // where among its children, or -1 for on it
        Qt::KeyboardModifiers modifiers;
        bool perform = false;
    };
    using ForeignDropFunction = std::function<bool(const ForeignDrop& drop, QString* note)>;
    // `mimeTypes` are the formats it takes ("text/uri-list").
    void setForeignDrop(const QStringList& mimeTypes, ForeignDropFunction drop);
    // The keys held, as the view's drag events have them. A drop is given them and doesn't
    // read the keyboard, so a test gives them without pressing any.
    void setDropModifiers(Qt::KeyboardModifiers modifiers) { m_dropModifiers = modifiers; }

Q_SIGNALS:
    // `row` is where among `parent`'s children, or -1 for on it.
    void dropRequested(const std::vector<PXR_NS::SdfPath>& paths, const PXR_NS::SdfPath& parent, int row);
    // While hovering: why this drop can't happen, what a drop of files will do, or empty.
    void dropHint(const QString& note) const;
    // The row's checkbox and its name editor ask for these rather than editing
    // the stage, so the panel can make each an undo step (prim_actions.h).
    void activeChangeRequested(const PXR_NS::SdfPath& path, bool active);
    void renameRequested(const PXR_NS::SdfPath& path, const std::string& name);

private:
    // Pipelines' icons changing (prim_icons::setTypeIcon()) redraws them.
    usdcc::core::Signal<>::Connection m_iconsConnection;
    using PathSet = std::unordered_set<PXR_NS::SdfPath, PXR_NS::SdfPath::Hash>;
    struct Node {
        PXR_NS::SdfPath path;
        Node* parent = nullptr;
        std::vector<std::unique_ptr<Node>> children;
        int row = 0;  // among parent->children
        // An instance: its children are instance proxies.
        bool instance = false;
        // An instance whose instance proxies aren't loaded yet.
        bool unfetched = false;
        // Removed from the tree during a layout change: its indexes are made invalid.
        bool gone = false;
    };

    std::unique_ptr<Node> makeNode(const PXR_NS::UsdPrim& prim, Node* parent);
    void buildChildren(Node* node);
    Node* nodeForIndex(const QModelIndex& index) const;
    Node* nodeForPath(const PXR_NS::SdfPath& path) const;
    QModelIndex indexForNode(Node* node) const;
    // Drops the node and everything below it from m_nodes.
    void forget(Node* node);
    static void renumber(Node* node, size_t from = 0);
    // Matches the node's children to the stage's; `deep` are the kept
    // children read again all the way down (every one, when `all`).
    void syncChildren(Node* node, const PathSet& deep, bool all);
    // Puts persistent indexes right after rows moved, and drops those of rows gone.
    void fixPersistentRows();
    // Before a row signal in a resync: true when the rest of it goes quietly, inside one
    // layout change (begun here, the first time), rather than as row signals.
    bool quiet();
    // Ends the layout change quiet() began, if it did.
    void endQuiet();

    PXR_NS::UsdStageRefPtr m_stage;
    std::unique_ptr<Node> m_root;
    std::unordered_map<PXR_NS::SdfPath, Node*, PXR_NS::SdfPath::Hash> m_nodes;  // every loaded prim
    PathSet m_selectionAncestors;
    // A resync's row signals so far, and whether it went quiet (see quiet()). Rows removed
    // meanwhile are kept until the persistent indexes no longer point at them.
    int m_rowSignals = 0;
    bool m_quiet = false;
    std::vector<std::unique_ptr<Node>> m_removedQuietly;
    bool m_readOnly = false;
    QStringList m_foreignTypes;
    ForeignDropFunction m_foreignDrop;
    Qt::KeyboardModifiers m_dropModifiers;
    RowStatusFunction m_rowStatus;
};

}  // namespace usdcc::usd
