// The asset picker (docs/in-progress/ASSET_PICKER.md): browsing a source and the disk, filters, the
// scheme rules, favourites, recent folders and relative paths, an item's menu with its path's
// commands, on a fake source registered here. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/assets/activity.h"
#include "usdcc/assets/versioning.h"
#include "usdcc/core/settings.h"
#include "usdcc/ui/category_section.h"
#include "usdcc/ui/file_manager.h"
#include "usdcc/usd/asset_path_actions.h"
#include "usdcc/usd/asset_browser_view.h"
#include "usdcc/usd/asset_entry_model.h"
#include "usdcc/usd/asset_picker.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/asset_settings.h"
#include "usdcc/usd/asset_sources.h"
#include "usdcc/ui/scale_controller.h"

#include <pxr/usd/sdf/layer.h>

#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QRadioButton>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace usdcc::usd;

namespace {

// pickertest://alpha/ holds a USD file, a texture and a folder; pickertest://broken/ fails;
// pickertest://slow/ takes its time.
class FakeSource final : public AssetSource {
public:
    std::atomic<int> lists{0};

    std::string id() const override { return "test.picker"; }
    std::string label() const override { return "Picker test"; }
    std::vector<std::string> schemes() const override { return {"pickertest"}; }
    std::vector<AssetRoot> roots(const std::string&, const PXR_NS::ArResolverContext&) const override {
        return {{"alpha", "pickertest://alpha/"}, {"slow", "pickertest://slow/"}};
    }
    std::vector<AssetListEntry> list(const std::string& uri, const PXR_NS::ArResolverContext&,
                                     usdcc::assets::Cancel& cancel) override {
        ++lists;
        if (uri == "pickertest://alpha/") {
            return {{"shot.usda", false, 2048, 1700000000.0, "test"},
                    {"wood.png", false, 10, 0, "prod"},
                    {"chars", true, 0, 0, {}}};
        }
        if (uri == "pickertest://alpha/chars/") return {{"hero.usd", false, 1, 0, {}}};
        // Files with labels on their revisions (docs/done/REVISION_LABELS.md §4.3).
        if (uri == "pickertest://alpha/props/") {
            return {{"crate.usd", false, 1, 0, {}, {{"review", "9"}, {"approved", "7"}}},
                    {"lamp.usd", false, 1, 0, {}, {{"review", "2"}}},
                    {"plain.usd", false, 1, 0, {}, {}},
                    {"tex", true, 0, 0, {}, {}}};
        }
        if (uri == "pickertest://locked/") throw AssetLoginNeeded("not allowed: HTTP 401", "locked-login", "pickertest");
        if (uri == "pickertest://slow/") {
            for (int i = 0; i < 40 && !cancel.cancelled(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            return {{"late.usda", false, 1, 0, {}}};
        }
        throw std::runtime_error("unreachable: the test says so");
    }
    // pickertest://paged/: two pages, of two entries and one.
    AssetListPage listPage(const std::string& uri, const PXR_NS::ArResolverContext& context, usdcc::assets::Cancel& cancel,
                           const std::string& from) override {
        if (uri != "pickertest://paged/") return AssetSource::listPage(uri, context, cancel, from);
        ++lists;
        AssetListPage page;
        if (from.empty()) {
            page.entries = {{"a.usda", false, 1, 0, {}}, {"b.usda", false, 1, 0, {}}};
            page.next = "page2";
        } else if (from == "page2") {
            page.entries = {{"c.usda", false, 1, 0, {}}};
        }
        return page;
    }
};

std::shared_ptr<FakeSource> fakeSource() {
    static const std::shared_ptr<FakeSource> source = []() {
        auto made = std::make_shared<FakeSource>();
        AssetSourceRegistry::instance().add(made);
        return made;
    }();
    return source;
}

// The dialog sizes itself through UiScaleController::instance(): without a controller of
// the test's own, that makes a lasting one on the application, which later tests'
// controllers would then sit behind (scale_controller's checks fail after these).
struct ScopedScale {
    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale{*static_cast<QApplication*>(QCoreApplication::instance()),
                                       dir.filePath(QStringLiteral("ui.ini"))};
};

bool waitForListing(const AssetPickerDialog& dialog) {
    QElapsedTimer timer;
    timer.start();
    while (dialog.listing() && timer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    QCoreApplication::processEvents();
    return !dialog.listing();
}

// The entries listed, without the ".." row above them and what isn't an entry.
QStringList names(const AssetBrowserView* view) {
    QStringList out;
    for (const AssetEntry& entry : view->model()->entries()) {
        if (entry.kind == AssetEntry::Kind::Folder || entry.kind == AssetEntry::Kind::File) out << entry.name;
    }
    return out;
}

QModelIndex findEntry(const AssetBrowserView* view, const QString& name) { return view->model()->find(name); }

// What a column says of an entry.
QString textOf(const AssetBrowserView* view, const QString& name, int column) {
    return findEntry(view, name).siblingAtColumn(column).data().toString();
}

void addToSelection(const AssetBrowserView* view, const QString& name) {
    view->selectionModel()->select(findEntry(view, name), QItemSelectionModel::Select | QItemSelectionModel::Rows);
}

QTreeWidgetItem* findTop(const QTreeWidget* view, const QString& text) {
    for (int i = 0; i < view->topLevelItemCount(); ++i) {
        if (view->topLevelItem(i)->text(0) == text) return view->topLevelItem(i);
    }
    return nullptr;
}

QTreeWidgetItem* findPlace(const QTreeWidget* places, const QString& group, const QString& label) {
    QTreeWidgetItem* heading = findTop(places, group);
    if (!heading) return nullptr;
    for (int i = 0; i < heading->childCount(); ++i) {
        if (heading->child(i)->text(0) == label) return heading->child(i);
    }
    return nullptr;
}

// A panel for the picker's Options section (§3.3) that says what it was told.
class FakePanel final : public AssetPickerOptionsPanel {
public:
    QStringList files;
    QString summaryText;
    QString problemText;
    QString blockerText;
    bool open = false;

    QString key() const override { return QStringLiteral("pickerTest"); }
    bool openAtFirst() const override { return open; }
    void setFiles(const QStringList& chosen) override { files = chosen; }
    QString summary() const override { return summaryText; }
    QString problem() const override { return problemText; }
    QString blocker() const override { return blockerText; }
    void say(const QString& text) {
        summaryText = text;
        Q_EMIT changed();
    }
};

void touch(const QString& file) {
    QDir().mkpath(QFileInfo(file).absolutePath());
    QFile out(file);
    if (!out.open(QIODevice::WriteOnly)) return;
    out.write("#usda 1.0\n");
}

}  // namespace

USDCC_TEST(asset_picker_relative_paths_on_a_server) {
    CHECK(relativeAssetPath("webdav://studio/chars/hero.usd", "webdav://studio/shots/s010.usd") == "../chars/hero.usd",
          "up and over on one server: %s", relativeAssetPath("webdav://studio/chars/hero.usd", "webdav://studio/shots/s010.usd").c_str());
    CHECK(relativeAssetPath("webdav://studio/shots/tex/a.png", "webdav://studio/shots/s010.usd") == "./tex/a.png",
          "down from the layer's folder");
    CHECK(relativeAssetPath("webdav://studio/chars/hero.usd", "webdav://studio~7c21/shots/s010.usd") == "../chars/hero.usd",
          "a resolved anchor's stack id is no matter");
    CHECK(relativeAssetPath("webdav://lib/chars/hero.usd", "webdav://studio/shots/s010.usd").empty(), "not across two names");
    CHECK(relativeAssetPath("webdavs://studio/a.usd", "webdav://studio/b.usd").empty(), "nor across schemes");
    CHECK(relativeAssetPath("C:/a.usd", "webdav://studio/b.usd").empty() && relativeAssetPath("webdav://studio/a.usd", "C:/b.usd").empty(),
          "nor between a server and the disk");
    // Either would be looked for inside the package.
    CHECK(relativeAssetPath("webdav://studio/env/sky.exr", "webdav://studio/single/phone.usdz").empty(), "nor from a .usdz");
    CHECK(relativeAssetPath("webdav://studio/env/sky.exr", "webdav://studio~7c21/single/phone.usdz[phone.usdc]").empty(),
          "nor from a layer in one");
    CHECK(relativeAssetPath("webdav://studio/single/phone.usdz", "webdav://studio/shots/s010.usd") == "../single/phone.usdz",
          "but a .usdz can be the target");
}

USDCC_TEST(asset_picker_favourites) {
    TestSettings settings;
    CHECK(assetFavorites().empty(), "none at first");
    QTemporaryDir dir;
    QDir().mkpath(dir.filePath("a/hero"));
    QDir().mkpath(dir.filePath("b/hero"));
    CHECK(addAssetFavorite(dir.filePath("a/hero")), "a folder on disk is added");
    CHECK(!addAssetFavorite(QDir::toNativeSeparators(dir.filePath("a/hero"))), "once, however it's spelled");
    CHECK(addAssetFavorite(dir.filePath("b/hero")), "another of the same name");
    CHECK(addAssetFavorite("webdav://studio~7c21/chars"), "a server's folder");
    std::vector<AssetFavorite> favorites = assetFavorites();
    CHECK(favorites.size() == 3 && favorites[0].label == "hero" && favorites[1].label == "hero (b)",
          "named after the folder, and its parent when the name is taken: %s",
          favorites.size() > 1 ? favorites[1].label.toStdString().c_str() : "");
    CHECK(favorites[2].path == "webdav://studio/chars/" && favorites[2].label == "chars",
          "a server's kept as its logical path, without the stack id: %s", favorites[2].path.toStdString().c_str());

    CHECK(renameAssetFavorite(dir.filePath("b/hero"), "Other hero") && moveAssetFavorite("webdav://studio/chars/", -1),
          "renamed and moved");
    favorites = assetFavorites();
    CHECK(favorites[1].label == "chars" && favorites[2].label == "Other hero", "in the new order");
    CHECK(!moveAssetFavorite(dir.filePath("a/hero"), -1), "not above the first");
    CHECK(removeAssetFavorite(dir.filePath("a/hero")) && assetFavorites().size() == 2, "removed");
    CHECK(isAssetFavorite("webdav://studio/chars") && !isAssetFavorite(dir.filePath("a/hero")), "and asked about");
}

USDCC_TEST(asset_picker_schemes) {
    fakeSource();
    const QStringList schemes = assetPickerSchemes();
    CHECK(!schemes.isEmpty() && schemes.front() == "file", "file:// first: %s", schemes.join(", ").toStdString().c_str());
    CHECK(schemes.contains("pickertest"), "a source's scheme");
    CHECK(assetPickerAvailable(), "with a source, the picker is used");
}

USDCC_TEST(asset_picker_browses_a_source) {
    TestSettings settings;
    ScopedScale scale;
    fakeSource();
    AssetPickerOptions options;
    options.filters = {"USD Files (*.usd *.usda *.usdc *.usdz)"};
    options.start = "pickertest://";
    AssetPickerDialog dialog(options);
    CHECK(dialog.location() == "pickertest://", "it starts where it's told: %s", dialog.location().toStdString().c_str());
    CHECK(names(dialog.entriesView()) == QStringList({"alpha", "slow"}), "a scheme's roots, without asking the source");
    CHECK(dialog.schemeBox()->currentData().toString() == "pickertest", "the dropdown follows");
    CHECK(findPlace(dialog.placesView(), "pickertest://", "alpha"), "and Places lists them");

    dialog.navigate("pickertest://alpha");
    CHECK(dialog.listing() && waitForListing(dialog), "a folder is listed on a worker");
    CHECK(dialog.location() == "pickertest://alpha/", "as a folder: %s", dialog.location().toStdString().c_str());
    CHECK(names(dialog.entriesView()) == QStringList({"chars", "shot.usda"}), "folders first, files filtered: %s",
          names(dialog.entriesView()).join(", ").toStdString().c_str());
    CHECK(!dialog.entriesView()->details()->isColumnHidden(3) && textOf(dialog.entriesView(), "shot.usda", 3) == "test",
          "where each came from, when there's more than one server");
    dialog.filterBox()->setCurrentIndex(dialog.filterBox()->count() - 1);
    waitForListing(dialog);
    CHECK(names(dialog.entriesView()).contains("wood.png"), "All Files shows the rest");

    dialog.navigate("pickertest://alpha/chars/");
    waitForListing(dialog);
    QString offered;
    dialog.setFavoriteNameQuestion([&offered](const QString& suggested) {
        offered = suggested;
        return QStringLiteral("Characters");
    });
    dialog.favoriteButton()->click();
    CHECK(offered == "chars", "the star asks for a name, offering the folder's: %s", offered.toStdString().c_str());
    CHECK(isAssetFavorite("pickertest://alpha/chars/"), "the star makes the folder shown a favourite");
    CHECK(findPlace(dialog.placesView(), "Favourites", "Characters"), "listed in Places by the name given");
    dialog.favoriteButton()->click();
    CHECK(!isAssetFavorite("pickertest://alpha/chars/"), "a second click removes it, without asking");
    dialog.setFavoriteNameQuestion([](const QString&) { return QString(); });
    dialog.favoriteButton()->click();
    CHECK(!isAssetFavorite("pickertest://alpha/chars/"), "cancelling the name adds none");
    dialog.setFavoriteNameQuestion([](const QString& suggested) { return suggested; });
    dialog.favoriteButton()->click();
    CHECK(findPlace(dialog.placesView(), "Favourites", "chars"), "the name offered, kept");
    CHECK(dialog.favoriteButton()->width() == dialog.favoriteButton()->height() ||
              dialog.favoriteButton()->sizeHint().width() == dialog.favoriteButton()->sizeHint().height(),
          "the star is square");

    dialog.entriesView()->setCurrentIndex(findEntry(dialog.entriesView(), "hero.usd"));
    dialog.accept();
    CHECK(dialog.result() == dialog.chosenFile() && dialog.chosenFile() == "pickertest://alpha/chars/hero.usd",
          "a listed file is chosen by its path: %s", dialog.chosenFile().toStdString().c_str());
    CHECK(recentAssetFolders().value(0) == "pickertest://alpha/chars/", "and its folder is recent");
}

// A folder too big for one page shows its first and offers the next (docs/done/S3_RESOLVER.md §5).
USDCC_TEST(asset_picker_shows_more) {
    TestSettings settings;
    ScopedScale scale;
    fakeSource();
    AssetPickerDialog dialog(AssetPickerOptions{});
    dialog.navigate("pickertest://slow/");
    CHECK(dialog.findChild<QWidget*>(QStringLiteral("assetPickerBusy")), "while a page is coming, the list says so");
    waitForListing(dialog);
    // The tree deletes a row's widget later, as Qt does.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(!dialog.findChild<QWidget*>(QStringLiteral("assetPickerBusy")), "and not once it's there");
    dialog.navigate("pickertest://paged/");
    waitForListing(dialog);
    auto* more = dialog.findChild<QPushButton*>(QStringLiteral("assetPickerShowMore"));
    CHECK(names(dialog.entriesView()).contains("a.usda") && !names(dialog.entriesView()).contains("c.usda") && more,
          "the first page is shown, with Show More: %s", names(dialog.entriesView()).join(", ").toStdString().c_str());
    CHECK(dialog.statusLabel()->text().contains("there are more"), "and the status says there's more: %s",
          dialog.statusLabel()->text().toStdString().c_str());
    if (!more) return;
    more->click();
    waitForListing(dialog);
    const QStringList all = names(dialog.entriesView());
    CHECK(all.contains("a.usda") && all.contains("c.usda") && !dialog.findChild<QPushButton*>(QStringLiteral("assetPickerShowMore")),
          "Show More adds the next page, and with none after it, goes: %s", all.join(", ").toStdString().c_str());
}

USDCC_TEST(asset_picker_errors_and_refusals) {
    TestSettings settings;
    ScopedScale scale;
    fakeSource();
    AssetPickerDialog dialog(AssetPickerOptions{});
    dialog.navigate("pickertest://broken/");
    waitForListing(dialog);
    CHECK(dialog.statusLabel()->text().contains("unreachable: the test says so"), "a failing listing says why: %s",
          dialog.statusLabel()->text().toStdString().c_str());

    CHECK(!dialog.findChild<QPushButton*>(QStringLiteral("assetPickerLogIn")), "no Log In for a server that's down");
    dialog.navigate("pickertest://locked/");
    waitForListing(dialog);
    auto* login = dialog.findChild<QPushButton*>(QStringLiteral("assetPickerLogIn"));
    CHECK(login && login->text().contains("locked-login"), "a refusal a login may cure offers Log In, for its credential: %s",
          login ? login->text().toStdString().c_str() : "none");

    const QString before = dialog.location();
    dialog.navigate("nope://somewhere/");
    CHECK(dialog.location() == before && dialog.statusLabel()->text().contains("nope://"),
          "a scheme no resolver handles is refused, by name");

    addAssetFavorite("pickertest://ghost/x/");
    AssetPickerDialog again(AssetPickerOptions{});
    QTreeWidgetItem* ghost = findPlace(again.placesView(), "Favourites", "x");
    CHECK(ghost && ghost->toolTip(0).contains("no server named 'ghost'"),
          "a favourite on a name the environment lacks says so, unasked: %s", ghost ? ghost->toolTip(0).toStdString().c_str() : "");

    // A slow listing left behind doesn't land in the folder shown since.
    const int listsBefore = fakeSource()->lists;
    again.navigate("pickertest://slow/");
    again.navigate("pickertest://alpha/");
    waitForListing(again);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    QCoreApplication::processEvents();
    CHECK(fakeSource()->lists - listsBefore == 2 && !names(again.entriesView()).contains("late.usda"),
          "the slow one is dropped: %s", names(again.entriesView()).join(", ").toStdString().c_str());
}

USDCC_TEST(asset_picker_disk_and_relative_paths) {
    TestSettings settings;
    ScopedScale scale;
    QTemporaryDir dir;
    touch(dir.filePath("assets/chair.usda"));
    touch(dir.filePath("assets/notes.txt"));
    touch(dir.filePath("shots/s010.usda"));
    const PXR_NS::SdfLayerRefPtr layer = PXR_NS::SdfLayer::FindOrOpen(dir.filePath("shots/s010.usda").toStdString());
    CHECK(layer, "a layer to write into");

    AssetPickerOptions options;
    options.filters = {"USD Files (*.usd *.usda *.usdc *.usdz)"};
    options.start = "file:///" + dir.filePath("assets/chair.usda");
    options.anchorLayer = layer;
    AssetPickerDialog dialog(options);
    waitForListing(dialog);
    CHECK(dialog.location() == QDir::cleanPath(dir.filePath("assets")), "a file:/// start is a path, its folder shown: %s",
          dialog.location().toStdString().c_str());
    CHECK(dialog.fileNameEdit()->text() == "chair.usda", "with the file's name ready");
    CHECK(names(dialog.entriesView()) == QStringList({"chair.usda"}), "filtered: %s",
          names(dialog.entriesView()).join(", ").toStdString().c_str());
    CHECK(dialog.schemeBox()->currentData().toString() == "file", "on disk, the dropdown says file://");
    CHECK(dialog.relativeButton() && dialog.relativeButton()->isChecked(), "relative, by default, when it goes into a layer");

    dialog.accept();
    CHECK(dialog.chosenFile() == QDir::cleanPath(dir.filePath("assets/chair.usda")), "chosen by its path");
    CHECK(dialog.result() == "../assets/chair.usda", "written relative to the layer: %s", dialog.result().toStdString().c_str());
    CHECK(assetPathForChoice(dialog.chosenFile(), layer, false) == dialog.chosenFile(), "or absolute when asked");

    AssetPickerDialog second(options);
    waitForListing(second);
    second.fileNameEdit()->setText("missing.usda");
    second.accept();
    CHECK(second.chosenFile().isEmpty() && second.statusLabel()->text().contains("Not found"), "a file that isn't there isn't chosen");
    second.navigate(QString());
    CHECK(second.location().isEmpty() && names(second.entriesView()).contains("Home"), "This PC: the drives and home");
}

// Settings > Assets > Allowed buckets (docs/done/S3_RESOLVER.md §3.2, §7) reaches the
// library's bucket list, and a refused bucket is told once to the window's note.
USDCC_TEST(asset_settings_allowed_buckets) {
    usdcc::core::Settings settings;
    usdcc::usd::defineAssetSettings(settings);
    CHECK(settings.definition(usdcc::usd::kAssetS3BucketsKey), "Settings > Assets has Allowed buckets");
    CHECK(!usdcc::assets::bucketAllowed("studio-assets"), "an unlisted bucket isn't allowed");
    settings.setValue(usdcc::usd::kAssetS3BucketsKey, std::string("studio-*; render-cache"));
    CHECK(usdcc::assets::bucketAllowed("studio-assets") && usdcc::assets::bucketAllowed("render-cache") &&
              !usdcc::assets::bucketAllowed("elsewhere"),
          "the setting's names and patterns are");
    std::vector<std::string> refused;
    usdcc::assets::setBucketRefusedCallback([&refused](const std::string& bucket) { refused.push_back(bucket); });
    usdcc::assets::bucketAllowed("elsewhere");
    usdcc::assets::bucketAllowed("studio-assets");
    usdcc::assets::setBucketRefusedCallback({});
    CHECK(refused == std::vector<std::string>{"elsewhere"}, "a refusal is told, an allowed bucket isn't");
    settings.setValue(usdcc::usd::kAssetS3BucketsKey, std::string());
    CHECK(!usdcc::assets::bucketAllowed("studio-assets"), "and emptied, none are");
}

// Several files at once (AssetPickerOptions::multiple), for File > Import
// (docs/done/MESH_IMPORT.md §9).
USDCC_TEST(asset_picker_several_files) {
    TestSettings settings;
    ScopedScale scale;
    QTemporaryDir dir;
    touch(dir.filePath("assets/a.usda"));
    touch(dir.filePath("assets/b.usda"));
    touch(dir.filePath("assets/c.usda"));
    AssetPickerOptions options;
    options.filters = {"USD Files (*.usd *.usda *.usdc *.usdz)"};
    options.start = dir.filePath("assets");
    options.multiple = true;
    AssetPickerDialog dialog(options);
    waitForListing(dialog);
    CHECK(dialog.entriesView()->view()->selectionMode() == QAbstractItemView::ExtendedSelection, "the list takes several");
    addToSelection(dialog.entriesView(), "c.usda");
    addToSelection(dialog.entriesView(), "a.usda");
    dialog.fileNameEdit()->clear();
    dialog.accept();
    CHECK(dialog.results() == QStringList({QDir::cleanPath(dir.filePath("assets/a.usda")),
                                           QDir::cleanPath(dir.filePath("assets/c.usda"))}),
          "both, in the list's order: %s", dialog.results().join(", ").toStdString().c_str());

    // One selected is the usual single choice.
    AssetPickerDialog one(options);
    waitForListing(one);
    one.entriesView()->setCurrentIndex(findEntry(one.entriesView(), "b.usda"));
    one.accept();
    CHECK(one.results() == QStringList({QDir::cleanPath(dir.filePath("assets/b.usda"))}), "one: %s",
          one.results().join(", ").toStdString().c_str());

    options.multiple = false;
    AssetPickerDialog single(options);
    waitForListing(single);
    CHECK(single.entriesView()->view()->selectionMode() != QAbstractItemView::ExtendedSelection, "and not without the option");
}

// The Options section (docs/in-progress/ASSET_PICKER.md §3.3): a caller's panel under the list,
// told what is chosen, asked before it's taken, and given back when the dialog closes.
USDCC_TEST(asset_picker_options_section) {
    TestSettings settings;
    ScopedScale scale;
    QTemporaryDir dir;
    touch(dir.filePath("assets/a.usda"));
    touch(dir.filePath("assets/b.usda"));
    const QString a = QDir::cleanPath(dir.filePath("assets/a.usda"));
    const QString b = QDir::cleanPath(dir.filePath("assets/b.usda"));
    AssetPickerOptions options;
    options.filters = {"USD Files (*.usd *.usda *.usdc *.usdz)"};
    options.start = dir.filePath("assets");
    {
        AssetPickerDialog plain(options);
        CHECK(!plain.optionsSection() && plain.acceptButton()->text().contains("Open"), "without a panel, no section");
    }

    FakePanel panel;
    options.optionsPanel = &panel;
    options.acceptLabel = "Import";
    options.multiple = true;
    {
        AssetPickerDialog dialog(options);
        waitForListing(dialog);
        usdcc::ui::CategorySection* section = dialog.optionsSection();
        CHECK(section && section->isCollapsed() && panel.parentWidget() != nullptr, "the panel, in a section that starts closed");
        CHECK(dialog.acceptButton()->text() == "Import", "the button says what it does");
        CHECK(panel.files.isEmpty(), "nothing chosen yet: %s", qPrintable(panel.files.join(", ")));

        dialog.entriesView()->setCurrentIndex(findEntry(dialog.entriesView(), "a.usda"));
        CHECK(panel.files == QStringList({a}), "told the file chosen: %s", qPrintable(panel.files.join(", ")));
        addToSelection(dialog.entriesView(), "b.usda");
        CHECK(panel.files == QStringList({a, b}), "and several: %s", qPrintable(panel.files.join(", ")));
        dialog.entriesView()->selectionModel()->clearSelection();
        dialog.fileNameEdit()->setText("typed.usda");
        CHECK(panel.files == QStringList({QDir::cleanPath(dir.filePath("assets/typed.usda"))}), "or the name typed: %s",
              qPrintable(panel.files.join(", ")));

        // Closed, the header says what isn't at its default; open, the options say it themselves.
        QToolButton* header = section->findChild<QToolButton*>(QStringLiteral("sectionHeader"));
        CHECK(header && header->text() == "Options", "the header: %s", header ? qPrintable(header->text()) : "none");
        panel.say("payloads off");
        CHECK(header && header->text() == "Options: payloads off", "with what's set: %s",
              header ? qPrintable(header->text()) : "none");
        const int closed = dialog.height();
        dialog.setOptionsOpen(true);
        CHECK(!section->isCollapsed() && header->text() == "Options", "opened");
        CHECK(dialog.height() > closed, "the dialog grows by it, rather than the list shrinking: %d, %d", closed, dialog.height());
        dialog.setOptionsOpen(false);
        CHECK(dialog.height() == closed, "and shrinks back: %d, %d", closed, dialog.height());
        dialog.setOptionsOpen(true);

        // The panel can refuse what's chosen: said in the warning above the buttons, and
        // nothing is taken.
        QLabel* note = dialog.optionsNoteLabel();
        CHECK(note && note->isHidden() && dialog.acceptButton()->isEnabled(), "no warning while there's nothing to say");
        dialog.setOptionsOpen(false, false);
        panel.problemText = "nowhere to save it";
        dialog.fileNameEdit()->setText("a.usda");
        dialog.accept();
        CHECK(dialog.chosenFile().isEmpty() && note->text() == "nowhere to save it" && !note->isHidden() && !section->isCollapsed(),
              "refused, with why, the options opened: %s", qPrintable(note->text()));

        // What it knows at once turns the button off, until an option puts it right.
        panel.blockerText = "nowhere to save it";
        panel.say("payloads off");
        CHECK(!dialog.acceptButton()->isEnabled() && dialog.acceptButton()->toolTip() == "nowhere to save it" && !note->isHidden(),
              "blocked: the button is off, and says why");
        panel.blockerText.clear();
        panel.problemText.clear();
        panel.say("payloads off");
        CHECK(dialog.acceptButton()->isEnabled() && note->isHidden(), "and on again, the warning gone");
        dialog.accept();
        CHECK(dialog.chosenFile() == a && panel.files == QStringList({a}), "taken once it allows it, told the file: %s",
              qPrintable(panel.files.join(", ")));
    }
    CHECK(panel.parentWidget() == nullptr && panel.isHidden(), "the panel is the caller's again when the dialog is gone");

    {
        // Left open, it's open in the next picker with a panel of this key.
        AssetPickerDialog again(options);
        waitForListing(again);
        CHECK(!again.optionsSection()->isCollapsed(), "remembered open");

        // The system's dialog: with the options open, its file comes back chosen, to be
        // opened with them; closed, it's taken at once.
        again.setSystemDialog([b]() { return b; });
        again.navigate(dir.path());
        waitForListing(again);
        again.systemDialog();
        waitForListing(again);
        CHECK(again.chosenFile().isEmpty() && again.location() == QDir::cleanPath(dir.filePath("assets")) &&
                  again.fileNameEdit()->text() == "b.usda" && panel.files == QStringList({b}),
              "open: back in the picker, chosen: %s in %s", qPrintable(again.fileNameEdit()->text()),
              qPrintable(again.location()));
        again.setOptionsOpen(false);
        again.systemDialog();
        CHECK(again.chosenFile() == b, "closed: taken: %s", qPrintable(again.chosenFile()));
    }
    {
        AssetPickerDialog closed(options);
        CHECK(closed.optionsSection()->isCollapsed(), "remembered closed");
    }
    FakePanel eager;
    eager.open = true;
    options.optionsPanel = &eager;
    TestSettings::remove();
    {
        AssetPickerDialog first(options);
        CHECK(!first.optionsSection()->isCollapsed(), "a panel can ask to start open, until the user closes it");
    }
}

// The list's ".." row goes to the folder above; the columns sort, with ".." and folders on top.
USDCC_TEST(asset_picker_parent_row_and_sorting) {
    TestSettings settings;
    ScopedScale scale;
    QTemporaryDir dir;
    touch(dir.filePath("assets/b.usda"));
    touch(dir.filePath("assets/a.usda"));
    QDir().mkpath(dir.filePath("assets/zeta"));
    {
        QFile big(dir.filePath("assets/c.usda"));
        CHECK(big.open(QIODevice::WriteOnly), "a bigger file");
        big.write(QByteArray(4096, 'x'));
    }
    AssetPickerOptions options;
    options.filters = {"USD Files (*.usd *.usda *.usdc *.usdz)"};
    options.start = dir.filePath("assets");
    AssetPickerDialog dialog(options);
    waitForListing(dialog);
    const AssetBrowserView* list = dialog.entriesView();
    const auto first = [list]() { return list->model()->entries().empty() ? QString() : list->model()->entries().front().name; };
    CHECK(first() == "..", "a folder's list starts with ..");
    const QStringList all = [list]() {
        QStringList out;
        for (const AssetEntry& entry : list->model()->entries()) out << entry.name;
        return out;
    }();
    CHECK(all == QStringList({"..", "zeta", "a.usda", "b.usda", "c.usda"}), "by name: .., folders, files: %s",
          all.join(", ").toStdString().c_str());
    CHECK(dialog.parentLocation() == QDir::cleanPath(dir.path()), "its folder above: %s",
          dialog.parentLocation().toStdString().c_str());

    list->details()->sortByColumn(0, Qt::DescendingOrder);
    CHECK(names(list) == QStringList({"zeta", "c.usda", "b.usda", "a.usda"}) && first() == "..",
          "by name, descending: .. and folders still on top: %s", names(list).join(", ").toStdString().c_str());
    list->details()->sortByColumn(1, Qt::DescendingOrder);
    CHECK(names(list).value(1) == "c.usda", "by size, biggest first: %s", names(list).join(", ").toStdString().c_str());

    Q_EMIT list->details()->doubleClicked(list->model()->index(0, 0));
    waitForListing(dialog);
    CHECK(dialog.location() == QDir::cleanPath(dir.path()), "double-clicking .. goes up: %s", dialog.location().toStdString().c_str());
    CHECK(names(list).contains("assets"), "and lists it");

    dialog.navigate(QString());
    CHECK(!first().isEmpty() && first() != "..", "This PC has no ..");
    AssetPickerDialog again(options);
    waitForListing(again);
    CHECK(again.entriesView()->model()->sortColumn() == 1 && again.entriesView()->details()->header()->sortIndicatorOrder() == Qt::DescendingOrder,
          "the next picker sorts as this one did");
}

USDCC_TEST(asset_picker_item_menu_commands) {
    TestSettings settings;
    ScopedScale scale;
    fakeSource();
    AssetPathActions& actions = AssetPathActions::instance();
    std::vector<AssetPathAction> before = actions.actions();
    actions.clear();
    AssetPathContext seen;
    AssetPathAction mine;
    mine.id = "test.show";
    mine.label = "Show Revisions";
    mine.schemes = {"pickertest"};
    mine.run = [&seen](const AssetPathContext& context) { seen = context; };
    actions.add(mine);
    AssetPathAction local = mine;
    local.id = "test.local";
    local.schemes = {""};
    actions.add(local);

    AssetPickerOptions options;
    options.filters = {"USD Files (*.usd *.usda *.usdc *.usdz)"};
    options.start = "pickertest://";
    AssetPickerDialog dialog(options);
    dialog.navigate("pickertest://alpha");
    waitForListing(dialog);
    const QModelIndex file = findEntry(dialog.entriesView(), "shot.usda");
    const QModelIndex folder = findEntry(dialog.entriesView(), "chars");
    CHECK(file.isValid() && folder.isValid(), "a file and a folder listed");
    if (file.isValid() && folder.isValid()) {
        QMenu menu;
        dialog.populateEntryMenu(&menu, file);
        QStringList texts;
        for (QAction* a : menu.actions()) texts << (a->isSeparator() ? QStringLiteral("-") : a->text());
        // The app's block (nothing opened from here, so no Open as Stage), then the server's command.
        CHECK((texts == QStringList{"Show USDA", "Show Prims", usdcc::ui::showInFileManagerText(), "Copy Path", "-",
                                    "Show Revisions"}),
              "the block, then the server's command: %s", texts.join(", ").toStdString().c_str());
        QAction* show = menu.findChild<QAction*>(QStringLiteral("usdcc.show_in_file_manager"));
        CHECK(show && !show->isEnabled(), "a server's file isn't on this computer");
        menu.actions().back()->trigger();
        CHECK(seen.place == AssetPathContext::Place::Picker && seen.assetPath == "pickertest://alpha/shot.usda" &&
                  seen.scheme == "pickertest" && seen.origin == "test",
              "the item's path and server: %s %s", seen.assetPath.c_str(), seen.origin.c_str());
        CHECK(!seen.stage && seen.sites.empty() && seen.whyNotRewritable(), "no stage, nothing to rewrite");

        QMenu folderMenu;
        dialog.populateEntryMenu(&folderMenu, folder);
        CHECK(folderMenu.actions().size() == 2 && !folderMenu.findChild<QAction*>(QStringLiteral("test.show")),
              "a folder: Add to Favourites and Copy Path, no commands");

        // As icons, their thumbnails too.
        dialog.entriesView()->setMode(AssetBrowserView::Mode::Icons);
        QMenu tileMenu;
        dialog.populateEntryMenu(&tileMenu, findEntry(dialog.entriesView(), "shot.usda"));
        CHECK(tileMenu.actions().back()->text() == "Render Thumbnail" && tileMenu.actions().back()->isEnabled(), "Render Thumbnail for a file");
        QMenu besideMenu;
        dialog.populateEntryMenu(&besideMenu, QModelIndex());
        CHECK(besideMenu.actions().size() == 1 && besideMenu.actions().front()->text() == "Render Missing Thumbnails", "for the folder, beside its files");
        dialog.entriesView()->setMode(AssetBrowserView::Mode::Details);
    }

    actions.clear();
    for (AssetPathAction& a : before) actions.add(std::move(a));
}

namespace {

// pickertest:// paths pinned on their folder, with two revisions and a label.
class PickerVersioning : public usdcc::assets::Versioning {
public:
    usdcc::assets::Pin parse(const std::string& path) const override { return usdcc::assets::parseFilePin(path); }
    std::string withPin(const std::string& path, const std::string& pin) const override {
        return usdcc::assets::withFilePin(path, pin);
    }
    usdcc::assets::Revisions revisions(const usdcc::assets::Endpoint&, const std::string&, usdcc::assets::Cancel&) override {
        return usdcc::assets::Revisions::success({{"14", {}, 0, "ana", ""}, {"12", {"approved"}, 0, "ben", ""}});
    }
};

// A server with a list of labels: `approved`, then `review`.
class LabelledVersioning final : public usdcc::assets::Versioning {
public:
    usdcc::assets::Pin parse(const std::string& path) const override { return usdcc::assets::parseFilePin(path); }
    std::string withPin(const std::string& path, const std::string& pin) const override {
        return usdcc::assets::withFilePin(path, pin);
    }
    usdcc::assets::Revisions revisions(const usdcc::assets::Endpoint&, const std::string&, usdcc::assets::Cancel&) override {
        return usdcc::assets::Revisions::success({{"9", {"review"}, 0, "ana", ""}, {"7", {"approved"}, 0, "ben", ""}});
    }
    usdcc::assets::LabelKinds labels(const usdcc::assets::Endpoint&, usdcc::assets::Cancel&) override {
        return usdcc::assets::LabelKinds::success(
            {{"approved", "Signed off", true, "labels", "green", false}, {"review", "", false, "write", "", false}});
    }
};

template <class Done>
bool waitUntil(Done done) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return done();
}

}  // namespace

// Labels in the Open dialog (docs/done/REVISION_LABELS.md §4.3): a column of each file's labels, a
// filter by one of the server's, and a file chosen from a filtered list written with that label.
USDCC_TEST(asset_picker_labels) {
    TestSettings settings;
    ScopedScale scale;
    fakeSource();
    AssetPickerOptions options;
    options.filters = {"USD Files (*.usd *.usda *.usdc *.usdz)"};
    options.start = "pickertest://alpha/chars/";
    options.multiple = true;
    {
        // A server without labels: no column, no filter.
        AssetPickerDialog plain(options);
        waitForListing(plain);
        CHECK(plain.labelBox() && !plain.labelBox()->isVisibleTo(&plain) && plain.entriesView()->details()->isColumnHidden(4),
              "no labels: no filter, and no column");
        AssetPickerOptions saving = options;
        saving.save = true;
        saving.multiple = false;
        AssetPickerDialog save(saving);
        CHECK(!save.labelBox(), "the save mode has no filter");
    }

    usdcc::assets::registerVersioning("pickertest", std::make_shared<LabelledVersioning>());
    usdcc::assets::forgetLabels();
    options.start = "pickertest://alpha/props/";
    AssetPickerDialog dialog(options);
    QComboBox* filter = dialog.labelBox();
    AssetBrowserView* view = dialog.entriesView();
    CHECK(waitUntil([&]() { return filter->count() == 3 && !dialog.listing(); }) && filter->isVisibleTo(&dialog),
          "the server's labels in the filter: %d", filter->count());
    CHECK(filter->itemText(0) == "Any Label" && filter->itemText(1) == "approved" && filter->itemText(2) == "review" &&
              filter->currentIndex() == 0 && filter->itemData(1, Qt::ToolTipRole).toString() == "Signed off",
          "Any Label first, which it opens with, then the list in its order");
    CHECK(names(view) == QStringList({"tex", "crate.usd", "lamp.usd", "plain.usd"}), "everything listed: %s",
          names(view).join(',').toStdString().c_str());
    CHECK(!view->details()->isColumnHidden(4) && view->details()->header()->visualIndex(4) == 3 &&
              textOf(view, "crate.usd", 4) == QString::fromUtf8("approved → 7, review → 9") &&
              textOf(view, "lamp.usd", 4) == QString::fromUtf8("review → 2") && textOf(view, "plain.usd", 4).isEmpty(),
          "a Labels column after Modified, in the list's order: %s", textOf(view, "crate.usd", 4).toStdString().c_str());

    // Filtered: the files with the label, and the folders to go on from.
    filter->setCurrentIndex(2);
    waitForListing(dialog);
    CHECK(names(view) == QStringList({"tex", "crate.usd", "lamp.usd"}), "the files with 'review': %s",
          names(view).join(',').toStdString().c_str());
    CHECK(dialog.statusLabel()->text() == "1 folders, 2 files with review", "the status says so: %s",
          dialog.statusLabel()->text().toStdString().c_str());
    filter->setCurrentIndex(1);
    waitForListing(dialog);
    CHECK(names(view) == QStringList({"tex", "crate.usd"}), "and with 'approved': %s", names(view).join(',').toStdString().c_str());

    // A file of the filtered list is written with the label, unless another revision is picked.
    view->setCurrentIndex(findEntry(view, "crate.usd"));
    QComboBox* revision = dialog.revisionBox();
    CHECK(revision->isVisibleTo(&dialog) && revision->currentData().toString() == "approved", "the Revision choice starts at the label: %s",
          revision->currentText().toStdString().c_str());
    CHECK(waitUntil([&]() { return revision->findData(QStringLiteral("9")) >= 0; }) && revision->currentData().toString() == "approved",
          "and stays there when the revisions come");
    dialog.fileNameEdit()->setText("typed.usd");
    CHECK(revision->currentData().toString().isEmpty(), "a name typed, which isn't of the list: Newest");
    dialog.fileNameEdit()->setText("crate.usd");
    dialog.accept();
    CHECK(dialog.results() == QStringList({"pickertest://alpha/props/crate.usd@approved"}), "written with it: %s",
          dialog.results().join(',').toStdString().c_str());

    // Several chosen at once: each with the label.
    AssetPickerDialog several(options);
    waitUntil([&]() { return several.labelBox()->count() == 3 && !several.listing(); });
    several.labelBox()->setCurrentIndex(2);
    waitForListing(several);
    addToSelection(several.entriesView(), "crate.usd");
    addToSelection(several.entriesView(), "lamp.usd");
    several.accept();
    CHECK(several.results() == QStringList({"pickertest://alpha/props/crate.usd@review", "pickertest://alpha/props/lamp.usd@review"}),
          "several, each with the label: %s", several.results().join(',').toStdString().c_str());

    // Opened with a filter, and a folder whose server hasn't that label.
    options.label = "review";
    AssetPickerDialog opened(options);
    CHECK(waitUntil([&]() { return opened.labelBox()->currentData().toString() == "review" && !opened.listing(); }) &&
              names(opened.entriesView()) == QStringList({"tex", "crate.usd", "lamp.usd"}),
          "opened with a filter: %s", names(opened.entriesView()).join(',').toStdString().c_str());
    usdcc::assets::registerVersioning("pickertest", nullptr);
    usdcc::assets::forgetLabels();
    opened.navigate("pickertest://alpha/chars/");
    waitForListing(opened);
    CHECK(waitUntil([&]() { return !opened.labelBox()->isVisibleTo(&opened); }) && opened.labelBox()->currentData().toString().isEmpty() &&
              names(opened.entriesView()) == QStringList({"hero.usd"}),
          "a server without labels: no filter, everything listed");
}

// Which revision a picked file is written with (docs/done/ASSET_PATH_ACTIONS.md §4.2): Newest
// unless another is chosen, offered only for a file whose path has revisions.
USDCC_TEST(asset_picker_revision_choice) {
    TestSettings settings;
    ScopedScale scale;
    fakeSource();
    usdcc::assets::registerVersioning("pickertest", std::make_shared<PickerVersioning>());
    AssetPickerOptions options;
    options.filters = {"USD Files (*.usd *.usda *.usdc *.usdz)"};
    options.start = "pickertest://alpha/chars/";
    AssetPickerDialog dialog(options);
    waitForListing(dialog);
    QComboBox* revision = dialog.revisionBox();
    CHECK(revision && !revision->isVisibleTo(&dialog), "nothing chosen: no revision offered");
    if (!revision) {
        usdcc::assets::registerVersioning("pickertest", nullptr);
        return;
    }
    dialog.entriesView()->setCurrentIndex(findEntry(dialog.entriesView(), "hero.usd"));
    CHECK(revision->isVisibleTo(&dialog) && revision->currentText() == "Newest", "a file with revisions: Newest at first");
    QElapsedTimer timer;
    timer.start();
    while (revision->findData(QStringLiteral("approved")) < 0 && timer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const int approved = revision->findData(QStringLiteral("approved"));
    CHECK(approved >= 0 && revision->itemText(approved) == QString::fromUtf8("approved → 12") &&
              revision->findData(QStringLiteral("14")) > approved,
          "then its labels and revisions");
    revision->setCurrentIndex(approved);
    CHECK(revision->currentData().toString() == "approved", "kept as chosen while it's that file");
    dialog.accept();
    CHECK(dialog.result() == "pickertest://alpha/chars/hero.usd@approved", "written with it: %s",
          dialog.result().toStdString().c_str());
    usdcc::assets::registerVersioning("pickertest", nullptr);
}
