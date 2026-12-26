// The Asset Servers editor (docs/in-progress/REMOTE_ASSETS.md §10.1): the dialog over a
// configuration file in a temporary folder, with a transport registered here for its Test button.
// The editing rules themselves are tested in usdcc_assets_tests (assets_test.cpp), and Test
// against a real WebDAV server in assets_net_test.cpp. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"
#include "assets_memory_store.h"
#include "assets_test_server.h"

#include "usdcc/assets/config.h"
#include "usdcc/assets/config_editor.h"
#include "usdcc/assets/context.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/transport.h"
#include "usdcc/usd/asset_servers_editor.h"
#include "usdcc/usd/asset_settings.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/asset_sources.h"
#include "usdcc/usd/open_stage_options_panel.h"
#include "usdcc/usd/server_actions.h"

#include <pxr/usd/ar/resolverContext.h>
#include <QTabWidget>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QMessageBox>
#include <QRadioButton>
#include <QTimer>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QListWidget>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace usdcc::usd;
namespace assets = usdcc::assets;

namespace {

const char* kConfig = R"({
    "environment": "prod",
    "laterVersion": { "keep": "me" },
    "endpoints": {
        "prod": { "scheme": "edittest", "url": "https://prod.example", "credential": "studio", "readOnly": true },
        "test": { "scheme": "edittest", "url": "https://test.example" },
        "bucket": { "scheme": "s3", "url": "https://minio.example/assets", "region": "eu-central-1" },
        "described": { "scheme": "edittest", "url": "https://described.example", "depth": "3", "custom": "kept" }
    },
    "environments": {
        "prod": { "edittest": { "studio": ["prod"] } },
        "test": { "edittest": { "studio": ["test", "prod"] } }
    }
})";

// Answers for a root listing: three entries from the prod URL, nothing from anywhere else.
class EditTestTransport : public assets::Transport {
public:
    assets::Result<assets::Entry> stat(const assets::Endpoint&, const std::string&, assets::Cancel&) override {
        return assets::Result<assets::Entry>::failure(assets::Status::Missing);
    }
    assets::Result<assets::EntryPage> listPage(const assets::Endpoint& endpoint, const std::string&, const std::string&,
                                               assets::Cancel&) override {
        if (endpoint.url == "https://locked.example") {
            return assets::Result<assets::EntryPage>::failure(assets::Status::NotAllowed, "401");
        }
        if (endpoint.url != "https://prod.example") {
            return assets::Result<assets::EntryPage>::failure(assets::Status::Unreachable, "no such host");
        }
        assets::EntryPage page;
        for (const char* name : {"chars", "shots", "lib"}) page.entries.push_back({name, true});
        return assets::Result<assets::EntryPage>::success(page);
    }
    bool canList() const override { return true; }
    // One field of each type (docs/done/ASSET_PATH_ACTIONS.md §8).
    std::vector<assets::OptionField> optionFields() const override {
        using Type = assets::OptionField::Type;
        return {{"site", "Site", Type::Text, "the URL's host", "Which site", {}},
                {"depth", "Depth", Type::Number, "1", "How deep", {}},
                {"mode", "Mode", Type::Choice, "fast", "How", {"fast", "careful"}},
                {"cached", "Cached", Type::Flag, "true", "Keep a copy", {}}};
    }
    std::string urlHint() const override { return "The URL is https://<host>/."; }
    // A server that holds three: one new here, one whose id is taken, one that's here under
    // another id (kConfig's "test").
    bool hasEndpoints() const override { return true; }
    std::string serverHint() const override { return "https://<host>"; }
    assets::Result<std::vector<assets::Endpoint>> endpointsOf(const assets::Endpoint& server, assets::Cancel&) override {
        using Found = assets::Result<std::vector<assets::Endpoint>>;
        if (server.url == "https://locked.example") return Found::failure(assets::Status::NotAllowed, "401: no token");
        if (server.url != "https://many.example") return Found::failure(assets::Status::Unreachable, "no such host");
        std::vector<assets::Endpoint> held;
        for (const auto& [id, url] : std::vector<std::pair<std::string, std::string>>{
                 {"show", "https://many.example/libraries/show"},
                 {"prod", "https://many.example/libraries/prod"},
                 {"lib", "https://test.example"}}) {
            assets::Endpoint endpoint;
            endpoint.id = id;
            endpoint.scheme = server.scheme;
            endpoint.url = url;
            endpoint.credential = server.credential;
            held.push_back(std::move(endpoint));
        }
        return Found::success(std::move(held));
    }
    assets::Result<assets::Entry> fetch(const assets::Endpoint&, const std::string&, const std::filesystem::path&,
                                        const std::string&, assets::Progress&, assets::Cancel&) override {
        return assets::Result<assets::Entry>::failure(assets::Status::Missing);
    }
};

std::string readFile(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    std::ostringstream text;
    text << input.rdbuf();
    return text.str();
}

void writeFile(const std::filesystem::path& file, const std::string& text) {
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}

bool waitFor(const std::function<bool()>& done) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 5000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

std::filesystem::path pathOf(const QString& file) { return std::filesystem::path(file.toStdWString()); }

}  // namespace

USDCC_TEST(asset_servers_editor_edits_and_saves) {
    ScopedMemoryStore store;
    assets::registerTransport("edittest", std::make_shared<EditTestTransport>());
    QTemporaryDir folder;
    const std::filesystem::path file = pathOf(folder.filePath(QStringLiteral("assets.json")));
    writeFile(file, kConfig);
    qputenv("USDCC_ASSETS_CONFIG", QByteArray(folder.filePath(QStringLiteral("assets.json")).toUtf8()));
    assets::useDefaultConfigFile();
    const assets::Context before(*assets::defaultConfig(), "test");

    AssetServersDialog dialog(nullptr, file);
    CHECK(!dialog.readOnly() && dialog.problems().isEmpty(), "a file it can write, with nothing wrong");
    auto* table = dialog.findChild<QTableWidget*>(QStringLiteral("assetServersTable"));
    auto* save = dialog.findChild<QPushButton*>(QStringLiteral("assetServersSave"));
    CHECK(table && table->rowCount() == 4, "a row per server");
    CHECK(save && !save->isEnabled(), "Save is off until something changes");

    // A protocol's options are fields; the keys no field names are kept in a list as they are.
    // The S3 plugin isn't loaded here: all of its server's options are in the list.
    const auto optionsOf = [&dialog](const char* server) -> const std::map<std::string, std::string>& {
        return dialog.editor().config().endpoints.at(server).options;
    };
    auto* others = dialog.findChild<QTableWidget*>(QStringLiteral("assetServersOtherOptions"));
    dialog.selectServer(QStringLiteral("bucket"));
    CHECK(others && others->rowCount() == 1 && others->item(0, 0)->text() == QStringLiteral("region") &&
              others->item(0, 1)->text() == QStringLiteral("eu-central-1"),
          "a protocol with no fields keeps its options in the list");
    CHECK(!dialog.findChild<QWidget*>(QStringLiteral("assetServersOption.region")), "and shows no field");
    others->item(0, 1)->setText(QStringLiteral("us-east-1"));
    CHECK(optionsOf("bucket").at("region") == "us-east-1", "a value edited in the list is the option");

    dialog.selectServer(QStringLiteral("described"));
    auto* site = dialog.findChild<QLineEdit*>(QStringLiteral("assetServersOption.site"));
    auto* depth = dialog.findChild<QLineEdit*>(QStringLiteral("assetServersOption.depth"));
    auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("assetServersOption.mode"));
    auto* cached = dialog.findChild<QCheckBox*>(QStringLiteral("assetServersOption.cached"));
    auto* hint = dialog.findChild<QLabel*>(QStringLiteral("assetServersUrlHint"));
    CHECK(site && depth && mode && cached, "a field for each option the protocol describes");
    CHECK(site && site->text().isEmpty() && site->placeholderText() == QStringLiteral("the URL's host") &&
              site->toolTip() == QStringLiteral("Which site"),
          "an unset text field shows its default and its tip");
    CHECK(depth && depth->text() == QStringLiteral("3") && depth->validator(), "a number field shows its value");
    CHECK(mode && mode->currentIndex() == 0 && mode->count() == 3, "a choice: the default, then each choice");
    CHECK(cached && cached->isChecked(), "an unset flag shows its default");
    CHECK(hint && hint->isVisibleTo(&dialog) && hint->text() == QStringLiteral("The URL is https://<host>/."),
          "the protocol's line on its URL");
    CHECK(others->rowCount() == 1 && others->item(0, 0)->text() == QStringLiteral("custom"),
          "a key no field names is kept in the list");
    if (site && depth && mode && cached) {
        site->setText(QStringLiteral("north"));
        Q_EMIT site->textEdited(site->text());
        mode->setCurrentIndex(2);
        cached->setChecked(false);
        CHECK(optionsOf("described").at("site") == "north" && optionsOf("described").at("mode") == "careful" &&
                  optionsOf("described").at("cached") == "false",
              "the fields edit the options");
        cached->setChecked(true);
        depth->setText(QString());
        Q_EMIT depth->textEdited(depth->text());
        CHECK(optionsOf("described").count("cached") == 0 && optionsOf("described").count("depth") == 0,
              "a flag back at its default, or an emptied field, is no option");
    }
    // A key renamed in the list onto one a field names moves to the field.
    others->item(0, 0)->setText(QStringLiteral("depth"));
    QCoreApplication::processEvents();
    depth = dialog.findChild<QLineEdit*>(QStringLiteral("assetServersOption.depth"));
    CHECK(optionsOf("described").count("custom") == 0 && optionsOf("described").at("depth") == "kept" && depth &&
              depth->text() == QStringLiteral("kept") && others->rowCount() == 0,
          "a renamed key is the field's");
    dialog.selectServer(QStringLiteral("test"));
    CHECK(others->rowCount() == 0 && cached && !cached->isVisibleTo(&dialog), "a server with no options lists none");
    dialog.selectServer(QStringLiteral("bucket"));
    CHECK(!hint->isVisibleTo(&dialog), "and a protocol with nothing to say about its URL says nothing");

    // A row's menu: Test, then its protocol's server commands
    // (docs/done/ASSET_PATH_ACTIONS.md §5.5).
    std::string ranOn;
    ServerAction webPage;
    webPage.id = "test.row";
    webPage.label = "Open the Server's Web Page";
    webPage.schemes = {"edittest"};
    webPage.run = [&ranOn](const ServerActionContext& context) { ranOn = context.endpoints[0].url; };
    ServerActions::instance().add(webPage);
    std::unique_ptr<QMenu> rowMenu(dialog.serverMenu(QStringLiteral("described")));
    CHECK(rowMenu && rowMenu->actions().size() == 3 && rowMenu->actions()[0]->text() == QStringLiteral("Test") &&
              rowMenu->actions()[2]->text() == QStringLiteral("Open the Server's Web Page"),
          "a row's menu: Test, then its protocol's commands");
    if (rowMenu) rowMenu->actions()[2]->trigger();
    CHECK(ranOn == "https://described.example", "run on the row's server, as it is here");
    rowMenu.reset(dialog.serverMenu(QStringLiteral("bucket")));
    CHECK(rowMenu && rowMenu->actions().size() == 1, "another protocol's server: Test alone");
    CHECK(!dialog.serverMenu(QStringLiteral("nowhere")), "no menu for a server there isn't");
    ServerActions::instance().remove("test.row");

    // Reordering a stack by dragging: the list's rows move, the stack follows.
    dialog.selectEnvironment(QStringLiteral("test"));
    dialog.selectName(QStringLiteral("edittest"), QStringLiteral("studio"));
    auto* stack = dialog.findChild<QListWidget*>(QStringLiteral("assetServersStack"));
    CHECK(stack && stack->count() == 2 && stack->item(0)->text() == QStringLiteral("test"), "TEST over PROD");
    stack->model()->moveRow(QModelIndex(), 1, QModelIndex(), 0);
    CHECK(dialog.editor().config().environments.at("test").at("edittest").at("studio") ==
              std::vector<std::string>({"prod", "test"}),
          "a dragged row reorders the stack");
    dialog.applyStackOrder();

    // A problem shows, and keeps Save off.
    for (int row = 0; row < table->rowCount(); ++row) {
        if (table->item(row, 0)->text() == QStringLiteral("test")) table->item(row, 2)->setText(QString());
    }
    CHECK(!dialog.problems().isEmpty() && dialog.problems().join(QString()).contains(QStringLiteral("'test'")),
          "a server without a URL is a problem, named: %s", dialog.problems().join(QStringLiteral(" / ")).toUtf8().constData());
    CHECK(!save->isEnabled(), "and Save is off while there is one");
    for (int row = 0; row < table->rowCount(); ++row) {
        if (table->item(row, 0)->text() == QStringLiteral("test")) {
            table->item(row, 2)->setText(QStringLiteral("https://test2.example"));
        }
    }
    CHECK(dialog.problems().isEmpty() && save->isEnabled(), "fixed, Save is on");

    CHECK(dialog.save(), "it saves");
    const std::string written = readFile(file);
    CHECK(written.find("https://test2.example") != std::string::npos && written.find("laterVersion") != std::string::npos,
          "the file has the change, and the key this version doesn't know");
    const assets::Result<assets::Config> reread = assets::Config::parse(written);
    CHECK(reread.ok() && reread.value.environments.at("test").at("edittest").at("studio") ==
                             std::vector<std::string>({"prod", "test"}),
          "and the stack in its new order");
    CHECK(assets::defaultConfig()->endpoints.at("test").url == "https://test2.example",
          "the library's configuration is read again at once");
    const std::shared_ptr<const assets::Stack> kept = before.stack("edittest", "studio");
    CHECK(kept && kept->endpoints.front().url == "https://test.example",
          "a context made before (an open stage's) keeps the servers it was made with");

    // Test, on a worker: the table's values, unsaved.
    dialog.testServer(QStringLiteral("prod"));
    CHECK(waitFor([&dialog]() { return dialog.testResult().contains(QStringLiteral("answered")); }),
          "Test says a server answered: %s", dialog.testResult().toUtf8().constData());
    CHECK(dialog.testResult().contains(QStringLiteral("3 entries")), "with its root's entries");
    dialog.testServer(QStringLiteral("test"));
    CHECK(waitFor([&dialog]() { return dialog.testResult().contains(QStringLiteral("unreachable")); }),
          "and that one didn't, naming its URL: %s", dialog.testResult().toUtf8().constData());
    CHECK(dialog.testResult().contains(QStringLiteral("https://test2.example")), "the URL as the table has it");

    qunsetenv("USDCC_ASSETS_CONFIG");
    assets::useDefaultConfigFile();
}

// A small setup (docs/in-progress/REMOTE_ASSETS.md §4.1): servers and no environment. The Servers
// tab says what a path names, and a saved server is at once one the picker lists.
USDCC_TEST(asset_servers_editor_servers_need_no_environment) {
    ScopedMemoryStore store;
    assets::registerTransport("edittest", std::make_shared<EditTestTransport>());
    QTemporaryDir folder;
    const std::filesystem::path file = pathOf(folder.filePath(QStringLiteral("assets.json")));
    writeFile(file, R"({
        "endpoints": {
            "nas": { "scheme": "edittest", "url": "https://prod.example" },
            "Backup": { "scheme": "edittest", "url": "https://test.example" }
        }
    })");
    qputenv("USDCC_ASSETS_CONFIG", QByteArray(folder.filePath(QStringLiteral("assets.json")).toUtf8()));
    assets::useDefaultConfigFile();
    {
        AssetServersDialog dialog(nullptr, file);
        auto* names = dialog.findChild<QLabel*>(QStringLiteral("assetServersOwnNames"));
        auto* table = dialog.findChild<QTableWidget*>(QStringLiteral("assetServersTable"));
        auto* save = dialog.findChild<QPushButton*>(QStringLiteral("assetServersSave"));
        CHECK(dialog.problems().isEmpty(), "servers without an environment are nothing wrong: %s",
              dialog.problems().join(QStringLiteral(" / ")).toUtf8().constData());
        CHECK(names && !names->isHidden() && names->text().contains(QStringLiteral("edittest://nas/")),
              "the Servers tab says a server is opened by its id: %s", names ? names->text().toUtf8().constData() : "");
        CHECK(names && names->text().contains(QStringLiteral("Not Backup")) &&
                  !names->text().contains(QStringLiteral("edittest://Backup/")),
              "and which id can't be in a path");

        // Renamed to one that can, it's a path too.
        for (int row = 0; table && row < table->rowCount(); ++row) {
            if (table->item(row, 0)->text() == QStringLiteral("Backup")) table->item(row, 0)->setText(QStringLiteral("backup"));
        }
        CHECK(waitFor([names]() { return names->text().contains(QStringLiteral("edittest://backup/")); }) &&
                  !names->text().contains(QStringLiteral("Not ")),
              "a renamed server follows: %s", names->text().toUtf8().constData());
        CHECK(save && save->isEnabled() && dialog.save(), "it saves, with no environment");
    }
    const std::shared_ptr<const assets::Context> context = assets::defaultContext();
    CHECK(context->environment().empty() && context->names("edittest") == std::vector<std::string>({"backup", "nas"}),
          "stages then open with each server as a name: what the picker's Places show");
    const assets::Result<std::vector<assets::ListedEntry>> listed = assets::listUri("edittest://nas/", *context);
    CHECK(listed.ok() && listed.value.size() == 3, "and its root is listed: %s", listed.message.c_str());
    // The picker's own source for the protocol: its roots are what Places and the Open dialog show.
    const std::shared_ptr<AssetSource> source = AssetSourceRegistry::instance().forScheme("edittest");
    const std::vector<AssetRoot> roots =
        source ? source->roots("edittest", PXR_NS::ArResolverContext(*context)) : std::vector<AssetRoot>();
    CHECK(roots.size() == 2 && roots[1].label == "nas" && roots[1].uri == "edittest://nas/",
          "the picker has a root per server: %zu", roots.size());

    // Settings > Assets > Environment still naming an environment that was removed: not used,
    // or every stage would open with no server at all.
    setPreferredAssetEnvironment("test");
    CHECK(defaultAssetEnvironment().empty(), "a preferred environment that's gone doesn't count: '%s'",
          defaultAssetEnvironment().c_str());
    const PXR_NS::ArResolverContext openedWith = stageResolverContext(std::string());
    const assets::Context* opened = openedWith.Get<assets::Context>();
    CHECK(opened && opened->environment().empty() && opened->stack("edittest", "nas"),
          "so a stage opens with the servers, as with none chosen");
    setPreferredAssetEnvironment(std::string());

    // With environments, as TEST over PROD under PROD's own id: the servers are still there by
    // their ids, but for the name the environment gives a stack.
    writeFile(file, R"({
        "environment": "test",
        "endpoints": {
            "nas": { "scheme": "edittest", "url": "https://prod.example" },
            "nas_test": { "scheme": "edittest", "url": "https://test.example" }
        },
        "environments": {
            "prod": { "edittest": { "nas": ["nas"] } },
            "test": { "edittest": { "nas": ["nas_test", "nas"] } }
        }
    })");
    assets::useDefaultConfigFile();
    {
        AssetServersDialog dialog(nullptr, file);
        auto* names = dialog.findChild<QLabel*>(QStringLiteral("assetServersOwnNames"));
        const QStringList lines = names ? names->text().split(QLatin1Char('\n')) : QStringList();
        CHECK(lines.size() == 2 && lines[0].contains(QStringLiteral("edittest://nas_test/")) &&
                  !lines[0].contains(QStringLiteral("edittest://nas/")),
              "a server no name hides is opened by its id: %s", names ? names->text().toUtf8().constData() : "");
        CHECK(lines.size() == 2 && lines[1].contains(QStringLiteral("environment, test")) &&
                  lines[1].contains(QStringLiteral("edittest://nas/")),
              "and the id the default environment gives a stack is said to be that");
        auto* chosen = dialog.findChild<QComboBox*>(QStringLiteral("assetServersDefaultEnvironment"));
        if (chosen) chosen->setCurrentIndex(0);
        CHECK(names && !names->text().contains(QLatin1Char('\n')) && names->text().contains(QStringLiteral("edittest://nas/")),
              "with (none) chosen, every id is its server: %s", names ? names->text().toUtf8().constData() : "");
    }
    const std::shared_ptr<const assets::Context> stacked = assets::defaultContext();
    const std::shared_ptr<const assets::Stack> over = stacked->stack("edittest", "nas");
    const std::shared_ptr<const assets::Stack> alone = stacked->stack("edittest", "nas_test");
    CHECK(stacked->names("edittest") == std::vector<std::string>({"nas", "nas_test"}),
          "in an environment, the picker has both servers");
    CHECK(over && over->endpoints.size() == 2 && alone && alone->endpoints.size() == 1,
          "the name the environment gives is its stack, the other id the server alone");

    qunsetenv("USDCC_ASSETS_CONFIG");
    assets::useDefaultConfigFile();
}

USDCC_TEST(asset_servers_editor_shows_a_file_it_cant_write) {
    ScopedMemoryStore store;
    QTemporaryDir folder;
    const QString path = folder.filePath(QStringLiteral("assets.json"));
    writeFile(pathOf(path), kConfig);
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::ReadUser);
    {
        AssetServersDialog dialog(nullptr, pathOf(path));
        CHECK(dialog.readOnly(), "a file it can't write opens read-only");
        auto* save = dialog.findChild<QPushButton*>(QStringLiteral("assetServersSave"));
        auto* copy = dialog.findChild<QPushButton*>(QStringLiteral("assetServersSaveCopy"));
        auto* notice = dialog.findChild<QLabel*>(QStringLiteral("assetServersNotice"));
        CHECK(save && !save->isEnabled() && copy && !copy->isHidden(), "Save off, Save a Copy as Mine there");
        CHECK(notice && notice->text().contains(QStringLiteral("can't be written")), "and it says why");
        const std::filesystem::path mine = pathOf(folder.filePath(QStringLiteral("mine/assets.json")));
        CHECK(dialog.saveCopyAsMine(mine) && std::filesystem::exists(mine), "a copy becomes this user's own");
        CHECK(!dialog.readOnly() && dialog.editor().file() == mine, "and is what it edits from then on");
    }
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    assets::useDefaultConfigFile();
}

namespace {

QDialogButtonBox* buttonsOf(QWidget* form) { return form->findChild<QDialogButtonBox*>(); }

// Runs the login form, with `drive` in it once it's open. It's closed afterwards if still up.
bool withLoginForm(const QString& credential, const QString& scheme, const std::function<void(QWidget*)>& drive) {
    QTimer::singleShot(0, [&drive]() {
        QWidget* form = QApplication::activeModalWidget();
        if (!form) return;
        drive(form);
        if (auto* dialog = qobject_cast<QDialog*>(form); dialog && dialog->isVisible()) dialog->reject();
    });
    return showAssetLoginDialog(nullptr, credential, scheme);
}

int rowOf(QTableWidget* table, const QString& text) {
    for (int row = 0; row < table->rowCount(); ++row) {
        if (table->item(row, 0)->text() == text) return row;
    }
    return -1;
}

}  // namespace

USDCC_TEST(asset_login_form_offers_saved_logins_and_keeps_passwords) {
    ScopedMemoryStore store;
    assets::setDefaultConfig(assets::Config::parse(kConfig).value);
    store->logins["test"] = {"ada", "secret"};
    store->logins["tok"] = {"", "", "t0ken"};

    withLoginForm(QString(), QString(), [](QWidget* form) {
        auto* id = form->findChild<QComboBox*>(QStringLiteral("credentialId"));
        CHECK(id->findText(QStringLiteral("test")) >= 0, "a saved login the configuration doesn't name is offered");
        CHECK(id->findText(QStringLiteral("studio")) >= 0, "and one it names that isn't saved");
        CHECK(id->currentText().isEmpty(), "a new one is in none's place");
        buttonsOf(form)->button(QDialogButtonBox::Save)->click();
        CHECK(form->isVisible(), "no id isn't saved");
    });
    const bool saved = withLoginForm(QStringLiteral("test"), QString(), [](QWidget* form) {
        auto* secret = form->findChild<QLineEdit*>(QStringLiteral("credentialSecret"));
        CHECK(secret->text().isEmpty() && !secret->placeholderText().isEmpty(), "the password isn't shown, but there");
        form->findChild<QLineEdit*>(QStringLiteral("credentialUser"))->setText(QStringLiteral("eve"));
        buttonsOf(form)->button(QDialogButtonBox::Save)->click();
    });
    CHECK(saved && store->logins["test"].user == "eve" && store->logins["test"].password == "secret",
          "an empty password keeps the saved one");
    withLoginForm(QStringLiteral("tok"), QString(),
                  [](QWidget* form) { buttonsOf(form)->button(QDialogButtonBox::Save)->click(); });
    CHECK(store->logins["tok"].token == "t0ken", "an empty token too");
    CHECK(!withLoginForm(QStringLiteral("fresh"), QString(),
                         [](QWidget* form) {
                             form->findChild<QLineEdit*>(QStringLiteral("credentialUser"))->setText(QStringLiteral("x"));
                             buttonsOf(form)->button(QDialogButtonBox::Save)->click();
                             CHECK(!form->findChild<QLabel*>(QStringLiteral("credentialProblem"))->text().isEmpty(),
                                   "a new login without a password says so");
                         }) &&
              !store->logins.count("fresh"),
          "and isn't saved");
    assets::useDefaultConfigFile();
}

// An asset server's login is a token: what the form starts as for one not saved yet.
USDCC_TEST(asset_login_form_starts_on_a_token_for_an_asset_server) {
    ScopedMemoryStore store;
    assets::setDefaultConfig(
        assets::Config::parse(R"({"endpoints": {"show": {"scheme": "usdcc", "url": "https://a.example/api/v1/libraries/show",
                                                           "credential": "assets"}}})")
            .value);
    store->logins["old"] = {"ada", "secret"};
    const auto startsOnToken = [](const QString& credential, const QString& scheme) {
        bool token = false;
        withLoginForm(credential, scheme, [&token](QWidget* form) {
            token = form->findChild<QRadioButton*>(QStringLiteral("credentialTokenMode"))->isChecked();
        });
        return token;
    };
    CHECK(startsOnToken(QStringLiteral("assets"), QString()), "the login an asset server names");
    CHECK(startsOnToken(QStringLiteral("new"), QStringLiteral("usdcc")), "and a new one asked for such a server");
    CHECK(!startsOnToken(QStringLiteral("new"), QStringLiteral("webdav")) && !startsOnToken(QStringLiteral("new"), QString()),
          "any other starts on a user and password");
    CHECK(!startsOnToken(QStringLiteral("old"), QStringLiteral("usdcc")), "a saved one shows as what it is");
    assets::useDefaultConfigFile();
}

// Add from Server: a server's address, and what it holds becomes servers here.
USDCC_TEST(asset_servers_editor_adds_what_a_server_holds) {
    ScopedMemoryStore store;
    assets::registerTransport("edittest", std::make_shared<EditTestTransport>());
    QTemporaryDir folder;
    const std::filesystem::path file = pathOf(folder.filePath(QStringLiteral("assets.json")));
    writeFile(file, kConfig);
    AssetServersDialog dialog(nullptr, file);
    auto* button = dialog.findChild<QPushButton*>(QStringLiteral("assetServersAddFromServer"));
    CHECK(button && !button->isHidden() && button->isEnabled(), "the button is there with a protocol whose servers say what they hold");
    if (!button) return;

    // The form starts from the selected server, and is asked with what it's left with.
    QString scheme, url, credential;
    dialog.askServerAddress = [&](QString* askedScheme, QString* askedUrl, QString* askedCredential) {
        scheme = *askedScheme;
        url = *askedUrl;
        credential = *askedCredential;
        *askedUrl = QStringLiteral("https://many.example");
        return true;
    };
    dialog.selectServer(QStringLiteral("prod"));
    button->click();
    CHECK(scheme == QStringLiteral("edittest") && url == QStringLiteral("https://prod.example") && credential == QStringLiteral("studio"),
          "the form starts from the selected server: %s %s %s", scheme.toUtf8().constData(), url.toUtf8().constData(),
          credential.toUtf8().constData());
    CHECK(waitFor([&dialog]() { return dialog.testResult().contains(QStringLiteral("Added from")); }), "the server answered: %s",
          dialog.testResult().toUtf8().constData());
    const std::map<std::string, assets::Endpoint>& servers = dialog.editor().config().endpoints;
    const auto show = servers.find("show");
    CHECK(show != servers.end() && show->second.url == "https://many.example/libraries/show" && show->second.scheme == "edittest" &&
              show->second.credential == "studio",
          "what it holds is a server here, under the server's name for it, with the login it was asked with");
    CHECK(servers.at("prod").url == "https://prod.example" && !servers.count("lib") && servers.size() == 5,
          "a server here keeps its id, and one that's here under another id isn't added again");
    const QString said = dialog.testResult();
    CHECK(said.contains(QStringLiteral("Added from https://many.example: show.")) &&
              said.contains(QStringLiteral("Here already: lib (as test).")) && said.contains(QStringLiteral("another URL: prod.")),
          "and what became of each is said: %s", said.toUtf8().constData());
    CHECK(dialog.editor().modified() && dialog.problems().isEmpty() && dialog.findChild<QTableWidget*>(QStringLiteral("assetServersTable"))->rowCount() == 5,
          "it's in the table, to save");

    // Again: nothing is new. And a server that refuses, or isn't there, adds nothing.
    int added = -1;
    dialog.addFromServer(QStringLiteral("edittest"), QStringLiteral("https://many.example"), QStringLiteral("studio"),
                         [&added](int count) { added = count; });
    CHECK(waitFor([&added]() { return added >= 0; }) && added == 0 && dialog.testResult().contains(QStringLiteral("Here already: show, lib (as test).")),
          "asked again, everything is here already: %s", dialog.testResult().toUtf8().constData());
    added = -1;
    dialog.addFromServer(QStringLiteral("edittest"), QStringLiteral("https://locked.example"), QStringLiteral("studio"),
                         [&added](int count) { added = count; });
    CHECK(waitFor([&added]() { return added >= 0; }) && added == 0 && dialog.testResult() == QStringLiteral("https://locked.example: 401: no token"),
          "a refusal is said in the server's words: %s", dialog.testResult().toUtf8().constData());
    added = -1;
    dialog.addFromServer(QStringLiteral("nothing-such"), QStringLiteral("https://many.example"), QString(), [&added](int count) { added = count; });
    CHECK(waitFor([&added]() { return added >= 0; }) && added == 0 && dialog.testResult().contains(QStringLiteral("no protocol plugin")) &&
              servers.size() == 5,
          "and a protocol that isn't loaded: %s", dialog.testResult().toUtf8().constData());

    CHECK(dialog.save() && assets::Config::load(file).value.endpoints.count("show") == 1, "saved with the rest");

    // The form itself: the protocols that can, the address's hint, and Add once there's an address.
    AssetServersDialog fresh(nullptr, file);
    bool filled = false;
    QTimer::singleShot(0, [&filled]() {
        QWidget* form = QApplication::activeModalWidget();
        if (!form || form->objectName() != QStringLiteral("assetServersAddFromServerDialog")) return;
        auto* protocol = form->findChild<QComboBox*>(QStringLiteral("addFromServerProtocol"));
        auto* address = form->findChild<QLineEdit*>(QStringLiteral("addFromServerAddress"));
        auto* login = form->findChild<QComboBox*>(QStringLiteral("addFromServerCredential"));
        QPushButton* add = form->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
        CHECK(protocol->findText(QStringLiteral("edittest")) >= 0 && protocol->findText(QStringLiteral("s3")) < 0,
              "the form offers the protocols whose servers say what they hold");
        protocol->setCurrentText(QStringLiteral("edittest"));
        CHECK(address->text().isEmpty() && address->placeholderText() == QStringLiteral("https://<host>") && !add->isEnabled(),
              "with nothing selected it starts empty, the protocol's hint in the address");
        CHECK(login->findText(QStringLiteral("studio")) >= 0, "and the known logins to pick from");
        address->setText(QStringLiteral(" https://many.example "));
        login->setCurrentText(QStringLiteral("studio"));
        filled = add->isEnabled();
        add->click();
    });
    fresh.findChild<QPushButton*>(QStringLiteral("assetServersAddFromServer"))->click();
    CHECK(filled && waitFor([&fresh]() { return fresh.testResult().contains(QStringLiteral("Here already: show")); }),
          "the form's address, trimmed, is what's asked: %s", fresh.testResult().toUtf8().constData());
}

USDCC_TEST(asset_servers_editor_lists_logins) {
    ScopedMemoryStore store;
    assets::registerTransport("edittest", std::make_shared<EditTestTransport>());
    store->logins["test"] = {"ada", "secret"};
    QTemporaryDir folder;
    const std::filesystem::path file = pathOf(folder.filePath(QStringLiteral("assets.json")));
    writeFile(file, kConfig);
    AssetServersDialog dialog(nullptr, file);
    auto* logins = dialog.findChild<QTableWidget*>(QStringLiteral("assetServersLogins"));
    auto* servers = dialog.findChild<QTableWidget*>(QStringLiteral("assetServersTable"));
    auto* forget = dialog.findChild<QPushButton*>(QStringLiteral("assetServersForgetLogin"));
    CHECK(logins && logins->rowCount() == 2, "the saved login and the one a server names");
    const int test = rowOf(logins, QStringLiteral("test")), studio = rowOf(logins, QStringLiteral("studio"));
    CHECK(test >= 0 && studio >= 0, "by their ids");
    if (test < 0 || studio < 0) return;
    CHECK(logins->item(test, 3)->text() == QStringLiteral("Saved") && logins->item(test, 2)->text() == QStringLiteral("ada"),
          "saved, with its user");
    CHECK(logins->item(test, 4)->text() == QStringLiteral("Nothing configured"), "used by nothing");
    CHECK(logins->item(studio, 3)->text() == QStringLiteral("No login") &&
              logins->item(studio, 4)->text().contains(QStringLiteral("'prod'")),
          "and one without a login, with its server");
    dialog.showLogins(QStringLiteral("studio"));
    CHECK(!forget->isEnabled(), "there is nothing to forget of that one");
    dialog.showLogins(QStringLiteral("test"));
    CHECK(forget->isEnabled(), "but of the saved one");

    // Giving a server the credential: both tables follow.
    const int server = rowOf(servers, QStringLiteral("test"));
    servers->item(server, 3)->setText(QStringLiteral("test"));
    CHECK(servers->item(server, 4)->text() == QStringLiteral("Saved"), "the server's login is saved");
    CHECK(logins->item(rowOf(logins, QStringLiteral("test")), 4)->text().contains(QStringLiteral("'test'")),
          "and the login says the server uses it");
    servers->item(server, 2)->setText(QStringLiteral("https://locked.example"));
    dialog.testServer(QStringLiteral("test"));
    CHECK(waitFor([&]() { return servers->item(rowOf(servers, QStringLiteral("test")), 4)->text() == QStringLiteral("Refused"); }),
          "a Test the server refuses shows");

    QTimer::singleShot(0, []() {
        if (auto* ask = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            CHECK(ask->text().contains(QStringLiteral("'test'")), "Forget names what uses it");
            ask->button(QMessageBox::Yes)->click();
        }
    });
    dialog.showLogins(QStringLiteral("test"));
    forget->click();
    CHECK(!store->logins.count("test"), "forgotten");
    CHECK(logins->item(rowOf(logins, QStringLiteral("test")), 3)->text() == QStringLiteral("No login"),
          "and still listed, as a server names it");
}

USDCC_TEST(asset_servers_editor_shows_and_mixes_sources) {
    ScopedMemoryStore store;
    assets::registerTransport("edittest", std::make_shared<EditTestTransport>());
    QTemporaryDir folder;
    const std::filesystem::path mine = pathOf(folder.filePath(QStringLiteral("assets.json")));
    const std::filesystem::path studio = pathOf(folder.filePath(QStringLiteral("studio/Studio A.json")));
    std::filesystem::create_directories(studio.parent_path());
    writeFile(mine, R"({ "endpoints": { "home": { "scheme": "edittest", "url": "https://home.example" } },
                        "environments": { "local": { "edittest": { "studio": ["home"] } } } })");
    writeFile(studio, R"({ "name": "studio-a",
        "endpoints": { "nas": { "scheme": "edittest", "url": "https://prod.example", "credential": "dav" } },
        "environments": { "prod": { "edittest": { "server1": ["nas"] } } } })");
    store->logins["studio-a/old"] = {"x", "y"};

    AssetServersDialog dialog(nullptr, mine);
    QString asked;
    dialog.confirm = [&asked](const QString& text) {
        asked = text;
        return true;
    };
    CHECK(dialog.addSource(studio), "a source is added");
    CHECK(asked.contains(QStringLiteral("studio-a")) && asked.contains(QStringLiteral("studio-a/old")),
          "under the alias it suggests, saying a login is saved for that alias already: %s", qPrintable(asked));
    CHECK(dialog.viewedSource() == QStringLiteral("studio-a"), "and shown");
    auto* table = dialog.findChild<QTableWidget*>(QStringLiteral("assetServersTable"));
    auto* save = dialog.findChild<QPushButton*>(QStringLiteral("assetServersSave"));
    CHECK(table->rowCount() == 1 && table->item(0, 0)->text() == QStringLiteral("nas") &&
              table->editTriggers() == QAbstractItemView::NoEditTriggers,
          "its servers, read-only");
    CHECK(table->item(0, 4)->text() == QStringLiteral("No login"), "its login is its own: studio-a/dav, not saved");
    store->logins["studio-a/dav"] = {"ada", "pw"};
    dialog.viewSource(QStringLiteral("studio-a"));
    CHECK(table->item(0, 4)->text() == QStringLiteral("Saved"), "saved as studio-a/dav, it's that server's");

    // Copied to mine: an environment stays on the source's servers, as a mixed one.
    dialog.findChild<QTabWidget*>()->setCurrentIndex(1);
    dialog.selectEnvironment(QStringLiteral("prod"));
    dialog.copyToPersonal();
    CHECK(dialog.viewedSource().isEmpty() && dialog.editor().config().isMixed("prod") &&
              dialog.editor().config().environments.at("prod").at("edittest").at("server1") ==
                  std::vector<std::string>({"studio-a/nas"}),
          "Copy to Mine makes a mixed environment on studio-a/nas");
    dialog.setExtends(QStringLiteral("local"), {QStringLiteral("studio-a/prod")});
    const assets::Config merged = dialog.editor().merged();
    CHECK(merged.environments.at("local").at("edittest").count("server1") && merged.environments.at("local").at("edittest").count("studio"),
          "an environment that extends one has its names and its own");
    CHECK(dialog.problems().isEmpty() && save->isEnabled(), "nothing wrong: %s", qPrintable(dialog.problems().join(" / ")));
    dialog.setExtends(QStringLiteral("local"), {QStringLiteral("studio-b/prod")});
    CHECK(!dialog.problems().isEmpty() && !save->isEnabled(), "one that isn't there is a problem, and keeps Save off");
    dialog.setExtends(QStringLiteral("local"), {QStringLiteral("studio-a/prod")});
    CHECK(dialog.save(), "it saves");
    const std::string written = readFile(mine);
    CHECK(written.find("\"sources\"") != std::string::npos && written.find("\"mixed\"") != std::string::npos,
          "with its sources, and its mixed environments where an older usdcc doesn't look");

    CHECK(dialog.removeSource(QStringLiteral("studio-a")) && !store->logins.count("studio-a/dav") &&
              !store->logins.count("studio-a/old"),
          "removed, its logins go too when that's the answer");
    CHECK(!dialog.problems().isEmpty(), "and what used it says so");
    assets::useDefaultConfigFile();
}

USDCC_TEST(asset_folders_remember_their_environment) {
    QTemporaryDir folder;
    usdcc::usd::setAssetFolderFile(folder.filePath(QStringLiteral("profile/asset-folders.json")).toStdString());
    assets::setDefaultConfig(assets::Config::parse(R"({
        "endpoints": { "a": { "scheme": "edittest", "url": "https://a.example" } },
        "environments": { "prod": { "edittest": { "s": ["a"] } }, "test": { "edittest": { "s": ["a"] } } } })")
                                 .value);
    usdcc::usd::rememberFolderEnvironment("C:/proj/shots", "test");
    CHECK(usdcc::usd::rememberedEnvironment("C:/proj/shots/s010/s010.usda") == "test", "a folder below it");
    CHECK(usdcc::usd::rememberedEnvironment("C:/proj/assets/a.usda").empty(), "not a folder beside it");
    usdcc::usd::setAssetFolderFile(folder.filePath(QStringLiteral("profile/asset-folders.json")).toStdString());
    CHECK(usdcc::usd::rememberedEnvironment("C:/proj/shots/x.usda") == "test", "kept in its file");
#if defined(_WIN32)
    CHECK(usdcc::usd::rememberedEnvironment("c:/PROJ/shots/x.usda") == "test", "however it's spelled, as Windows' paths are");
#else
    CHECK(usdcc::usd::rememberedEnvironment("c:/PROJ/shots/x.usda").empty(), "another spelling is another folder");
#endif
    CHECK(usdcc::usd::stageAssetEnvironment(nullptr).empty() &&
              usdcc::usd::stageResolverContext("C:/proj/shots/x.usda").Get<assets::Context>()->environment() == "test",
          "and what a stage there opens in");
    usdcc::usd::rememberFolderEnvironment("C:/proj/shots", "gone");
    CHECK(usdcc::usd::rememberedEnvironment("C:/proj/shots/x.usda").empty(), "one that's gone isn't used");
    usdcc::usd::rememberFolderEnvironment("C:/proj", "prod");
    CHECK(usdcc::usd::rememberedEnvironment("C:/proj/shots/x.usda") == "prod", "its parent's is");
    usdcc::usd::rememberFolderEnvironment("C:/proj/shots", "test");
    CHECK(usdcc::usd::rememberedEnvironment("C:/proj/shots/x.usda") == "test", "a folder's own wins");
    {
        // Open Stage's options (docs/in-progress/ASSET_PICKER.md §3.3) follow the file chosen.
        OpenStageOptionsPanel options(nullptr);
        CHECK(options.assetEnvironmentBox() != nullptr, "the environments to pick from");
        if (options.assetEnvironmentBox()) {
            QComboBox* box = options.assetEnvironmentBox();
            options.setFiles({QStringLiteral("C:/proj/shots/x.usda")});
            CHECK(box->currentData().toString() == "test", "Open Stage's options show the folder's: %s",
                  qPrintable(box->currentData().toString()));
            CHECK(options.options().assetEnvironment.empty() && options.summary().isEmpty(),
                  "which the opener finds too, so it's left to it");
            const int other = box->findData(QStringLiteral("prod")) == box->currentIndex() ? 0 : box->findData(QStringLiteral("prod"));
            box->setCurrentIndex(other);
            Q_EMIT box->activated(other);
            CHECK(options.options().assetEnvironment == box->currentData().toString().toStdString() &&
                      options.summary().contains(box->currentText()),
                  "one picked is asked for, and said: %s", qPrintable(options.summary()));
            options.setFiles({QStringLiteral("C:/proj/assets/a.usda")});
            CHECK(box->currentIndex() == other, "and stays, whatever file is chosen next");
        }
    }
    CHECK(usdcc::usd::forgetFolderEnvironment("C:/proj/shots/x.usda") &&
              usdcc::usd::rememberedEnvironment("C:/proj/shots/x.usda") == "prod",
          "forgotten, the parent's is back");
    CHECK(usdcc::usd::forgetFolderEnvironment("C:/proj/shots/x.usda") &&
              !usdcc::usd::forgetFolderEnvironment("C:/proj/shots/x.usda"),
          "and that can be forgotten too");
    usdcc::usd::setAssetFolderFile(folder.filePath(QStringLiteral("profile/asset-folders.json")).toStdString());
    CHECK(usdcc::usd::rememberedEnvironment("C:/proj/shots/x.usda").empty(), "in its file as well");
    usdcc::usd::setAssetFolderFile({});
    assets::useDefaultConfigFile();
}

USDCC_TEST(asset_servers_editor_adds_a_source_from_a_url) {
    ScopedMemoryStore store;
    QTemporaryDir folder;
    qputenv("USDCC_ASSET_SOURCES", folder.filePath(QStringLiteral("copies")).toUtf8());
    assets::allowLoopbackSources(true);
    assets::setFetchSourcesAtLoad(false);
    std::atomic<bool> wantsLogin{true};
    usdcc::test::TestServer server([&wantsLogin](const usdcc::test::ServerRequest& request) {
        usdcc::test::ServerResponse response;
        if (wantsLogin && !request.headers.count("authorization")) {
            response.code = 401;
            return response;
        }
        response.body = R"({ "name": "studio-a", "endpoints": { "nas": { "scheme": "edittest", "url": "https://prod.example" } },
                             "environments": { "prod": { "edittest": { "server1": ["nas"] } } } })";
        return response;
    });
    const std::filesystem::path mine = pathOf(folder.filePath(QStringLiteral("assets.json")));
    writeFile(mine, "{}");
    // Of another server, under the alias this one gets before its file is read.
    store->logins["127-0-0-1/@source"] = {"other", "secret"};
    {
        AssetServersDialog dialog(nullptr, mine);
        dialog.confirm = [](const QString&) { return true; };
        int asked = 0;
        QString askedFor;
        dialog.askLogin = [&](const QString& credential) {
            ++asked;
            askedFor = credential;
            store->logins[credential.toStdString()] = {"ada", "pw"};
            return true;
        };
        std::optional<bool> added;
        dialog.addSourceUrl(QString::fromStdString(server.url()) + QStringLiteral("/assets.json"), [&](bool ok) { added = ok; });
        CHECK(dialog.isAsking(), "asked on a worker, the dialog usable meanwhile");
        CHECK(waitFor([&] { return added.has_value(); }) && *added && !dialog.isAsking(), "added");
        CHECK(!server.requests().front().headers.count("authorization"), "asked without a login first");
        CHECK(asked == 1 && dialog.viewedSource() == QStringLiteral("studio-a"), "then with one, under the alias its file suggests");
        CHECK(store->logins.count("studio-a/@source") && store->logins["studio-a/@source"].user == "ada",
              "which is that source's login now");
        CHECK(dialog.findChild<QPushButton*>(QStringLiteral("assetServersSourceLogin"))->isVisibleTo(&dialog) &&
                  dialog.findChild<QLabel*>(QStringLiteral("assetServersNotice"))->text().contains(QStringLiteral("just now")),
              "its state is shown, with its login's button");
        CHECK(dialog.save() && readFile(mine).find("\"url\"") != std::string::npos, "saved with its URL: %s %s",
              qPrintable(dialog.problems().join(QStringLiteral(" / "))), readFile(mine).c_str());
        wantsLogin = false;
        CHECK(dialog.removeSource(QStringLiteral("studio-a")) && dialog.save(), "removed");
    }
    {
        // A slow server: Cancel gives the dialog back at once, and nothing is added.
        usdcc::test::TestServer slow([](const usdcc::test::ServerRequest&) {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            usdcc::test::ServerResponse response;
            response.body = R"({ "name": "studio-b" })";
            return response;
        });
        AssetServersDialog dialog(nullptr, mine);
        dialog.confirm = [](const QString&) { return true; };
        std::optional<bool> added;
        dialog.addSourceUrl(QString::fromStdString(slow.url()) + QStringLiteral("/assets.json"), [&](bool ok) { added = ok; });
        auto* cancel = dialog.findChild<QPushButton*>(QStringLiteral("assetServersCancelAsking"));
        CHECK(cancel && dialog.isAsking(), "a Cancel while it asks");
        if (cancel) cancel->click();
        CHECK(!dialog.isAsking() && !added, "cancelled: the dialog back, the answer still to come");
        CHECK(waitFor([&] { return added.has_value(); }) && !*added && dialog.viewedSource().isEmpty(),
              "it came, and nothing was added");
    }
    CHECK(QDir(folder.filePath(QStringLiteral("copies"))).entryList(QDir::Files).isEmpty(), "with its copy, once that's saved");
    assets::allowLoopbackSources(false);
    assets::setFetchSourcesAtLoad(true);
    qunsetenv("USDCC_ASSET_SOURCES");
    assets::useDefaultConfigFile();
}
