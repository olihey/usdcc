#include "usdcc/usd/asset_browser_view.h"

#include "usdcc/core/qt_text.h"
#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/ui/settings.h"
#include "usdcc/ui/theme.h"
#include "usdcc/usd/thumbnail_picture.h"
#include "usdcc/usd/thumbnail_service.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QHeaderView>
#include <QHelpEvent>
#include <QIcon>
#include <QItemSelectionModel>
#include <QListView>
#include <QPainter>
#include <QPixmap>
#include <QScrollBar>
#include <QSettings>
#include <QSlider>
#include <QStackedLayout>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QToolTip>
#include <QTreeView>
#include <QWheelEvent>

#include <algorithm>
#include <utility>

namespace usdcc::usd {

namespace {

using usdcc::ui::scaled::pixels;
namespace theme = usdcc::ui::theme;

constexpr int kPadding = 6;
constexpr int kNameLines = 2;
constexpr int kTileStep = 16;

bool isTile(const AssetEntry& entry) { return entry.kind != AssetEntry::Kind::Note && entry.kind != AssetEntry::Kind::Widget; }

// Four squares, in the theme's icon color, and on the accent of the checked button.
QIcon tilesIcon() {
    QIcon icon;
    for (const auto& [state, token] : {std::pair(QIcon::Off, theme::Token::Icon), std::pair(QIcon::On, theme::Token::OnAccent)}) {
        for (const int scale : {1, 2}) {
            QPixmap pixmap(16 * scale, 16 * scale);
            pixmap.setDevicePixelRatio(scale);
            pixmap.fill(Qt::transparent);
            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(theme::color(token));
            for (const QPointF corner : {QPointF(2, 2), QPointF(9, 2), QPointF(2, 9), QPointF(9, 9)}) {
                painter.drawRoundedRect(QRectF(corner, QSizeF(5, 5)), 1, 1);
            }
            painter.end();
            icon.addPixmap(pixmap, QIcon::Normal, state);
        }
    }
    return icon;
}

// A tile: the thumbnail, or the file's icon until there is one, with the name under it.
class TileDelegate final : public QStyledItemDelegate {
public:
    explicit TileDelegate(AssetBrowserView* owner) : QStyledItemDelegate(owner), m_owner(owner) {}

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const AssetEntry* entry = m_owner->model()->entry(index);
        const int line = QFontMetrics(option.font).lineSpacing();
        // A text, a button or the busy bar has a line of its own.
        if (!entry || !isTile(*entry)) return {m_owner->icons()->viewport()->width() - pixels(3 * kPadding), line + pixels(4 * kPadding)};
        const int side = pixels(m_owner->tileSide());
        return {side + 2 * pixels(kPadding), side + 3 * pixels(kPadding) + nameHeight(option.font)};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& given, const QModelIndex& index) const override {
        const AssetEntry* entry = m_owner->model()->entry(index);
        if (!entry) return;
        QStyleOptionViewItem option = given;
        initStyleOption(&option, index);
        if (!isTile(*entry)) {
            option.displayAlignment = Qt::AlignLeft | Qt::AlignVCenter;
            option.decorationSize = {};
            option.icon = {};
            QApplication::style()->drawControl(QStyle::CE_ItemViewItem, &option, painter, option.widget);
            return;
        }
        const QStyle* style = option.widget ? option.widget->style() : QApplication::style();
        style->drawPrimitive(QStyle::PE_PanelItemViewItem, &option, painter, option.widget);

        painter->save();
        const int padding = pixels(kPadding);
        const int side = pixels(m_owner->tileSide());
        const QRect picture(option.rect.x() + (option.rect.width() - side) / 2, option.rect.y() + padding, side, side);
        const qreal ratio = painter->device()->devicePixelRatioF();
        const ThumbnailRequest file = m_owner->thumbnailRequest(index);
        const QImage image = file.path.isEmpty() ? QImage() : m_owner->thumbnails().image(file, qRound(side * ratio));
        if (!image.isNull()) {
            // Never larger than it is.
            QSizeF size = QSizeF(image.size()) / ratio;
            if (size.width() > side || size.height() > side) size.scale(side, side, Qt::KeepAspectRatio);
            QRectF target(QPointF(), size);
            target.moveCenter(QRectF(picture).center());
            painter->setRenderHint(QPainter::SmoothPixmapTransform);
            painter->drawImage(target, image);
        } else {
            const int iconSide = std::max(pixels(kSmallestIcon), side / 2);
            QRect target(0, 0, iconSide, iconSide);
            target.moveCenter(picture.center());
            option.icon.paint(painter, target);
        }
        if (!file.path.isEmpty() && m_owner->thumbnails().isMaking(file)) paintMaking(painter, picture);

        const QRect name(option.rect.x() + padding, picture.bottom() + padding, option.rect.width() - 2 * padding,
                         nameHeight(option.font));
        painter->setFont(option.font);
        painter->setPen(theme::color(option.state & QStyle::State_Selected ? theme::Token::TextStrong : theme::Token::Text));
        // Its end says what the file is, so what is left out is in the middle.
        const int room = kNameLines * name.width() - 2 * option.fontMetrics.averageCharWidth();
        painter->drawText(name, Qt::AlignHCenter | Qt::AlignTop | Qt::TextWrapAnywhere,
                          option.fontMetrics.elidedText(entry->name, Qt::ElideMiddle, room));
        painter->restore();
    }

    // Three dots in the corner: its thumbnail is being made, which can take seconds.
    static void paintMaking(QPainter* painter, const QRect& picture) {
        const int dot = pixels(4);
        QRect badge(0, 0, 7 * dot, 3 * dot);
        badge.moveBottomRight(picture.bottomRight());
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        painter->setBrush(theme::color(theme::Token::Accent));
        painter->drawRoundedRect(badge, badge.height() / 2.0, badge.height() / 2.0);
        painter->setBrush(theme::color(theme::Token::OnAccent));
        for (const int at : {1, 3, 5}) painter->drawEllipse(badge.x() + at * dot, badge.y() + dot, dot, dot);
    }

    // What the other columns say in the details.
    bool helpEvent(QHelpEvent* event, QAbstractItemView* view, const QStyleOptionViewItem& option, const QModelIndex& index) override {
        const AssetEntry* entry = m_owner->model()->entry(index);
        if (event->type() != QEvent::ToolTip || !entry || entry->kind != AssetEntry::Kind::File) {
            return QStyledItemDelegate::helpEvent(event, view, option, index);
        }
        QStringList lines{entry->toolTip, core::byteSizeText(qint64(entry->size))};
        for (const int column : {int(AssetEntryModel::ModifiedColumn), int(AssetEntryModel::OriginColumn), int(AssetEntryModel::LabelsColumn)}) {
            lines << index.siblingAtColumn(column).data().toString();
        }
        lines.removeAll(QString());
        QToolTip::showText(event->globalPos(), lines.join(QLatin1Char('\n')), view);
        return true;
    }

private:
    // Measured as it is drawn: wrapped lines can be further apart than lineSpacing() says.
    int nameHeight(const QFont& font) const {
        if (m_nameHeight == 0 || font != m_nameFont) {
            const QString lines = QStringList(kNameLines, QStringLiteral("Mg")).join(QLatin1Char('\n'));
            m_nameFont = font;
            m_nameHeight = QFontMetrics(font).boundingRect(QRect(0, 0, 1000, 1000), Qt::AlignTop, lines).height();
        }
        return m_nameHeight;
    }

    static constexpr int kSmallestIcon = 56;
    AssetBrowserView* m_owner;
    mutable QFont m_nameFont;
    mutable int m_nameHeight = 0;
};

}  // namespace

AssetBrowserView::AssetBrowserView(QString host, QWidget* parent, ThumbnailService* thumbnails)
    : QWidget(parent),
      m_host(std::move(host)),
      m_thumbnails(thumbnails ? thumbnails : &ThumbnailService::instance()),
      m_model(new AssetEntryModel(this)),
      m_stack(new QStackedLayout(this)),
      m_details(new QTreeView(this)),
      m_icons(new QListView(this)),
      m_modeButton(new QToolButton(this)),
      m_slider(new QSlider(Qt::Horizontal, this)) {
    const QSettings settings = usdcc::ui::appSettings();
    m_tileSide = std::clamp(settings.value(m_host + QStringLiteral("/iconSize"), m_tileSide).toInt(), kSmallestTile, kLargestTile);

    m_details->setObjectName(QStringLiteral("assetDetails"));
    m_details->setModel(m_model);
    m_details->setRootIsDecorated(false);
    m_details->setItemsExpandable(false);
    m_details->setUniformRowHeights(false);
    QHeaderView* header = m_details->header();
    // Labels are shown after Modified; From keeps its number.
    header->moveSection(AssetEntryModel::LabelsColumn, AssetEntryModel::OriginColumn);
    header->setStretchLastSection(false);
    header->setSectionResizeMode(AssetEntryModel::NameColumn, QHeaderView::Stretch);
    header->resizeSection(AssetEntryModel::ModifiedColumn, header->fontMetrics().horizontalAdvance(QStringLiteral("0000-00-00 00:00")) + pixels(28));
    // Sorted by the column clicked, as it was last time.
    const QString columnKey = m_host + QStringLiteral("/sortColumn");
    const QString orderKey = m_host + QStringLiteral("/sortOrder");
    const int column = std::clamp(settings.value(columnKey, 0).toInt(), 0, int(AssetEntryModel::ColumnCount) - 1);
    header->setSortIndicator(column, settings.value(orderKey, 0).toInt() == 1 ? Qt::DescendingOrder : Qt::AscendingOrder);
    m_details->setSortingEnabled(true);
    connect(header, &QHeaderView::sortIndicatorChanged, this, [columnKey, orderKey](int section, Qt::SortOrder order) {
        QSettings stored = usdcc::ui::appSettings();
        stored.setValue(columnKey, section);
        stored.setValue(orderKey, order == Qt::DescendingOrder ? 1 : 0);
    });

    m_icons->setObjectName(QStringLiteral("assetIcons"));
    m_icons->setViewMode(QListView::IconMode);
    m_icons->setMovement(QListView::Static);
    m_icons->setResizeMode(QListView::Adjust);
    m_icons->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_icons->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_icons->setMouseTracking(true);
    m_icons->setItemDelegate(new TileDelegate(this));
    m_icons->setModel(m_model);
    delete m_icons->selectionModel();
    m_icons->setSelectionModel(m_details->selectionModel());

    m_modeButton->setObjectName(QStringLiteral("assetViewMode"));
    m_modeButton->setCheckable(true);
    m_modeButton->setStyleSheet(QStringLiteral("QToolButton { padding: 0; min-height: 0; min-width: 0; }"));
    m_modeButton->setIcon(tilesIcon());
    m_modeButton->setToolTip(tr("Icons, with a thumbnail of each file, or a list with details"));
    m_modeButton->setAccessibleName(tr("Icons"));
    theme::onChanged(m_modeButton, [this]() { m_modeButton->setIcon(tilesIcon()); });
    connect(m_modeButton, &QToolButton::toggled, this, [this](bool icons) { setMode(icons ? Mode::Icons : Mode::Details); });
    m_slider->setObjectName(QStringLiteral("assetTileSize"));
    m_slider->setRange(kSmallestTile, kLargestTile);
    m_slider->setPageStep(kTileStep);
    m_slider->setValue(m_tileSide);
    m_slider->setToolTip(tr("The size of the icons (also Ctrl and the wheel)"));
    m_slider->setAccessibleName(tr("Icon size"));
    m_slider->setVisible(false);
    usdcc::ui::scaled::fixedWidth(m_slider, 90);
    connect(m_slider, &QSlider::valueChanged, this, &AssetBrowserView::setTileSide);

    m_asking.setSingleShot(true);
    m_asking.setInterval(30);
    connect(&m_asking, &QTimer::timeout, this, &AssetBrowserView::askForThumbnails);
    connect(m_thumbnails, &ThumbnailService::changed, this, [this](const QString& path) {
        if (m_mode != Mode::Icons) return;
        m_icons->viewport()->update();
        if (path.isEmpty()) askSoon();
    });
    for (QAbstractItemView* view : {static_cast<QAbstractItemView*>(m_details), static_cast<QAbstractItemView*>(m_icons)}) {
        m_stack->addWidget(view);
        view->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(view, &QAbstractItemView::doubleClicked, this, &AssetBrowserView::opened);
        connect(view, &QWidget::customContextMenuRequested, this, [this, view](const QPoint& at) {
            Q_EMIT menuRequested(view->indexAt(at), view->viewport()->mapToGlobal(at));
        });
    }
    setMultipleSelection(false);
    m_icons->viewport()->installEventFilter(this);
    connect(m_icons->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() { askSoon(); });
    connect(m_icons->verticalScrollBar(), &QScrollBar::rangeChanged, this, [this]() { askSoon(); });
    // After the views' own slots, which let go of a reset model's row widgets.
    connect(m_model, &QAbstractItemModel::modelReset, this, [this]() {
        placeRowWidgets();
        askSoon();
    });
    connect(m_model, &QAbstractItemModel::rowsInserted, this, [this]() {
        placeRowWidgets();
        askSoon();
    });
    connect(m_model, &QAbstractItemModel::layoutChanged, this, [this]() { askSoon(); });
    connect(selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex& index) { Q_EMIT currentChanged(index); });
    connect(selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() { Q_EMIT selectionChanged(); });

    setFocusProxy(m_details);
    if (settings.value(m_host + QStringLiteral("/viewMode")).toString() == QStringLiteral("icons")) setMode(Mode::Icons);
}

AssetBrowserView::~AssetBrowserView() {
    m_thumbnails->want(this, {});
    // The views go after this, and their last words aren't for a half-gone object.
    m_icons->viewport()->removeEventFilter(this);
    disconnect(selectionModel(), nullptr, this, nullptr);
    disconnect(m_model, nullptr, this, nullptr);
}

QItemSelectionModel* AssetBrowserView::selectionModel() const { return m_details->selectionModel(); }

QAbstractItemView* AssetBrowserView::view() const {
    return m_mode == Mode::Icons ? static_cast<QAbstractItemView*>(m_icons) : static_cast<QAbstractItemView*>(m_details);
}

void AssetBrowserView::setMultipleSelection(bool multiple) {
    const auto mode = multiple ? QAbstractItemView::ExtendedSelection : QAbstractItemView::SingleSelection;
    m_details->setSelectionMode(mode);
    m_icons->setSelectionMode(mode);
}

void AssetBrowserView::setRowWidgets(std::function<QWidget*(const QString&, QWidget*)> make) {
    m_makeRowWidget = std::move(make);
    placeRowWidgets();
}

void AssetBrowserView::placeRowWidgets() {
    if (!m_makeRowWidget) return;
    QAbstractItemView* shown = view();
    QAbstractItemView* hidden = shown == m_icons ? static_cast<QAbstractItemView*>(m_details) : m_icons;
    for (int row = 0; row < m_model->rowCount(); ++row) {
        const QModelIndex index = m_model->index(row, AssetEntryModel::NameColumn);
        const AssetEntry* entry = m_model->entry(index);
        if (entry->kind != AssetEntry::Kind::Widget) continue;
        if (hidden->indexWidget(index)) hidden->setIndexWidget(index, nullptr);
        if (!shown->indexWidget(index)) shown->setIndexWidget(index, m_makeRowWidget(entry->id, shown->viewport()));
    }
}

QModelIndex AssetBrowserView::firstVisible() const {
    const QAbstractItemView* shown = view();
    for (int row = 0; row < m_model->rowCount(); ++row) {
        const QModelIndex index = m_model->index(row, AssetEntryModel::NameColumn);
        if (shown->visualRect(index).bottom() >= 0) return index;
    }
    return {};
}

void AssetBrowserView::setMode(Mode mode) {
    if (mode == m_mode) return;
    const QPersistentModelIndex top = firstVisible();
    const QPersistentModelIndex current = selectionModel()->currentIndex();
    const bool currentShown = current.isValid() && view()->viewport()->rect().intersects(view()->visualRect(current));
    const bool focused = hasFocus();
    m_mode = mode;
    m_stack->setCurrentWidget(view());
    setFocusProxy(view());
    if (focused) view()->setFocus();
    {
        const QSignalBlocker blocker(m_modeButton);
        m_modeButton->setChecked(mode == Mode::Icons);
    }
    m_slider->setVisible(mode == Mode::Icons);
    placeRowWidgets();
    layout()->activate();
    view()->doItemsLayout();
    if (top.isValid()) view()->scrollTo(top, QAbstractItemView::PositionAtTop);
    if (currentShown) view()->scrollTo(current);
    usdcc::ui::appSettings().setValue(m_host + QStringLiteral("/viewMode"),
                                      mode == Mode::Icons ? QStringLiteral("icons") : QStringLiteral("details"));
    askSoon();
}

void AssetBrowserView::setTileSide(int side) {
    side = std::clamp(side, kSmallestTile, kLargestTile);
    if (side == m_tileSide) return;
    const QPersistentModelIndex top = firstVisible();
    m_tileSide = side;
    m_slider->setValue(side);
    m_icons->doItemsLayout();
    if (m_mode == Mode::Icons && top.isValid()) m_icons->scrollTo(top, QAbstractItemView::PositionAtTop);
    usdcc::ui::appSettings().setValue(m_host + QStringLiteral("/iconSize"), side);
    askSoon();
}

const AssetEntry* AssetBrowserView::currentEntry() const { return m_model->entry(selectionModel()->currentIndex()); }

void AssetBrowserView::setCurrentIndex(const QModelIndex& index) { view()->setCurrentIndex(index); }

void AssetBrowserView::scrollTo(const QModelIndex& index) { view()->scrollTo(index); }

QStringList AssetBrowserView::selectedFiles() const {
    QStringList files;
    for (int row = 0; row < m_model->rowCount(); ++row) {
        const QModelIndex index = m_model->index(row, AssetEntryModel::NameColumn);
        const AssetEntry* entry = m_model->entry(index);
        if (entry->kind == AssetEntry::Kind::File && selectionModel()->isSelected(index)) files << entry->path;
    }
    return files;
}

ThumbnailRequest AssetBrowserView::thumbnailRequest(const QModelIndex& row) const {
    const AssetEntry* entry = m_model->entry(row);
    if (!entry || entry->kind != AssetEntry::Kind::File) return {};
    return {entry->path, entry->size, entry->modified, m_model->names()};
}

std::vector<ThumbnailRequest> AssetBrowserView::thumbnailsToMake(const QModelIndex& row) const {
    std::vector<ThumbnailRequest> files;
    const bool selected = row.isValid() && selectionModel()->isSelected(row);
    for (int each = 0; each < m_model->rowCount(); ++each) {
        const QModelIndex index = m_model->index(each, AssetEntryModel::NameColumn);
        if (selected ? !selectionModel()->isSelected(index) : each != row.row()) continue;
        ThumbnailRequest file = thumbnailRequest(index);
        if (ThumbnailService::canMake(file.path)) files.push_back(std::move(file));
    }
    return files;
}

void AssetBrowserView::makeThumbnails(std::vector<ThumbnailRequest> files) { m_thumbnails->make(std::move(files), true, m_context); }

void AssetBrowserView::makeMissingThumbnails() {
    std::vector<ThumbnailRequest> files;
    for (int row = 0; row < m_model->rowCount(); ++row) {
        ThumbnailRequest file = thumbnailRequest(m_model->index(row, AssetEntryModel::NameColumn));
        if (ThumbnailService::canMake(file.path) && m_thumbnails->image(file, 0).isNull()) files.push_back(std::move(file));
    }
    m_thumbnails->make(std::move(files), false, m_context);
}

void AssetBrowserView::askForThumbnails() {
    std::vector<ThumbnailRequest> files;
    if (m_mode == Mode::Icons && isVisible()) {
        const QRect screen = m_icons->viewport()->rect();
        const QRect around = screen.adjusted(0, -screen.height(), 0, screen.height());
        std::vector<ThumbnailRequest> later;
        for (int row = 0; row < m_model->rowCount(); ++row) {
            const QModelIndex index = m_model->index(row, AssetEntryModel::NameColumn);
            const QRect tile = m_icons->visualRect(index);
            if (!around.intersects(tile)) continue;
            ThumbnailRequest file = thumbnailRequest(index);
            if (!file.path.isEmpty()) (screen.intersects(tile) ? files : later).push_back(std::move(file));
        }
        files.insert(files.end(), std::make_move_iterator(later.begin()), std::make_move_iterator(later.end()));
    }
    m_thumbnails->want(this, std::move(files), qRound(pixels(m_tileSide) * devicePixelRatioF()), m_context);
}

bool AssetBrowserView::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_icons->viewport()) {
        if (event->type() == QEvent::Resize) askSoon();
        if (event->type() == QEvent::Wheel) {
            const auto* wheel = static_cast<QWheelEvent*>(event);
            if (wheel->modifiers().testFlag(Qt::ControlModifier) && wheel->angleDelta().y() != 0) {
                setTileSide(m_tileSide + (wheel->angleDelta().y() > 0 ? kTileStep : -kTileStep));
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void AssetBrowserView::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    askSoon();
}

void AssetBrowserView::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    m_asking.stop();
    m_thumbnails->want(this, {});
}

}  // namespace usdcc::usd
