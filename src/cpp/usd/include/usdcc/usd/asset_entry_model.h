#pragma once

// A folder's entries as a model (docs/in-progress/ASSET_BROWSER.md §5, §6): what AssetBrowserView
// shows, in the Open dialog for now one folder at a time. Sorted by any column, ".." stays on top,
// folders above files, and rows that aren't entries at the bottom, either way.

#include "usdcc/core/export.h"

#include <QAbstractTableModel>
#include <QString>

#include <memory>
#include <set>
#include <string>
#include <vector>

namespace usdcc::usd {

struct USDCC_USD_UI_API AssetEntry {
    enum class Kind {
        Parent,  // the ".." row
        Folder,
        File,
        Note,    // a text in place of entries: why there are none
        Widget,  // a row the view's owner draws: a busy bar, a button
    };
    Kind kind = Kind::File;
    QString name;
    QString path;  // on disk, or a server's logical path
    quint64 size = 0;
    double modified = 0;  // seconds since the epoch; 0 when not known
    QString origin;       // the server it came from, when there are several
    QString labels;       // of its revisions, as shown
    QString toolTip;
    QString id;  // a Widget's: what tells its owner which it is
};

class USDCC_USD_UI_API AssetEntryModel : public QAbstractTableModel {
    Q_OBJECT

public:
    enum Column {
        NameColumn,
        SizeColumn,
        ModifiedColumn,
        OriginColumn,
        LabelsColumn,
        ColumnCount
    };

    using QAbstractTableModel::QAbstractTableModel;

    // In place of what it has, in the order sorted by.
    void setEntries(std::vector<AssetEntry> entries);
    // One more, at its place.
    void addEntry(AssetEntry entry);
    // Null for an index that isn't this model's.
    const AssetEntry* entry(const QModelIndex& index) const;
    const std::vector<AssetEntry>& entries() const { return m_entries; }
    // The first of that name; an invalid index without one.
    QModelIndex find(const QString& name) const;
    // The names here, for the thumbnails other tools leave beside a file.
    std::shared_ptr<const std::set<std::string>> names() const { return m_names; }

    int sortColumn() const { return m_sortColumn; }
    Qt::SortOrder sortOrder() const { return m_sortOrder; }

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

private:
    bool isBefore(const AssetEntry& a, const AssetEntry& b) const;

    std::vector<AssetEntry> m_entries;
    std::shared_ptr<const std::set<std::string>> m_names = std::make_shared<const std::set<std::string>>();
    int m_sortColumn = NameColumn;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
};

}  // namespace usdcc::usd
