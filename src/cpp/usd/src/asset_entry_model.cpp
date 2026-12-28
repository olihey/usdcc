#include "usdcc/usd/asset_entry_model.h"

#include "usdcc/core/qt_text.h"
#include "usdcc/ui/theme.h"

#include <QApplication>
#include <QDateTime>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPolygonF>
#include <QStyle>

#include <algorithm>
#include <numeric>
#include <utility>

namespace usdcc::usd {

namespace {

// The ".." row's icon: an arrow up, in the theme's strong text color (white on a dark theme),
// drawn as it's asked for so it follows the theme.
QIcon parentIcon() {
    QIcon icon;
    for (const int scale : {1, 2, 8}) {
        QPixmap pixmap(16 * scale, 16 * scale);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.scale(scale, scale);
        painter.setRenderHint(QPainter::Antialiasing);
        QPen pen(usdcc::ui::theme::color(usdcc::ui::theme::Token::TextStrong), 1.6);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        painter.setPen(pen);
        // An arrow up and to the left: the folder above.
        QPainterPath path;
        path.moveTo(13, 13);
        path.lineTo(13, 9);
        path.quadTo(13, 6, 10, 6);
        path.lineTo(4, 6);
        painter.drawPath(path);
        painter.drawPolyline(QPolygonF({QPointF(7, 3), QPointF(4, 6), QPointF(7, 9)}));
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

int rankOf(AssetEntry::Kind kind) {
    switch (kind) {
        case AssetEntry::Kind::Parent:
            return 0;
        case AssetEntry::Kind::Folder:
            return 1;
        case AssetEntry::Kind::File:
            return 2;
        default:
            return 3;
    }
}

}  // namespace

bool AssetEntryModel::isBefore(const AssetEntry& a, const AssetEntry& b) const {
    // The groups keep their order, whichever way the entries go.
    if (rankOf(a.kind) != rankOf(b.kind)) return rankOf(a.kind) < rankOf(b.kind);
    const AssetEntry& first = m_sortOrder == Qt::AscendingOrder ? a : b;
    const AssetEntry& second = m_sortOrder == Qt::AscendingOrder ? b : a;
    switch (m_sortColumn) {
        case SizeColumn:
            if (first.size != second.size) return first.size < second.size;
            break;
        case ModifiedColumn:
            if (first.modified != second.modified) return first.modified < second.modified;
            break;
        case OriginColumn:
            if (const int order = first.origin.compare(second.origin, Qt::CaseInsensitive)) return order < 0;
            break;
        case LabelsColumn:
            if (const int order = first.labels.compare(second.labels, Qt::CaseInsensitive)) return order < 0;
            break;
        default:
            break;
    }
    return first.name.compare(second.name, Qt::CaseInsensitive) < 0;
}

void AssetEntryModel::setEntries(std::vector<AssetEntry> entries) {
    beginResetModel();
    m_entries = std::move(entries);
    std::stable_sort(m_entries.begin(), m_entries.end(), [this](const AssetEntry& a, const AssetEntry& b) { return isBefore(a, b); });
    std::set<std::string> names;
    for (const AssetEntry& each : m_entries) {
        if (each.kind == AssetEntry::Kind::File) names.insert(each.name.toStdString());
    }
    m_names = std::make_shared<const std::set<std::string>>(std::move(names));
    endResetModel();
}

void AssetEntryModel::addEntry(AssetEntry entry) {
    const auto at = std::upper_bound(m_entries.begin(), m_entries.end(), entry,
                                     [this](const AssetEntry& a, const AssetEntry& b) { return isBefore(a, b); });
    const int row = static_cast<int>(at - m_entries.begin());
    beginInsertRows({}, row, row);
    m_entries.insert(at, std::move(entry));
    endInsertRows();
}

const AssetEntry* AssetEntryModel::entry(const QModelIndex& index) const {
    if (!index.isValid() || index.model() != this || index.row() >= rowCount()) return nullptr;
    return &m_entries[size_t(index.row())];
}

QModelIndex AssetEntryModel::find(const QString& name) const {
    const auto at = std::find_if(m_entries.begin(), m_entries.end(), [&name](const AssetEntry& each) { return each.name == name; });
    return at == m_entries.end() ? QModelIndex() : index(static_cast<int>(at - m_entries.begin()), NameColumn);
}

int AssetEntryModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : static_cast<int>(m_entries.size()); }

int AssetEntryModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(ColumnCount); }

QVariant AssetEntryModel::data(const QModelIndex& index, int role) const {
    const AssetEntry* each = entry(index);
    if (!each) return {};
    if (role == Qt::DisplayRole) {
        switch (index.column()) {
            case NameColumn:
                return each->name;
            case SizeColumn:
                return each->kind == AssetEntry::Kind::File ? core::byteSizeText(qint64(each->size)) : QString();
            case ModifiedColumn:
                return each->modified > 0
                           ? QDateTime::fromSecsSinceEpoch(qint64(each->modified)).toString(QStringLiteral("yyyy-MM-dd hh:mm"))
                           : QString();
            case OriginColumn:
                return each->origin;
            case LabelsColumn:
                return each->labels;
            default:
                return {};
        }
    }
    if (index.column() != NameColumn) return {};
    if (role == Qt::ToolTipRole) return each->toolTip;
    if (role == Qt::DecorationRole) {
        switch (each->kind) {
            case AssetEntry::Kind::Parent:
                return parentIcon();
            case AssetEntry::Kind::Folder:
                return QApplication::style()->standardIcon(QStyle::SP_DirIcon);
            case AssetEntry::Kind::File:
                return QApplication::style()->standardIcon(QStyle::SP_FileIcon);
            default:
                return {};
        }
    }
    return {};
}

QVariant AssetEntryModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return QAbstractTableModel::headerData(section, orientation, role);
    switch (section) {
        case NameColumn:
            return tr("Name");
        case SizeColumn:
            return tr("Size");
        case ModifiedColumn:
            return tr("Modified");
        case OriginColumn:
            return tr("From");
        case LabelsColumn:
            return tr("Labels");
        default:
            return {};
    }
}

Qt::ItemFlags AssetEntryModel::flags(const QModelIndex& index) const {
    const AssetEntry* each = entry(index);
    if (!each || each->kind == AssetEntry::Kind::Note) return Qt::NoItemFlags;
    if (each->kind == AssetEntry::Kind::Widget) return Qt::ItemIsEnabled;
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemNeverHasChildren;
}

void AssetEntryModel::sort(int column, Qt::SortOrder order) {
    if (column < 0 || column >= ColumnCount || (column == m_sortColumn && order == m_sortOrder)) return;
    m_sortColumn = column;
    m_sortOrder = order;
    Q_EMIT layoutAboutToBeChanged({}, QAbstractItemModel::VerticalSortHint);
    std::vector<int> rows(m_entries.size());
    std::iota(rows.begin(), rows.end(), 0);
    std::stable_sort(rows.begin(), rows.end(), [this](int a, int b) { return isBefore(m_entries[size_t(a)], m_entries[size_t(b)]); });
    std::vector<AssetEntry> sorted;
    std::vector<int> movedTo(rows.size());
    sorted.reserve(rows.size());
    for (const int row : rows) {
        movedTo[size_t(row)] = static_cast<int>(sorted.size());
        sorted.push_back(std::move(m_entries[size_t(row)]));
    }
    m_entries = std::move(sorted);
    const QModelIndexList before = persistentIndexList();
    QModelIndexList after;
    for (const QModelIndex& each : before) after << index(movedTo[size_t(each.row())], each.column());
    changePersistentIndexList(before, after);
    Q_EMIT layoutChanged({}, QAbstractItemModel::VerticalSortHint);
}

}  // namespace usdcc::usd
