#include "usdcc/usd/usd_prim_tree_model.h"

#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/prim_clipboard.h"
#include "usdcc/usd/prim_icons.h"

#include "usdcc/ui/theme.h"

#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primFlags.h>
#include <pxr/usd/usd/stage.h>

#include <QColor>
#include <QFont>
#include <QMimeData>
#include <QStringList>

#include <algorithm>
#include <iterator>
#include <map>

namespace usdcc::usd {

std::vector<PXR_NS::SdfPath> draggedPrimPaths(const QMimeData* data) {
    std::vector<PXR_NS::SdfPath> paths;
    const QString text = QString::fromUtf8(data->data(QString::fromLatin1(kPrimPathsMimeType)));
    for (const QString& path : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) paths.emplace_back(path.toStdString());
    return paths;
}

namespace {
// Ancestors of the selection: the selection's own color (app.qss, QTreeView
// selection-background-color: the accent at 18%) at half the opacity.
QColor ancestorBackground() {
    QColor color = usdcc::ui::theme::accent();
    color.setAlpha(23);  // 9% of 255
    return color;
}

// usdview's prim name colors (usdviewq/common.py UIPrimTypeColors). Other
// prims keep the theme's text color (app.qss, QTreeView color).
// The dark themes' are usdview's own.
QColor themed(usdcc::ui::theme::Token token, int alpha = 255) { return usdcc::ui::theme::color(token, alpha); }
// An inactive prim's color, darker (usdviewq/primViewItem.py HALF_DARKER); on a
// light background, where that would stand out, fainter.
constexpr int kInactiveDarker = 150;
QColor inactive(QColor color) {
    if (usdcc::ui::theme::isDark()) return color.darker(kInactiveDarker);
    color.setAlpha(color.alpha() * 55 / 100);
    return color;
}

// Row signals a resync sends before the rest of it goes inside one layout change
// (UsdPrimTreeModel::quiet()). Each costs a view and a filter proxy a pass over every
// row they show, as one layout change does; an edit under a few parents stays below it.
constexpr int kRowSignalsBeforeQuiet = 16;

// The prims an instance's children are: its instance proxies.
const PXR_NS::Usd_PrimFlagsPredicate kChildren = PXR_NS::UsdTraverseInstanceProxies(PXR_NS::UsdPrimAllPrimsPredicate);

// As usdview's PrimInfo (usdviewq/utils.cpp).
bool hasCompositionArcs(const PXR_NS::UsdPrim& prim) {
    return prim.HasAuthoredReferences() || prim.HasAuthoredPayloads() || prim.HasAuthoredInherits() ||
           prim.HasAuthoredSpecializes() || prim.HasVariantSets();
}

bool inPrototype(const PXR_NS::UsdPrim& prim) { return prim.IsInPrototype() || prim.IsInstanceProxy(); }

// usdview's color for the name, the first that applies; invalid for the
// theme's.
QColor nameColor(const PXR_NS::UsdPrim& prim) {
    if (prim.IsInstance()) return themed(usdcc::ui::theme::Token::PrimInstance);
    if (hasCompositionArcs(prim)) return themed(usdcc::ui::theme::Token::PrimArcs);
    if (inPrototype(prim)) return themed(usdcc::ui::theme::Token::PrimPrototype);
    return {};
}

// usdview's tooltip line, e.g. "Inactive Defined Xform Prim".
QString describe(const PXR_NS::UsdPrim& prim) {
    QString text = QStringLiteral("Prim");
    if (!prim.GetTypeName().IsEmpty()) text = QString::fromStdString(prim.GetTypeName().GetString()) + ' ' + text;
    if (inPrototype(prim)) text = QStringLiteral("Prototype ") + text;
    if (!prim.IsDefined()) {
        text = QStringLiteral("Undefined ") + text;
    } else if (prim.IsAbstract()) {
        text = QStringLiteral("Abstract ") + text;
    } else {
        text = QStringLiteral("Defined ") + text;
    }
    if (!prim.IsActive()) {
        text = QStringLiteral("Inactive ") + text;
    } else if (prim.IsInstance()) {
        text = QStringLiteral("Instanced ") + text;
    }
    return text;
}
}  // namespace

UsdPrimTreeModel::UsdPrimTreeModel(QObject* parent) : QAbstractItemModel(parent) {
    m_root = std::make_unique<Node>();
    m_root->path = PXR_NS::SdfPath::AbsoluteRootPath();
    m_iconsConnection = prim_icons::iconsChanged().connect([this]() {
        // Every row's decoration: the views ask again.
        Q_EMIT layoutAboutToBeChanged();
        Q_EMIT layoutChanged();
    });
}

void UsdPrimTreeModel::setStage(const PXR_NS::UsdStageRefPtr& stage) {
    m_stage = stage;
    refresh();
}

void UsdPrimTreeModel::setSelectedPaths(const std::vector<PXR_NS::SdfPath>& paths) {
    PathSet ancestors;
    for (const PXR_NS::SdfPath& path : paths) {
        for (PXR_NS::SdfPath parent = path.GetParentPath();
             !parent.IsEmpty() && parent != PXR_NS::SdfPath::AbsoluteRootPath(); parent = parent.GetParentPath()) {
            if (!ancestors.insert(parent).second) break;  // its ancestors are in already
        }
    }
    if (ancestors == m_selectionAncestors) {
        return;
    }
    // Repaint the rows that gain or lose the tint.
    std::vector<PXR_NS::SdfPath> changed;
    for (const PXR_NS::SdfPath& path : ancestors) {
        if (!m_selectionAncestors.count(path)) changed.push_back(path);
    }
    for (const PXR_NS::SdfPath& path : m_selectionAncestors) {
        if (!ancestors.count(path)) changed.push_back(path);
    }
    m_selectionAncestors = std::move(ancestors);
    // One signal per parent, over its rows that changed (#214: one per row was 21k signals
    // for a selection of 100k prims, each a search of the shown rows in the view).
    std::unordered_map<Node*, std::pair<int, int>> spans;
    for (const PXR_NS::SdfPath& path : changed) {
        const auto it = m_nodes.find(path);
        if (it == m_nodes.end()) continue;  // not loaded: nothing shows it
        const Node* node = it->second;
        const auto [span, fresh] = spans.try_emplace(node->parent, node->row, node->row);
        if (!fresh) {
            span->second.first = std::min(span->second.first, node->row);
            span->second.second = std::max(span->second.second, node->row);
        }
    }
    // In the tree's order: a view looks for each from where it found the last one.
    std::vector<std::pair<std::vector<int>, Node*>> parents;
    parents.reserve(spans.size());
    for (const auto& entry : spans) {
        std::vector<int> rows;
        for (const Node* up = entry.first; up && up != m_root.get(); up = up->parent) rows.push_back(up->row);
        std::reverse(rows.begin(), rows.end());
        parents.emplace_back(std::move(rows), entry.first);
    }
    std::sort(parents.begin(), parents.end());
    for (const auto& [rows, parent] : parents) {
        const auto [first, last] = spans.at(parent);
        const QModelIndex parentIndex = indexForNode(parent);
        Q_EMIT dataChanged(index(first, 0, parentIndex), index(last, 0, parentIndex), {Qt::BackgroundRole});
    }
}

void UsdPrimTreeModel::refresh() {
    beginResetModel();
    m_nodes.clear();
    m_root = std::make_unique<Node>();
    m_root->path = PXR_NS::SdfPath::AbsoluteRootPath();
    if (m_stage) {
        buildChildren(m_root.get());
    }
    endResetModel();
}

std::unique_ptr<UsdPrimTreeModel::Node> UsdPrimTreeModel::makeNode(const PXR_NS::UsdPrim& prim, Node* parent) {
    auto node = std::make_unique<Node>();
    node->path = prim.GetPath();
    node->parent = parent;
    node->instance = prim.IsInstance();
    m_nodes[node->path] = node.get();
    if (node->instance) {
        node->unfetched = true;  // its instance proxies come with fetchMore()
    } else {
        buildChildren(node.get());
    }
    return node;
}

void UsdPrimTreeModel::buildChildren(Node* node) {
    const PXR_NS::UsdPrim prim = m_stage->GetPrimAtPath(node->path);
    if (!prim) {
        return;
    }
    for (const auto& child : prim.GetFilteredChildren(kChildren)) node->children.push_back(makeNode(child, node));
    renumber(node);
}

void UsdPrimTreeModel::renumber(Node* node, size_t from) {
    for (size_t row = from; row < node->children.size(); ++row) node->children[row]->row = static_cast<int>(row);
}

void UsdPrimTreeModel::forget(Node* node) {
    node->gone = true;
    const auto it = m_nodes.find(node->path);
    if (it != m_nodes.end() && it->second == node) m_nodes.erase(it);
    for (const auto& child : node->children) forget(child.get());
}

void UsdPrimTreeModel::resync(const std::vector<PXR_NS::SdfPath>& paths) {
    if (!m_stage) return;
    // The prim paths, none below another: those below are read again with it.
    PathSet prims;
    for (const PXR_NS::SdfPath& path : paths) {
        if (path.IsAbsoluteRootPath() || path.IsPrimPath()) prims.insert(path);
    }
    if (prims.empty()) return;
    if (prims.count(PXR_NS::SdfPath::AbsoluteRootPath())) {
        syncChildren(m_root.get(), {}, true);
        endQuiet();
        return;
    }
    // Each grouped under the nearest ancestor the tree has: that one's children may
    // have changed. With it, the child it's under (itself, or an ancestor not loaded).
    std::map<PXR_NS::SdfPath, PathSet> groups;
    for (const PXR_NS::SdfPath& path : prims) {
        bool below = false;
        for (PXR_NS::SdfPath up = path.GetParentPath(); !up.IsEmpty() && !below; up = up.GetParentPath()) below = prims.count(up) > 0;
        if (below) continue;
        PXR_NS::SdfPath child = path;
        PXR_NS::SdfPath start = path.GetParentPath();
        while (!nodeForPath(start)) {
            child = start;
            start = start.GetParentPath();
        }
        groups[start].insert(child);
    }
    for (const auto& [start, children] : groups) {
        Node* node = nodeForPath(start);  // looked up again: an earlier group may have removed it
        if (node && !node->unfetched) syncChildren(node, children, false);
    }
    endQuiet();
}

bool UsdPrimTreeModel::quiet() {
    if (m_quiet) return true;
    if (++m_rowSignals <= kRowSignalsBeforeQuiet) return false;
    // #211: deleting 8,192 prims under 2,048 parents was 2,048 row removals, each
    // remapping the Outliner's filter proxy and the view: 85 s.
    Q_EMIT layoutAboutToBeChanged();
    m_quiet = true;
    return true;
}

void UsdPrimTreeModel::endQuiet() {
    m_rowSignals = 0;
    if (!m_quiet) return;
    fixPersistentRows();
    m_quiet = false;
    Q_EMIT layoutChanged();
    m_removedQuietly.clear();  // only now: until the persistent indexes moved, they pointed at these
}

void UsdPrimTreeModel::syncChildren(Node* node, const PathSet& deep, bool all) {
    const PXR_NS::UsdPrim prim = m_stage->GetPrimAtPath(node->path);
    std::vector<PXR_NS::UsdPrim> wanted;
    if (prim) {
        for (const auto& child : prim.GetFilteredChildren(kChildren)) wanted.push_back(child);
    }
    std::unordered_map<PXR_NS::SdfPath, size_t, PXR_NS::SdfPath::Hash> wantedAt;
    wantedAt.reserve(wanted.size());
    for (size_t i = 0; i < wanted.size(); ++i) wantedAt.emplace(wanted[i].GetPath(), i);
    const QModelIndex parentIndex = indexForNode(node);
    auto& children = node->children;

    // 1. Rows the stage no longer has, and those that became or stopped being an
    // instance (their children are something else now): removed, a run at a time
    // from the end, so the rows before stay where they are.
    std::vector<bool> gone(children.size());
    for (size_t i = 0; i < children.size(); ++i) {
        const auto it = wantedAt.find(children[i]->path);
        gone[i] = it == wantedAt.end() || wanted[it->second].IsInstance() != children[i]->instance;
    }
    for (size_t end = children.size(); end > 0;) {
        if (!gone[end - 1]) {
            --end;
            continue;
        }
        size_t first = end - 1;
        while (first > 0 && gone[first - 1]) --first;
        const bool silent = quiet();
        if (!silent) beginRemoveRows(parentIndex, static_cast<int>(first), static_cast<int>(end) - 1);
        std::vector<std::unique_ptr<Node>> removed(std::make_move_iterator(children.begin() + first),
                                                   std::make_move_iterator(children.begin() + end));
        children.erase(children.begin() + first, children.begin() + end);
        for (const auto& child : removed) forget(child.get());
        renumber(node, first);
        if (silent) {
            m_removedQuietly.insert(m_removedQuietly.end(), std::make_move_iterator(removed.begin()),
                                    std::make_move_iterator(removed.end()));
        } else {
            endRemoveRows();
        }
        end = first;  // `removed` is freed only now, after the views let go of the rows (quietly: in endQuiet())
    }

    // 2. Those left, in the stage's order (a reorder): moved, keeping their indexes.
    const auto before = [&](const std::unique_ptr<Node>& a, const std::unique_ptr<Node>& b) {
        return wantedAt.at(a->path) < wantedAt.at(b->path);
    };
    if (!std::is_sorted(children.begin(), children.end(), before)) {
        const bool silent = quiet();
        QList<QPersistentModelIndex> parents;
        if (!silent) {
            if (parentIndex.isValid()) parents << QPersistentModelIndex(parentIndex);
            Q_EMIT layoutAboutToBeChanged(parents, QAbstractItemModel::VerticalSortHint);
        }
        std::stable_sort(children.begin(), children.end(), before);
        renumber(node);
        if (!silent) {
            fixPersistentRows();
            Q_EMIT layoutChanged(parents, QAbstractItemModel::VerticalSortHint);
        }
    }

    // 3. The new ones, a run at a time.
    std::unordered_set<const Node*> added;
    size_t pos = 0;
    for (size_t j = 0; j < wanted.size();) {
        if (pos < children.size() && children[pos]->path == wanted[j].GetPath()) {
            ++pos;
            ++j;
            continue;
        }
        size_t k = j;
        while (k < wanted.size() && !(pos < children.size() && children[pos]->path == wanted[k].GetPath())) ++k;
        const bool silent = quiet();
        if (!silent) beginInsertRows(parentIndex, static_cast<int>(pos), static_cast<int>(pos + (k - j)) - 1);
        std::vector<std::unique_ptr<Node>> fresh;
        for (size_t m = j; m < k; ++m) {
            fresh.push_back(makeNode(wanted[m], node));
            added.insert(fresh.back().get());
        }
        children.insert(children.begin() + pos, std::make_move_iterator(fresh.begin()), std::make_move_iterator(fresh.end()));
        renumber(node, pos);
        if (!silent) endInsertRows();
        pos += k - j;
        j = k;
    }

    // 4. Those kept that were resynced: read again all the way down, and redrawn.
    int first = -1;
    int last = -1;
    for (const auto& child : children) {
        if (added.count(child.get()) || (!all && !deep.count(child->path))) continue;
        if (!child->unfetched) syncChildren(child.get(), {}, true);
        if (first < 0) first = child->row;
        last = child->row;
    }
    // Inside a layout change, the views ask for every row again anyway.
    if (first >= 0 && !m_quiet) Q_EMIT dataChanged(index(first, 0, parentIndex), index(last, 0, parentIndex));
}

void UsdPrimTreeModel::fixPersistentRows() {
    QModelIndexList from;
    QModelIndexList to;
    for (const QModelIndex& index : persistentIndexList()) {
        auto* node = static_cast<Node*>(index.internalPointer());
        if (node && node->gone) {
            from << index;
            to << QModelIndex();
        } else if (node && node->row != index.row()) {
            from << index;
            to << createIndex(node->row, index.column(), node);
        }
    }
    changePersistentIndexList(from, to);
}

UsdPrimTreeModel::Node* UsdPrimTreeModel::nodeForIndex(const QModelIndex& index) const {
    return index.isValid() ? static_cast<Node*>(index.internalPointer()) : m_root.get();
}

UsdPrimTreeModel::Node* UsdPrimTreeModel::nodeForPath(const PXR_NS::SdfPath& path) const {
    if (path == m_root->path) return m_root.get();
    const auto it = m_nodes.find(path);
    return it == m_nodes.end() ? nullptr : it->second;
}

QModelIndex UsdPrimTreeModel::indexForNode(Node* node) const {
    return !node || node == m_root.get() ? QModelIndex() : createIndex(node->row, 0, node);
}

bool UsdPrimTreeModel::hasChildren(const QModelIndex& parent) const {
    if (parent.column() > 0) return false;
    const Node* node = nodeForIndex(parent);
    if (!node->unfetched) return !node->children.empty();
    const PXR_NS::UsdPrim prim = m_stage ? m_stage->GetPrimAtPath(node->path) : PXR_NS::UsdPrim();
    return prim && !prim.GetFilteredChildren(kChildren).empty();
}

bool UsdPrimTreeModel::canFetchMore(const QModelIndex& parent) const {
    return parent.column() <= 0 && nodeForIndex(parent)->unfetched;
}

void UsdPrimTreeModel::fetchMore(const QModelIndex& parent) {
    Node* node = nodeForIndex(parent);
    if (!node->unfetched || !m_stage) return;
    node->unfetched = false;
    const PXR_NS::UsdPrim prim = m_stage->GetPrimAtPath(node->path);
    if (!prim) return;
    std::vector<PXR_NS::UsdPrim> children;
    for (const auto& child : prim.GetFilteredChildren(kChildren)) children.push_back(child);
    if (children.empty()) return;
    beginInsertRows(parent, 0, static_cast<int>(children.size()) - 1);
    for (const PXR_NS::UsdPrim& child : children) node->children.push_back(makeNode(child, node));
    renumber(node);
    endInsertRows();
}

QModelIndex UsdPrimTreeModel::fetchPath(const PXR_NS::SdfPath& path) {
    if (const auto it = m_nodes.find(path); it != m_nodes.end()) return indexForNode(it->second);
    // Not loaded (yet): down from the root, loading instance proxies on the way.
    Node* node = m_root.get();
    for (const PXR_NS::SdfPath& prefix : path.GetPrefixes()) {
        auto it = m_nodes.find(prefix);
        if (it == m_nodes.end()) {
            if (!node->unfetched) return {};
            fetchMore(indexForNode(node));
            it = m_nodes.find(prefix);
            if (it == m_nodes.end()) return {};
        }
        node = it->second;
    }
    return indexForNode(node);
}

PXR_NS::SdfPath UsdPrimTreeModel::pathForIndex(const QModelIndex& index) const {
    if (!index.isValid()) {
        return PXR_NS::SdfPath();
    }
    return static_cast<Node*>(index.internalPointer())->path;
}

QModelIndex UsdPrimTreeModel::indexForPath(const PXR_NS::SdfPath& path) const {
    const auto it = m_nodes.find(path);
    return it == m_nodes.end() ? QModelIndex() : createIndex(it->second->row, 0, it->second);
}

QModelIndex UsdPrimTreeModel::index(int row, int column, const QModelIndex& parent) const {
    if (!hasIndex(row, column, parent)) {
        return QModelIndex();
    }
    Node* parentNode = nodeForIndex(parent);
    if (!parentNode || row < 0 || static_cast<size_t>(row) >= parentNode->children.size()) {
        return QModelIndex();
    }
    return createIndex(row, column, parentNode->children[row].get());
}

QModelIndex UsdPrimTreeModel::parent(const QModelIndex& child) const {
    if (!child.isValid()) {
        return QModelIndex();
    }
    Node* parentNode = static_cast<Node*>(child.internalPointer())->parent;
    if (!parentNode || parentNode == m_root.get()) {
        return QModelIndex();
    }
    return createIndex(parentNode->row, 0, parentNode);
}

int UsdPrimTreeModel::rowCount(const QModelIndex& parent) const {
    if (parent.column() > 0) {
        return 0;
    }
    Node* node = parent.isValid() ? static_cast<Node*>(parent.internalPointer()) : m_root.get();
    return node ? static_cast<int>(node->children.size()) : 0;
}

int UsdPrimTreeModel::columnCount(const QModelIndex&) const { return 1; }

QVariant UsdPrimTreeModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || !m_stage) {
        return {};
    }
    Node* node = static_cast<Node*>(index.internalPointer());
    const PXR_NS::UsdPrim prim = m_stage->GetPrimAtPath(node->path);
    if (!prim) {
        return {};
    }

    switch (role) {
        case Qt::DisplayRole:
        case Qt::EditRole:
            return QString::fromStdString(node->path.GetName());
        case Qt::DecorationRole:
            return prim_icons::icon(prim);  // faded for an inactive prim
        case Qt::ForegroundRole: {
            if (m_rowStatus) {
                const RowStatus status = m_rowStatus(prim);
                if (!status.usable) return themed(usdcc::ui::theme::Token::Ink, 64);
                if (status.warning) return themed(usdcc::ui::theme::Token::Warning);
            }
            const QColor color = nameColor(prim);
            if (!prim.IsActive()) return inactive(color.isValid() ? color : themed(usdcc::ui::theme::Token::Ink, 191));
            if (color.isValid()) return color;
            break;  // the theme's
        }
        case Qt::BackgroundRole:
            if (isSelectionAncestor(node->path)) {
                return ancestorBackground();
            }
            break;
        case Qt::FontRole: {
            // usdview's UIFonts: the specifier, by weight. Only these are set;
            // the view's font gives the rest (size, family).
            QFont font;
            if (prim.IsAbstract()) {
                font.setWeight(QFont::Normal);
            } else if (!prim.IsDefined()) {
                font.setWeight(QFont::Light);
                font.setItalic(true);
            } else {
                font.setWeight(QFont::Bold);
            }
            return font;
        }
        case Qt::CheckStateRole:
            if (m_readOnly || prim.IsInstanceProxy()) break;  // read-only: no checkbox
            return prim.IsActive() ? Qt::Checked : Qt::Unchecked;
        case Qt::ToolTipRole: {
            QString tip = QString::fromStdString(node->path.GetString()) + QLatin1Char('\n') + describe(prim);
            if (hasCompositionArcs(prim)) tip += tr("\nHas composition arcs");
            if (m_rowStatus) {
                const RowStatus status = m_rowStatus(prim);
                if (!status.note.isEmpty()) tip += QLatin1Char('\n') + status.note;
            }
            return tip;
        }
        default:
            break;
    }
    return {};
}

bool UsdPrimTreeModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (!index.isValid() || !m_stage || m_readOnly) {
        return false;
    }
    Node* node = static_cast<Node*>(index.internalPointer());
    PXR_NS::UsdPrim prim = m_stage->GetPrimAtPath(node->path);
    if (!prim_actions::isEditable(prim)) {
        return false;  // an instance proxy, or a prim outside the variant being edited
    }

    // Not edited here: the panel makes each an undo step (prim_actions); the
    // stage's change notice then rebuilds the tree.
    if (role == Qt::EditRole) {
        const std::string newName = value.toString().toStdString();
        if (newName.empty() || newName == node->path.GetName() || !PXR_NS::SdfPath::IsValidIdentifier(newName)) {
            return false;
        }
        Q_EMIT renameRequested(node->path, newName);
        return true;
    }

    if (role == Qt::CheckStateRole) {
        Q_EMIT activeChangeRequested(node->path, value.toInt() == Qt::Checked);
        return true;
    }

    return false;
}

Qt::ItemFlags UsdPrimTreeModel::flags(const QModelIndex& index) const {
    if (!index.isValid()) {
        // The empty space below the rows: the root.
        return m_stage && !m_readOnly ? Qt::ItemIsDropEnabled : Qt::NoItemFlags;
    }
    const PXR_NS::UsdPrim prim = m_stage ? m_stage->GetPrimAtPath(pathForIndex(index)) : PXR_NS::UsdPrim();
    // Enabled, so a greyed row can still be expanded to reach what's under it.
    if (prim && m_rowStatus && !m_rowStatus(prim).usable) return Qt::ItemIsEnabled;
    if (m_readOnly || (prim && prim.IsInstanceProxy())) {
        return Qt::ItemIsEnabled | Qt::ItemIsSelectable;  // read-only
    }
    if (prim && !prim_actions::isEditable(prim)) return Qt::ItemIsEnabled | Qt::ItemIsSelectable;  // outside a variant being edited
    // Inside a variant being edited a prim can be activated, but not renamed.
    Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled;
    if (!prim || prim_actions::canRename(prim)) flags |= Qt::ItemIsEditable;
    return flags;
}

QStringList UsdPrimTreeModel::mimeTypes() const { return QStringList{QString::fromLatin1(kPrimPathsMimeType)} + m_foreignTypes; }

QMimeData* UsdPrimTreeModel::mimeData(const QModelIndexList& indexes) const {
    QStringList paths;
    for (const QModelIndex& index : indexes) {
        const QString path = QString::fromStdString(pathForIndex(index).GetString());
        if (!paths.contains(path)) paths << path;
    }
    auto* data = new QMimeData;
    data->setData(QString::fromLatin1(kPrimPathsMimeType), paths.join(QLatin1Char('\n')).toUtf8());
    // Which stage they are of (docs/in-progress/CROSS_STAGE.md §3): the paths alone would mean
    // another stage's own prims to its tree.
    if (m_stage) {
        data->setData(QString::fromLatin1(prim_clipboard::kOriginMimeType),
                      prim_clipboard::originData(prim_clipboard::originFor(m_stage, draggedPrimPaths(data))));
    }
    return data;
}

void UsdPrimTreeModel::setForeignDrop(const QStringList& mimeTypes, ForeignDropFunction drop) {
    m_foreignTypes = mimeTypes;
    m_foreignDrop = std::move(drop);
}

// Its own rows are only ever moved.
Qt::DropActions UsdPrimTreeModel::supportedDragActions() const { return Qt::MoveAction; }

// A copy as well: what a drop of files is accepted as (docs/done/FILE_DROP.md §6).
Qt::DropActions UsdPrimTreeModel::supportedDropActions() const { return Qt::MoveAction | Qt::CopyAction; }

bool UsdPrimTreeModel::canDropMimeData(const QMimeData* data, Qt::DropAction action, int row, int, const QModelIndex& parent) const {
    if (!m_stage || m_readOnly || !data) return false;
    const PXR_NS::SdfPath parentPath = parent.isValid() ? pathForIndex(parent) : PXR_NS::SdfPath::AbsoluteRootPath();
    if (data->hasFormat(QString::fromLatin1(kPrimPathsMimeType))) {
        // Only this stage's own rows: a drag that doesn't say it is of this stage isn't moved.
        const prim_clipboard::Origin from =
            prim_clipboard::originFromData(data->data(QString::fromLatin1(prim_clipboard::kOriginMimeType)));
        if (!from.isStage(m_stage)) {
            // Another stage's rows are never moved here. What they do is the panel's to
            // say (docs/in-progress/CROSS_STAGE.md §6.2), whatever action the drag carries.
            QString note = from.known() && !from.fromThisProcess() ? tr("Copy and paste to bring prims from another usdcc")
                                                                   : tr("Copy and paste to bring prims from another stage");
            const bool can = from.known() && from.fromThisProcess() && m_foreignDrop &&
                             m_foreignDrop({data, parentPath, row, m_dropModifiers, false}, &note);
            Q_EMIT dropHint(note);
            return can;
        }
        if (action != Qt::MoveAction) return false;
        const QString why = prim_actions::whyNotDrop(m_stage, draggedPrimPaths(data), parentPath);
        Q_EMIT dropHint(why);
        return why.isEmpty();
    }
    if (!m_foreignDrop) return false;
    QString note;
    const bool can = m_foreignDrop({data, parentPath, row, m_dropModifiers, false}, &note);
    Q_EMIT dropHint(note);
    return can;
}

bool UsdPrimTreeModel::dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column, const QModelIndex& parent) {
    if (!canDropMimeData(data, action, row, column, parent)) return false;
    const PXR_NS::SdfPath parentPath = parent.isValid() ? pathForIndex(parent) : PXR_NS::SdfPath::AbsoluteRootPath();
    const bool ownRows =
        data->hasFormat(QString::fromLatin1(kPrimPathsMimeType)) &&
        prim_clipboard::originFromData(data->data(QString::fromLatin1(prim_clipboard::kOriginMimeType))).isStage(m_stage);
    if (ownRows) {
        Q_EMIT dropRequested(draggedPrimPaths(data), parentPath, row);
        return true;
    }
    QString note;
    const bool done = m_foreignDrop({data, parentPath, row, m_dropModifiers, true}, &note);
    Q_EMIT dropHint(QString());  // the hover is over
    return done;
}

QVariant UsdPrimTreeModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation == Qt::Horizontal && section == 0 && role == Qt::DisplayRole) {
        return tr("Name");
    }
    return {};
}

}  // namespace usdcc::usd
