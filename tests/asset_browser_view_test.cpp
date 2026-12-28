// AssetBrowserView and its model (docs/in-progress/ASSET_BROWSER.md §5): details and icons over the
// same rows, what switching keeps, and which rows ask for a thumbnail. The Open dialog's own tests
// are in asset_picker_test.cpp. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/asset_browser_view.h"
#include "usdcc/usd/asset_picker.h"
#include "usdcc/usd/thumbnail_service.h"

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QHeaderView>
#include <QImage>
#include <QItemSelectionModel>
#include <QLabel>
#include <QListView>
#include <QPixmap>
#include <QSlider>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>

#include <chrono>
#include <thread>
#include <vector>

using namespace usdcc::usd;
using Mode = AssetBrowserView::Mode;
using State = ThumbnailService::State;

namespace {

struct ScopedScale {
    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale{*static_cast<QApplication*>(QCoreApplication::instance()), dir.filePath(QStringLiteral("ui.ini"))};
};

template <class Done>
bool waitUntil(Done done) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 10000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

AssetEntry fileEntry(const QString& path, quint64 size, double modified) {
    AssetEntry entry;
    entry.name = path.section('/', -1);
    entry.path = path;
    entry.size = size;
    entry.modified = modified;
    return entry;
}

QStringList names(const AssetEntryModel* model) {
    QStringList out;
    for (const AssetEntry& entry : model->entries()) out << entry.name;
    return out;
}

bool isOnScreen(const AssetBrowserView& view, const QModelIndex& index) {
    return view.view()->viewport()->rect().intersects(view.view()->visualRect(index));
}

}  // namespace

USDCC_TEST(asset_browser_model_sorts) {
    AssetEntryModel model;
    AssetEntry parent;
    parent.kind = AssetEntry::Kind::Parent;
    parent.name = "..";
    AssetEntry folder;
    folder.kind = AssetEntry::Kind::Folder;
    folder.name = "zeta";
    AssetEntry more;
    more.kind = AssetEntry::Kind::Widget;
    more.id = "more";
    model.setEntries({more, fileEntry("/b.usd", 5, 30), fileEntry("/A.usd", 9, 10), folder, fileEntry("/c.usd", 1, 20), parent});
    CHECK(names(&model) == QStringList({"..", "zeta", "A.usd", "b.usd", "c.usd", ""}), "by name: %s", qPrintable(names(&model).join(',')));
    const QPersistentModelIndex kept = model.find("b.usd");
    model.sort(AssetEntryModel::SizeColumn, Qt::DescendingOrder);
    CHECK(names(&model) == QStringList({"..", "zeta", "A.usd", "b.usd", "c.usd", ""}) && kept.row() == 3, "by size, the biggest first: %s",
          qPrintable(names(&model).join(',')));
    model.sort(AssetEntryModel::ModifiedColumn, Qt::AscendingOrder);
    CHECK(names(&model) == QStringList({"..", "zeta", "A.usd", "c.usd", "b.usd", ""}) && kept.data().toString() == "b.usd",
          "by time, a kept index with its row: %s", qPrintable(names(&model).join(',')));
    model.addEntry(fileEntry("/d.usd", 1, 15));
    CHECK(names(&model).indexOf("d.usd") == 3, "one more, at its place: %s", qPrintable(names(&model).join(',')));
    CHECK(!model.flags(model.index(0, 0)).testFlag(Qt::ItemIsEditable) && !model.flags(model.index(6, 0)).testFlag(Qt::ItemIsSelectable),
          "a button's row isn't selected");
}

USDCC_TEST(asset_browser_switching_modes) {
    TestSettings settings;
    ScopedScale scale;
    QTemporaryDir dir;
    ThumbnailService service(dir.filePath("cache"));
    std::vector<AssetEntry> entries;
    for (int i = 0; i < 300; ++i) entries.push_back(fileEntry(QStringLiteral("/none/%1.usd").arg(i, 3, 10, QLatin1Char('0')), quint64(1000 - i), i));
    AssetEntry note;
    note.kind = AssetEntry::Kind::Widget;
    note.id = "more";
    entries.push_back(note);
    {
        AssetBrowserView view("ViewTest", nullptr, &service);
        view.setMultipleSelection(true);
        view.setRowWidgets([](const QString& id, QWidget* parent) {
            auto* label = new QLabel(id, parent);
            label->setObjectName("rowWidget");
            return label;
        });
        view.resize(600, 400);
        view.model()->setEntries(entries);
        view.show();
        QCoreApplication::processEvents();
        CHECK(view.mode() == Mode::Details && view.sizeSlider()->isHidden() && view.view() == view.details(), "details at first");
        view.details()->sortByColumn(AssetEntryModel::SizeColumn, Qt::AscendingOrder);
        const QStringList order = names(view.model());
        CHECK(order.front() == "299.usd", "by size: %s", qPrintable(order.front()));

        view.setCurrentIndex(view.model()->find("150.usd"));
        view.selectionModel()->select(view.model()->find("152.usd"), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        const QStringList chosen = view.selectedFiles();
        CHECK(chosen == QStringList({"/none/152.usd", "/none/150.usd"}), "two selected, in the list's order: %s", qPrintable(chosen.join(',')));

        view.modeButton()->click();
        CHECK(view.mode() == Mode::Icons && view.view()->isVisible() && !view.details()->isVisible(), "the button shows icons");
        CHECK(names(view.model()) == order && view.selectedFiles() == chosen && view.currentEntry() && view.currentEntry()->name == "150.usd",
              "the order, the selection and the current row are kept");
        CHECK(isOnScreen(view, view.model()->find("150.usd")), "and the row is on screen");
        const QRect tile = view.view()->visualRect(view.model()->find("150.usd"));
        CHECK(tile.width() > view.tileSide() && tile.width() < 2 * view.tileSide(), "in a tile: %d", tile.width());
        const QModelIndex last = view.model()->index(view.model()->rowCount() - 1, 0);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        CHECK(view.findChildren<QLabel*>("rowWidget").size() == 1 && view.icons()->indexWidget(last), "a row's widget goes along");
        CHECK(view.view()->visualRect(last).width() > view.width() / 2, "with a line of its own");

        view.setTileSide(200);
        CHECK(view.view()->visualRect(view.model()->find("150.usd")).width() > 200 && view.sizeSlider()->value() == 200, "tiles grow");
        view.modeButton()->click();
        CHECK(view.mode() == Mode::Details && view.selectedFiles() == chosen && isOnScreen(view, view.model()->find("150.usd")),
              "and back in the details");
        CHECK(view.selectionModel()->isRowSelected(view.model()->find("150.usd").row()), "the whole row selected");
        view.setMode(Mode::Icons);
    }
    AssetBrowserView again("ViewTest", nullptr, &service);
    CHECK(again.mode() == Mode::Icons && again.tileSide() == 200 && again.model()->sortColumn() == AssetEntryModel::SizeColumn,
          "the next one starts as this one was left");
    AssetBrowserView other("AnotherHost", nullptr, &service);
    CHECK(other.mode() == Mode::Details && other.model()->sortColumn() == AssetEntryModel::NameColumn, "but not another host's");
}

USDCC_TEST(asset_browser_asks_for_what_is_on_screen) {
    TestSettings settings;
    ScopedScale scale;
    defineThumbnailSettings();
    QTemporaryDir dir;
    std::vector<AssetEntry> entries;
    QImage picture(64, 64, QImage::Format_RGB32);
    picture.fill(Qt::red);
    for (int i = 0; i < 200; ++i) {
        const QString file = dir.filePath(QStringLiteral("%1.png").arg(i, 3, 10, QLatin1Char('0')));
        picture.save(file);
        entries.push_back(fileEntry(file, 100, 1000));
    }
    ThumbnailService service(dir.filePath("cache"));
    AssetBrowserView view("ViewTest", nullptr, &service);
    view.resize(500, 400);
    view.model()->setEntries(entries);
    view.show();
    const auto stateOf = [&](int row) { return service.state(view.thumbnailRequest(view.model()->index(row, 0))); };
    const auto settle = [&]() {
        for (int i = 0; i < 30; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    settle();
    CHECK(stateOf(0) == State::Unknown, "the details ask for none");
    view.setMode(Mode::Icons);
    CHECK(waitUntil([&]() { return stateOf(0) == State::Ready; }), "the icons do");
    CHECK(stateOf(199) == State::Unknown, "not for a row far down");
    const QImage shown = view.icons()->viewport()->grab().toImage();
    const QPoint center = view.icons()->visualRect(view.model()->index(0, 0)).center();
    bool red = false;
    for (int y = 0; y < center.y() && !red; ++y) red = shown.pixelColor(center.x(), y) == QColor(Qt::red);
    CHECK(red, "and draw it");
    view.scrollTo(view.model()->index(199, 0));
    CHECK(waitUntil([&]() { return stateOf(199) == State::Ready; }), "until it's scrolled to");
    CHECK(stateOf(100) == State::Unknown, "what was scrolled past isn't made: %d", int(stateOf(100)));
}
