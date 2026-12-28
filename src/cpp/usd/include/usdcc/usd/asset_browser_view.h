#pragma once

// A folder's entries as details or as icons (docs/in-progress/ASSET_BROWSER.md §5): the Open
// dialog's list. Both show the same model and share the selection; switching keeps the sort order
// and the position. Only the icons ask for thumbnails, and only for the rows on screen and near it.

#include "usdcc/core/export.h"
#include "usdcc/usd/asset_entry_model.h"

#include <pxr/usd/ar/resolverContext.h>

#include <QModelIndex>
#include <QPoint>
#include <QString>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <vector>

class QAbstractItemView;
class QItemSelectionModel;
class QListView;
class QSlider;
class QStackedLayout;
class QToolButton;
class QTreeView;

namespace usdcc::usd {

class ThumbnailService;
struct ThumbnailRequest;

class USDCC_USD_UI_API AssetBrowserView : public QWidget {
    Q_OBJECT

public:
    enum class Mode {
        Details,
        Icons
    };
    // A tile's thumbnail, in pixels at 100% UI scale.
    static constexpr int kSmallestTile = 64;
    static constexpr int kLargestTile = 256;

    // `host` names what keeps its mode, tile size and sort order in usdcc.ini ("AssetPicker").
    // `thumbnails` null: the app's.
    explicit AssetBrowserView(QString host, QWidget* parent = nullptr, ThumbnailService* thumbnails = nullptr);
    ~AssetBrowserView() override;

    AssetEntryModel* model() const { return m_model; }
    QItemSelectionModel* selectionModel() const;
    // The stage's, so a server's path means its environment's servers.
    void setResolverContext(const PXR_NS::ArResolverContext& context) { m_context = context; }
    // Several rows at once: Shift and Ctrl/Cmd.
    void setMultipleSelection(bool multiple);
    // Makes the widget of a row of AssetEntry::Kind::Widget, given its id. Asked again when the
    // mode changes, so what it shows is kept elsewhere.
    void setRowWidgets(std::function<QWidget*(const QString& id, QWidget* parent)> make);

    Mode mode() const { return m_mode; }
    void setMode(Mode mode);
    int tileSide() const { return m_tileSide; }
    void setTileSide(int side);
    // For the host to place: checked for icons; and the tile size, shown with the icons.
    QToolButton* modeButton() const { return m_modeButton; }
    QSlider* sizeSlider() const { return m_slider; }

    // The one row whose entry is the current; null without one.
    const AssetEntry* currentEntry() const;
    void setCurrentIndex(const QModelIndex& index);
    void scrollTo(const QModelIndex& index);
    // The files selected, in the list's order.
    QStringList selectedFiles() const;

    // The two views themselves, the one in use among them.
    QTreeView* details() const { return m_details; }
    QListView* icons() const { return m_icons; }
    QAbstractItemView* view() const;

    // `row`'s file as the thumbnail service takes it. An empty path for a row that isn't a file.
    ThumbnailRequest thumbnailRequest(const QModelIndex& row) const;
    ThumbnailService& thumbnails() const { return *m_thumbnails; }
    // The files a menu on `row` is about, of those a thumbnail can be made of: the selected ones
    // when it is one of them, else its own.
    std::vector<ThumbnailRequest> thumbnailsToMake(const QModelIndex& row) const;
    // Render Thumbnail, for these or for all the folder has.
    void makeThumbnails(std::vector<ThumbnailRequest> files);
    void makeMissingThumbnails();

Q_SIGNALS:
    // Double-clicked.
    void opened(const QModelIndex& index);
    void currentChanged(const QModelIndex& index);
    void selectionChanged();
    // A right-click, on `index` or, when it's invalid, beside the rows.
    void menuRequested(const QModelIndex& index, const QPoint& globalPosition);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void placeRowWidgets();
    // Tells the service what's on screen, soon: once for a burst of scrolling.
    void askSoon() { m_asking.start(); }
    void askForThumbnails();
    // The first row on screen in the view in use.
    QModelIndex firstVisible() const;

    QString m_host;
    ThumbnailService* m_thumbnails;
    PXR_NS::ArResolverContext m_context;
    AssetEntryModel* m_model;
    QStackedLayout* m_stack;
    QTreeView* m_details;
    QListView* m_icons;
    QToolButton* m_modeButton;
    QSlider* m_slider;
    std::function<QWidget*(const QString&, QWidget*)> m_makeRowWidget;
    QTimer m_asking;
    Mode m_mode = Mode::Details;
    int m_tileSide = 112;
};

}  // namespace usdcc::usd
