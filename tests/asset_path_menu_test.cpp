// Commands on an asset path in a menu (docs/done/ASSET_PATH_ACTIONS.md §5.4): added after the
// menu's own entries, in submenus, greyed with a reason; a command that rewrites the path is one
// undo step on the layer the path is written in, a weaker sublayer here; one that fails leaves
// the menu working. And the asset field's ⋮ menu: its own entries, then the path's commands;
// and the Layer Editor's layer menu, whose commands rewrite the parent's sublayer entry.
// Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"

#include "usdcc/assets/config.h"
#include "usdcc/assets/context.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/server_calls.h"
#include "usdcc/assets/versioning.h"
#include "usdcc/ui/file_manager.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/asset_answers.h"
#include "usdcc/usd/asset_path_menu.h"
#include "usdcc/usd/layer_editor_view_panel.h"
#include "usdcc/usd/manage_labels_dialog.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/stage.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QCheckBox>
#include <QFont>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QTreeWidget>
#include <QCoreApplication>
#include <QEvent>
#include <QFile>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QStandardPaths>
#include <QToolButton>
#include <QTemporaryDir>
#include <QUndoStack>

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>

using namespace usdcc::usd;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {

QAction* named(QMenu* menu, const char* id) {
    for (QAction* action : menu->findChildren<QAction*>()) {
        if (action->objectName() == QLatin1String(id)) return action;
    }
    return nullptr;
}

struct Fixture {
    QTemporaryDir dir;
    StageManager stages;
    std::shared_ptr<UndoManager> undo = std::make_shared<UndoManager>();
    StageRefPtr stage;
    std::vector<AssetPathAction> before = AssetPathActions::instance().actions();

    Fixture() {
        QStandardPaths::setTestModeEnabled(true);
        QFile weak(dir.filePath(QStringLiteral("weak.usda"))), root(dir.filePath(QStringLiteral("root.usda")));
        if (!weak.open(QIODevice::WriteOnly) || !root.open(QIODevice::WriteOnly)) return;
        weak.write(
            "#usda 1.0\ndef Xform \"T\" {\n    asset tex = @./a.usda@\n    asset other = @./b.usda@\n"
            "    asset hero = @@@ver://lib/chars/hero.usda@approved@@@\n}\n");
        weak.close();
        root.write("#usda 1.0\n(\n    subLayers = [@./weak.usda@]\n)\n");
        root.close();
        stage = stages.openStage(root.fileName().toStdString());
    }
    ~Fixture() {
        if (stage) stages.closeStage(stage);
        AssetPathActions::instance().clear();
        for (AssetPathAction& a : before) AssetPathActions::instance().add(std::move(a));
    }
    UsdAttribute tex() const { return attribute("tex"); }
    UsdAttribute attribute(const char* name) const {
        return stage->usdStage()->GetPrimAtPath(SdfPath("/T")).GetAttribute(TfToken(name));
    }
    std::string value(const char* name = "tex") const {
        SdfAssetPath path;
        attribute(name).Get(&path);
        return path.GetAssetPath();
    }
};

AssetPathAction action(const char* id, const char* label, std::function<void(const AssetPathContext&)> run) {
    AssetPathAction made;
    made.id = id;
    made.label = label;
    made.run = std::move(run);
    return made;
}

}  // namespace

USDCC_TEST(asset_path_menu_entries_and_undo) {
    Fixture f;
    CHECK(f.stage, "the stage opened");
    if (!f.stage) return;
    AssetPathActions& actions = AssetPathActions::instance();
    actions.clear();
    actions.add(action("test.pin", "Pin to Revision 12",
                       [](const AssetPathContext& c) { c.replacePath("Pin to Revision 12", "./a@12.usda"); }));
    actions.add(action("test.request", "Review/Request...", [](const AssetPathContext&) {}));
    AssetPathAction greyed = action("test.approve", "Approve", [](const AssetPathContext&) {});
    greyed.disabled = [](const AssetPathContext&) { return std::optional<std::string>("You may not move labels."); };
    actions.add(greyed);
    actions.add(action("test.fails", "Fails", [](const AssetPathContext&) { throw std::runtime_error("no server"); }));
    actions.add(action("test.other", "Elsewhere only", [](const AssetPathContext&) {}));
    actions.add([] {
        AssetPathAction other = action("test.server", "Server only", [](const AssetPathContext&) {});
        other.schemes = {"lib"};
        return other;
    }());

    AssetPathContext context = attributePathContext(f.tex());
    bindAssetPathUndo(context, *f.undo, f.stage);

    QMenu menu;
    menu.addAction(QStringLiteral("Copy Identifier"));
    const int added = addAssetPathActions(&menu, context);
    // The app's five (no resolved path to copy), then the plugins' five for a local file.
    CHECK(added == 10, "every command for a local file, the server's left out: %d", added);
    CHECK(menu.actions().size() >= 2 && menu.actions()[1]->isSeparator(), "after a separator");
    QAction* lastBuiltIn = named(&menu, "usdcc.copy_path");
    const int at = int(menu.actions().indexOf(lastBuiltIn));
    CHECK(lastBuiltIn && at + 1 < menu.actions().size() && menu.actions()[at + 1]->isSeparator() &&
              menu.actions()[at + 2]->objectName() == QStringLiteral("test.pin"),
          "the app's block, a separator, then the plugins'");
    CHECK(!named(&menu, "test.server"), "a command for another scheme isn't there");
    QAction* request = named(&menu, "test.request");
    CHECK(request && request->text() == QStringLiteral("Request...") && request->parent() != &menu,
          "a submenu for \"Review/\"");
    QAction* approve = named(&menu, "test.approve");
    CHECK(approve && !approve->isEnabled() && approve->toolTip() == QStringLiteral("You may not move labels."),
          "greyed, its reason as its tooltip");

    QUndoStack* history = f.undo->stack(f.stage);
    const int steps = history->count();
    named(&menu, "test.pin")->trigger();
    CHECK(f.value() == "./a@12.usda", "pinned: %s", f.value().c_str());
    CHECK(history->count() == steps + 1 && history->undoText() == QStringLiteral("Pin to Revision 12"), "one undo step");
    const SdfLayerHandle root = f.stage->usdStage()->GetRootLayer();
    CHECK(!root->GetPrimAtPath(SdfPath("/T")), "nothing written in the edit target");
    history->undo();
    CHECK(f.value() == "./a.usda", "undone, in the weaker layer");
    history->redo();
    CHECK(f.value() == "./a@12.usda", "redone");

    named(&menu, "test.fails")->trigger();  // a toast, nothing else
    CHECK(history->count() == steps + 1, "a failed command adds no step");

    actions.remove("test.pin");
    history->undo();
    named(&menu, "test.pin")->trigger();
    CHECK(f.value() == "./a.usda", "a command removed since the menu was built doesn't run");
}

USDCC_TEST(asset_path_menu_built_ins_only) {
    Fixture f;
    AssetPathActions::instance().clear();
    QMenu menu;
    menu.addAction(QStringLiteral("Copy Identifier"));
    // The Open dialog's: no Open as Stage there.
    CHECK(addAssetPathActions(&menu, pickedPathContext("./a.usda")) == 4, "the app's block alone");
    int separators = 0;
    for (QAction* action : menu.actions()) separators += action->isSeparator() ? 1 : 0;
    CHECK(separators == 1 && menu.actions().back()->objectName() == QStringLiteral("usdcc.copy_path"),
          "no plugins' commands: no separator after the block");
    CHECK(!named(&menu, "usdcc.open_as_stage"), "not Open as Stage, in the Open dialog");
    QAction* show = named(&menu, "usdcc.show_usda");
    CHECK(show && !show->isEnabled() && show->toolTip() == QStringLiteral("Not found"),
          "a path nobody looked up: greyed, with why");
}

// Several paths (several Dependencies rows): the commands every one has, run once on them all,
// their rewrites one undo step.
USDCC_TEST(asset_path_menu_several) {
    Fixture f;
    CHECK(f.stage, "the stage opened");
    if (!f.stage) return;
    AssetPathActions& actions = AssetPathActions::instance();
    actions.clear();
    actions.add(action("test.pin", "Pin to Revision 12...",
                       [](const AssetPathContext& c) { c.replacePath("Pin", "./pinned.usda"); }));
    AssetPathAction onlyA = action("test.only_a", "Only a", [](const AssetPathContext&) {});
    onlyA.applies = [](const AssetPathContext& c) { return c.assetPath == "./a.usda"; };
    actions.add(onlyA);

    const std::vector<AssetPathContext> contexts{attributePathContext(f.tex()), attributePathContext(f.attribute("other"))};
    QMenu menu;
    const int added = addAssetPathActions(&menu, contexts, f.undo.get(), f.stage);
    CHECK(added == 6 && named(&menu, "usdcc.copy_path") && !named(&menu, "test.only_a"),
          "the app's five and the one command both have: %d", added);

    QUndoStack* history = f.undo->stack(f.stage);
    const int steps = history->count();
    named(&menu, "test.pin")->trigger();
    CHECK(f.value() == "./pinned.usda" && f.value("other") == "./pinned.usda", "both rewritten: %s %s",
          f.value().c_str(), f.value("other").c_str());
    CHECK(history->count() == steps + 1 && history->undoText() == QStringLiteral("Pin to Revision 12"),
          "one undo step, named after the command: %s", qPrintable(history->undoText()));
    history->undo();
    CHECK(f.value() == "./a.usda" && f.value("other") == "./b.usda", "undone together");

    QMenu one;
    CHECK(addAssetPathActions(&one, {contexts[0]}, f.undo.get(), f.stage) == 7 && named(&one, "test.only_a"),
          "one path: its own commands");
}

// A command that asks the server what the user may do (docs/done/ASSET_PATH_ACTIONS.md §6.2):
// greyed "Asking the server…" until it says, then the open menu brought up to date.
USDCC_TEST(asset_path_menu_updates_when_the_server_says) {
    Fixture f;
    AssetPathActions& actions = AssetPathActions::instance();
    actions.clear();
    auto known = std::make_shared<int>(0);  // 0 not yet, 1 allowed, 2 refused and not offered
    AssetPathAction label = action("test.label", "Move Label", [](const AssetPathContext&) {});
    label.disabled = [known](const AssetPathContext&) -> std::optional<std::string> {
        if (*known == 0) throw AskingServer();
        return std::nullopt;
    };
    actions.add(label);
    AssetPathAction offered = action("test.offered", "Only If Allowed", [](const AssetPathContext&) {});
    offered.applies = [known](const AssetPathContext&) {
        if (*known == 0) throw AskingServer();
        return *known == 1;
    };
    actions.add(offered);

    QMenu menu;
    addAssetPathActions(&menu, pickedPathContext("./a.usda"));
    QAction* entry = named(&menu, "test.label");
    CHECK(entry && !entry->isEnabled() && entry->toolTip() == QStringLiteral("Asking the server…"), "greyed, asking");
    *known = 1;
    Q_EMIT usdcc::usd::AssetAnswers::instance().changed();
    CHECK(entry && entry->isEnabled() && entry->toolTip() == entry->text(),
          "the answer came: usable, no reason (an action without a tooltip shows its text)");
    CHECK(named(&menu, "test.offered") && named(&menu, "test.offered")->isVisible() &&
              named(&menu, "test.offered")->isEnabled(),
          "and the other offered");
    *known = 2;
    Q_EMIT usdcc::usd::AssetAnswers::instance().changed();
    CHECK(!named(&menu, "test.offered")->isVisible(), "one that no longer applies is hidden");
    Q_EMIT menu.aboutToHide();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    *known = 1;
    Q_EMIT usdcc::usd::AssetAnswers::instance().changed();
    CHECK(!named(&menu, "test.offered")->isVisible(), "closed: no longer updated");
}

namespace {

// ver:// paths pinned on their folder; the server answers once `open` is set.
class GatedVersioning : public usdcc::assets::Versioning {
public:
    std::atomic<bool> open{false};
    usdcc::assets::Pin parse(const std::string& path) const override { return usdcc::assets::parseFilePin(path); }
    std::string withPin(const std::string& path, const std::string& pin) const override {
        return usdcc::assets::withFilePin(path, pin);
    }
    usdcc::assets::Revisions revisions(const usdcc::assets::Endpoint&, const std::string&, usdcc::assets::Cancel&) override {
        for (int i = 0; i < 1000 && !open; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return usdcc::assets::Revisions::success({{"14", {}, 0, "ana", "lighting"}, {"12", {"approved"}, 0, "ben", ""}});
    }
};

QStringList texts(QMenu* menu) {
    QStringList out;
    for (QAction* action : menu->actions()) out << (action->isSeparator() ? QStringLiteral("-") : action->text());
    return out;
}

// Events handled until `done`, or five seconds.
template <class Done>
bool waitFor(Done done) {
    for (int i = 0; i < 500 && !done(); ++i) {
        QCoreApplication::processEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return done();
}

}  // namespace

// Revisions (docs/done/ASSET_PATH_ACTIONS.md §4.2): the Revision submenu, Pin to This Revision and
// Use Newest; a slow server leaves the menu usable, and each rewrite is one undo step.
USDCC_TEST(asset_path_menu_revisions) {
    Fixture f;
    CHECK(f.stage, "the stage opened");
    if (!f.stage) return;
    AssetPathActions::instance().clear();
    const auto versioning = std::make_shared<GatedVersioning>();
    usdcc::assets::registerVersioning("ver", versioning);
    AssetPathContext context = attributePathContext(f.attribute("hero"));
    bindAssetPathUndo(context, *f.undo, f.stage);

    QMenu menu;
    addAssetPathActions(&menu, context);
    QAction* revision = named(&menu, "usdcc.revision");
    QMenu* revisions = revision ? revision->menu() : nullptr;
    CHECK(revisions && revisions->objectName() == QStringLiteral("usdcc.revision.menu"), "a Revision submenu");
    if (!revisions) {
        usdcc::assets::registerVersioning("ver", nullptr);
        return;
    }
    CHECK(texts(revisions) == QStringList({QStringLiteral("Newest"), QStringLiteral("Loading…")}),
          "Newest, and the rest loading: %s", qPrintable(texts(revisions).join(QLatin1Char('|'))));
    QAction* pin = named(&menu, "usdcc.pin_to_revision");
    CHECK(pin && !pin->isEnabled() && pin->toolTip() == QStringLiteral("Asking the server…"),
          "Pin to This Revision waits for the server");
    CHECK(named(&menu, "usdcc.use_newest") && named(&menu, "usdcc.use_newest")->isEnabled() &&
              named(&menu, "usdcc.copy_path")->isEnabled(),
          "the rest usable meanwhile");

    versioning->open = true;
    CHECK(waitFor([revisions]() { return revisions->actions().size() > 2; }), "the revisions came");
    const QStringList shown = texts(revisions);
    CHECK(shown.size() == 5 && shown[1] == QStringLiteral("approved → 12") && shown[2] == QStringLiteral("-") &&
              shown[3] == QStringLiteral("14  ·  ana  ·  lighting") && shown[4] == QStringLiteral("12  ·  ben"),
          "Newest, the labels, then the revisions: %s", qPrintable(shown.join(QLatin1Char('|'))));
    CHECK(!revisions->actions()[0]->isChecked() && revisions->actions()[1]->isChecked(), "the pin checked");
    CHECK(pin->isEnabled(), "Pin to This Revision usable once the server said");

    QUndoStack* history = f.undo->stack(f.stage);
    const int steps = history->count();
    pin->trigger();
    CHECK(f.value("hero") == "ver://lib/chars/hero.usda@12", "pinned to its number: %s", f.value("hero").c_str());
    CHECK(history->count() == steps + 1 && history->undoText() == QStringLiteral("Pin to Revision 12"), "one undo step");
    history->undo();
    CHECK(f.value("hero") == "ver://lib/chars/hero.usda@approved", "undone");

    revisions->actions()[3]->trigger();
    CHECK(f.value("hero") == "ver://lib/chars/hero.usda@14" && history->undoText() == QStringLiteral("Pin to Revision 14"),
          "a revision picked: %s", f.value("hero").c_str());
    history->undo();
    revisions->actions()[0]->trigger();
    CHECK(f.value("hero") == "ver://lib/chars/hero.usda" && history->undoText() == QStringLiteral("Use Newest"),
          "Newest picked: %s", f.value("hero").c_str());
    history->undo();
    named(&menu, "usdcc.use_newest")->trigger();
    CHECK(f.value("hero") == "ver://lib/chars/hero.usda" && history->count() == steps + 1, "Use Newest, one step");
    history->undo();

    QMenu relative;
    addAssetPathActions(&relative, attributePathContext(f.tex()));
    CHECK(!named(&relative, "usdcc.revision") && !named(&relative, "usdcc.use_newest"),
          "a relative path without a pin: no revisions");
    QMenu several;
    addAssetPathActions(&several, {context, context}, f.undo.get(), f.stage);
    CHECK(!named(&several, "usdcc.revision") && named(&several, "usdcc.use_newest"), "several: no Revision submenu");
    usdcc::assets::registerVersioning("ver", nullptr);
}

namespace {

// A ver:// server with the asset server's operations: it keeps what it's asked, and says the
// user may read and write, and move labels while `labels` is set.
class OperationsTransport : public usdcc::assets::Transport {
public:
    std::atomic<bool> labels{true};
    std::mutex mutex;
    std::vector<std::string> calls;  // "publish /chars/hero.usda@approved {"note":"…"}"

    usdcc::assets::Result<usdcc::assets::Entry> stat(const usdcc::assets::Endpoint&, const std::string&, usdcc::assets::Cancel&) override {
        return usdcc::assets::Result<usdcc::assets::Entry>::failure(usdcc::assets::Status::Missing);
    }
    usdcc::assets::Result<usdcc::assets::Entry> fetch(const usdcc::assets::Endpoint&, const std::string&, const std::filesystem::path&,
                                                      const std::string&, usdcc::assets::Progress&, usdcc::assets::Cancel&) override {
        return usdcc::assets::Result<usdcc::assets::Entry>::failure(usdcc::assets::Status::Missing);
    }
    usdcc::assets::Result<std::string> call(const usdcc::assets::Endpoint&, const std::string& path, const std::string& operation,
                                            const std::string& json, usdcc::assets::Cancel&) override {
        const std::lock_guard<std::mutex> lock(mutex);
        calls.push_back(operation + " " + path + " " + json);
        if (operation == "publish") return usdcc::assets::Result<std::string>::success("{\"revision\": 15}");
        return usdcc::assets::Result<std::string>::success("{}");
    }
    std::vector<std::string> operations() const override { return {"move_label", "publish"}; }
    usdcc::assets::Result<std::set<std::string>> rights(const usdcc::assets::Endpoint&, usdcc::assets::Cancel&) override {
        std::set<std::string> may{"read", "write"};
        if (labels) may.insert("labels");
        return usdcc::assets::Result<std::set<std::string>>::success(may);
    }
    std::vector<std::string> asked() {
        const std::lock_guard<std::mutex> lock(mutex);
        return calls;
    }
};

// ver://lib/… on that server, in the environment "prod", with GatedVersioning's revisions.
struct VerServer {
    std::shared_ptr<OperationsTransport> transport = std::make_shared<OperationsTransport>();
    std::shared_ptr<GatedVersioning> versioning = std::make_shared<GatedVersioning>();
    VerServer() {
        usdcc::assets::registerTransport("ver", transport);
        usdcc::assets::registerVersioning("ver", versioning);
        usdcc::assets::Config config;
        config.environment = "prod";
        usdcc::assets::Endpoint& lib = config.endpoints["lib"];
        lib.id = "lib";
        lib.scheme = "ver";
        lib.url = "ver-lib";
        config.environments["prod"]["ver"]["lib"] = {"lib"};
        usdcc::assets::setDefaultConfig(config);
        usdcc::assets::forgetLookups();
        versioning->open = true;
    }
    ~VerServer() {
        usdcc::assets::registerVersioning("ver", nullptr);
        usdcc::assets::registerTransport("ver", nullptr);
        usdcc::assets::useDefaultConfigFile();
        usdcc::assets::forgetLookups();
    }
};

// Answers the dialog the next command opens, once it's open.
void answerDialog(std::function<void(QWidget*)> answer) {
    auto tries = std::make_shared<int>(0);
    auto check = std::make_shared<std::function<void()>>();
    *check = [answer, tries, check]() {
        if (QWidget* open = QApplication::activeModalWidget()) {
            answer(open);
            return;
        }
        if (++*tries < 200) QTimer::singleShot(10, *check);
    };
    QTimer::singleShot(0, *check);
}

QWidget* topLevel(const char* name) {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (widget->objectName() == QLatin1String(name) && widget->isVisible()) return widget;
    }
    return nullptr;
}

}  // namespace

// The server's revision commands (docs/done/ASSET_PATH_ACTIONS.md §5.5), for a protocol that has
// the asset server's operations: Publish…, Approve This Revision, Move Label…, Show History… and
// Copy Link to This Revision.
USDCC_TEST(asset_path_menu_server_revisions) {
    Fixture f;
    CHECK(f.stage, "the stage opened");
    if (!f.stage) return;
    AssetPathActions::instance().clear();
    VerServer server;
    const AssetPathContext context = attributePathContext(f.attribute("hero"));
    CHECK(context.offers("publish") && context.offers("move_label") && !context.offers("delete"), "the protocol's operations");

    QMenu menu;
    addAssetPathActions(&menu, context);
    for (const char* id : {"usdcc.show_history", "usdcc.copy_revision_link", "usdcc.publish", "usdcc.approve", "usdcc.move_label"}) {
        CHECK(named(&menu, id), "%s in the menu", id);
    }
    QAction* approve = named(&menu, "usdcc.approve");
    QAction* move = named(&menu, "usdcc.move_label");
    if (!approve || !move) return;
    CHECK(waitFor([&]() {
              Q_EMIT usdcc::usd::AssetAnswers::instance().changed();
              return move->isEnabled();
          }),
          "Move Label… usable once the server said what the user may do: %s", qPrintable(move->toolTip()));
    CHECK(!approve->isEnabled() && approve->toolTip() == QStringLiteral("It's approved already"),
          "@approved is revision 12, approved already: %s", qPrintable(approve->toolTip()));

    named(&menu, "usdcc.copy_revision_link")->trigger();
    CHECK(QApplication::clipboard()->text() == QStringLiteral("ver://lib/chars/hero.usda@12"),
          "the link is to its number: %s", qPrintable(QApplication::clipboard()->text()));

    // Publish…: a note, then the call, off the UI thread.
    answerDialog([](QWidget* open) {
        auto* dialog = qobject_cast<QInputDialog*>(open);
        if (!dialog) return;
        dialog->setTextValue(QStringLiteral("a new \"lid\""));
        dialog->accept();
    });
    named(&menu, "usdcc.publish")->trigger();
    CHECK(waitFor([&]() { return server.transport->asked().size() == 1; }), "published");
    if (server.transport->asked().size() == 1) {
        CHECK(server.transport->asked()[0] == "publish /chars/hero.usda@approved {\"note\":\"a new \\\"lid\\\"\"}",
              "with its note, from the path as it is: %s", server.transport->asked()[0].c_str());
    }

    // Move Label…: a new label on the newest.
    answerDialog([](QWidget* open) {
        auto* label = open->findChild<QComboBox*>(QStringLiteral("assetLabel"));
        auto* revision = open->findChild<QComboBox*>(QStringLiteral("assetLabelRevision"));
        if (!label || !revision) return;
        label->setEditText(QStringLiteral("review"));
        revision->setCurrentIndex(0);
        qobject_cast<QDialog*>(open)->accept();
    });
    move->trigger();
    CHECK(waitFor([&]() { return server.transport->asked().size() == 2; }), "a label moved");
    if (server.transport->asked().size() == 2) {
        CHECK(server.transport->asked()[1] == "move_label /chars/hero.usda@approved {\"label\":\"review\",\"revision\":14}",
              "the label and the revision picked: %s", server.transport->asked()[1].c_str());
    }

    // Approve, on a path pinned to another revision.
    f.attribute("hero").Set(SdfAssetPath("ver://lib/chars/hero.usda@14"));
    const AssetPathContext fourteen = attributePathContext(f.attribute("hero"));
    CHECK(waitFor([&]() { return !runAssetPathAction("usdcc.show_history", fourteen); }), "its revisions known");
    CHECK(!runAssetPathAction("usdcc.approve", fourteen), "approving revision 14 runs");
    CHECK(waitFor([&]() { return server.transport->asked().size() == 3; }) &&
              server.transport->asked().back() == "move_label /chars/hero.usda@14 {\"label\":\"approved\",\"revision\":14}",
          "it puts 'approved' on 14");

    // Show History…: every revision, the one the path is in bold.
    QWidget* history = topLevel("usdcc.history.dialog");
    auto* list = history ? history->findChild<QTreeWidget*>(QStringLiteral("revisionHistory")) : nullptr;
    CHECK(list && list->topLevelItemCount() == 2 && list->topLevelItem(0)->text(0) == QStringLiteral("14") &&
              list->topLevelItem(0)->font(0).bold() && !list->topLevelItem(1)->font(0).bold() &&
              list->topLevelItem(1)->text(1) == QStringLiteral("approved") && list->topLevelItem(0)->text(4) == QStringLiteral("lighting"),
          "the history, newest first, with labels and notes");
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (widget->objectName() == QLatin1String("usdcc.history.dialog")) widget->close();
    }

    // Without the right to move labels.
    server.transport->labels = false;
    usdcc::assets::forgetRights();
    QMenu refused;
    addAssetPathActions(&refused, fourteen);
    QAction* notAllowed = named(&refused, "usdcc.approve");
    CHECK(notAllowed && waitFor([&]() {
              Q_EMIT usdcc::usd::AssetAnswers::instance().changed();
              return notAllowed->toolTip() == QStringLiteral("You may not move labels in this library");
          }) &&
              !notAllowed->isEnabled() && named(&refused, "usdcc.publish")->isEnabled(),
          "Approve greyed with why, Publish still usable: %s", notAllowed ? qPrintable(notAllowed->toolTip()) : "");

    // A local file: none of them.
    QMenu local;
    addAssetPathActions(&local, attributePathContext(f.tex()));
    CHECK(!named(&local, "usdcc.publish") && !named(&local, "usdcc.show_history"), "a local file has none of them");
}

namespace {

// A ver:// server with a list of labels (docs/done/REVISION_LABELS.md §3): what it's asked to put
// on a revision and take off is what its revisions then have.
struct LabelState {
    std::mutex mutex;
    std::map<std::string, std::vector<usdcc::assets::Revision>> files;  // by path: newest first
    std::vector<usdcc::assets::LabelKind> kinds;
    std::set<std::string> may{"read", "write", "labels"};
    std::set<std::string> refused;   // the paths it refuses a label on
    std::vector<std::string> calls;  // "put_label /chars/hero.usda@approved {…}"
    int listVersion = 1;             // the list's ETag is "v<n>"
};

class LabelTransport : public usdcc::assets::Transport {
public:
    explicit LabelTransport(std::shared_ptr<LabelState> state) : m_state(std::move(state)) {}
    usdcc::assets::Result<usdcc::assets::Entry> stat(const usdcc::assets::Endpoint&, const std::string&, usdcc::assets::Cancel&) override {
        return usdcc::assets::Result<usdcc::assets::Entry>::failure(usdcc::assets::Status::Missing);
    }
    usdcc::assets::Result<usdcc::assets::Entry> fetch(const usdcc::assets::Endpoint&, const std::string&, const std::filesystem::path&,
                                                      const std::string&, usdcc::assets::Progress&, usdcc::assets::Cancel&) override {
        return usdcc::assets::Result<usdcc::assets::Entry>::failure(usdcc::assets::Status::Missing);
    }
    usdcc::assets::Result<std::string> call(const usdcc::assets::Endpoint&, const std::string& path, const std::string& operation,
                                            const std::string& json, usdcc::assets::Cancel&) override {
        using Called = usdcc::assets::Result<std::string>;
        const std::lock_guard<std::mutex> lock(m_state->mutex);
        m_state->calls.push_back(operation + " " + path + " " + json);
        if (operation == "labels" || operation == "set_labels") return labelList(operation == "set_labels" ? json : std::string());
        const std::string file = usdcc::assets::parseFilePin(path).base;
        if (m_state->refused.count(file)) return Called::failure(usdcc::assets::Status::NotAllowed, "the server says no");
        const QJsonObject with = QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
        const std::string label = with.value(QStringLiteral("label")).toString().toStdString();
        const std::string revision = std::to_string(with.value(QStringLiteral("revision")).toInt());
        const auto kind = std::find_if(m_state->kinds.begin(), m_state->kinds.end(),
                                       [&label](const usdcc::assets::LabelKind& each) { return each.name == label; });
        for (usdcc::assets::Revision& each : m_state->files[file]) {
            const auto has = std::find(each.labels.begin(), each.labels.end(), label);
            const bool it = each.id == revision;
            if (operation == "put_label" && it && has == each.labels.end()) {
                each.labels.push_back(label);
            } else if (has != each.labels.end() && ((operation == "remove_label" && it) ||
                                                    (operation == "put_label" && !it && kind != m_state->kinds.end() && kind->unique))) {
                each.labels.erase(has);
            }
        }
        return Called::success("{}");
    }
    std::vector<std::string> operations() const override {
        return {"labels", "publish", "put_label", "remove_label", "set_labels"};
    }
    usdcc::assets::Result<std::set<std::string>> rights(const usdcc::assets::Endpoint&, usdcc::assets::Cancel&) override {
        const std::lock_guard<std::mutex> lock(m_state->mutex);
        return usdcc::assets::Result<std::set<std::string>>::success(m_state->may);
    }

private:
    // The list as the asset server answers it; with `written`, written first, as it takes one:
    // from an admin, over the list that was read, and without a label that's on a revision gone.
    usdcc::assets::Result<std::string> labelList(const std::string& written) {
        using Called = usdcc::assets::Result<std::string>;
        if (!written.empty()) {
            if (!m_state->may.count("admin")) return Called::failure(usdcc::assets::Status::NotAllowed, "only an admin changes the labels");
            const QJsonObject with = QJsonDocument::fromJson(QByteArray::fromStdString(written)).object();
            if (with.value(QStringLiteral("etag")).toString().toStdString() != "v" + std::to_string(m_state->listVersion)) {
                return Called::failure(usdcc::assets::Status::Conflict, "the labels were changed meanwhile");
            }
            std::vector<usdcc::assets::LabelKind> kinds;
            for (const QJsonValue& value : with.value(QStringLiteral("labels")).toArray()) {
                const QJsonObject one = value.toObject();
                kinds.push_back({one.value(QStringLiteral("name")).toString().toStdString(),
                                 one.value(QStringLiteral("description")).toString().toStdString(), one.value(QStringLiteral("unique")).toBool(),
                                 one.value(QStringLiteral("needs")).toString().toStdString(),
                                 one.value(QStringLiteral("color")).toString().toStdString(), one.value(QStringLiteral("retired")).toBool()});
            }
            for (const auto& [file, revisions] : m_state->files) {
                for (const usdcc::assets::Revision& revision : revisions) {
                    for (const std::string& label : revision.labels) {
                        const bool kept = std::any_of(kinds.begin(), kinds.end(), [&label](const usdcc::assets::LabelKind& kind) { return kind.name == label; });
                        if (!kept) return Called::failure(usdcc::assets::Status::Conflict, "'" + label + "' is on a revision: retire it instead");
                    }
                }
            }
            m_state->kinds = std::move(kinds);
            ++m_state->listVersion;
        }
        QJsonArray labels;
        for (const usdcc::assets::LabelKind& kind : m_state->kinds) {
            labels.append(QJsonObject{{QStringLiteral("name"), QString::fromStdString(kind.name)},
                                      {QStringLiteral("description"), QString::fromStdString(kind.description)},
                                      {QStringLiteral("unique"), kind.unique},
                                      {QStringLiteral("needs"), QString::fromStdString(kind.needs)},
                                      {QStringLiteral("color"), QString::fromStdString(kind.color)},
                                      {QStringLiteral("retired"), kind.retired}});
        }
        const QJsonObject answer{{QStringLiteral("labels"), labels},
                                 {QStringLiteral("etag"), QStringLiteral("v%1").arg(m_state->listVersion)},
                                 {QStringLiteral("listed"), true}};
        return Called::success(QJsonDocument(answer).toJson(QJsonDocument::Compact).toStdString());
    }

    std::shared_ptr<LabelState> m_state;
};

class LabelVersioning : public usdcc::assets::Versioning {
public:
    explicit LabelVersioning(std::shared_ptr<LabelState> state) : m_state(std::move(state)) {}
    usdcc::assets::Pin parse(const std::string& path) const override { return usdcc::assets::parseFilePin(path); }
    std::string withPin(const std::string& path, const std::string& pin) const override {
        return usdcc::assets::withFilePin(path, pin);
    }
    usdcc::assets::Revisions revisions(const usdcc::assets::Endpoint&, const std::string& path, usdcc::assets::Cancel&) override {
        const std::lock_guard<std::mutex> lock(m_state->mutex);
        return usdcc::assets::Revisions::success(m_state->files[usdcc::assets::parseFilePin(path).base]);
    }
    usdcc::assets::LabelKinds labels(const usdcc::assets::Endpoint&, usdcc::assets::Cancel&) override {
        const std::lock_guard<std::mutex> lock(m_state->mutex);
        return usdcc::assets::LabelKinds::success(m_state->kinds);
    }

private:
    std::shared_ptr<LabelState> m_state;
};

// ver://lib/… on that server, in the environment "prod".
struct LabelServer {
    std::shared_ptr<LabelState> state = std::make_shared<LabelState>();
    LabelServer() {
        state->kinds = {{"approved", "", true, "labels", "green", false},
                        {"review", "Ready for dailies", false, "write", "", false},
                        {"final", "", true, "admin", "", false},
                        {"old", "", false, "labels", "", true}};
        state->files["/chars/hero.usda"] = {{"14", {}, 0, "ana", "lighting"}, {"12", {"approved"}, 0, "ben", ""}};
        state->files["/chars/prop.usda"] = {{"3", {}, 0, "ana", ""}, {"2", {}, 0, "ana", ""}, {"1", {"approved"}, 0, "ben", ""}};
        usdcc::assets::registerTransport("ver", std::make_shared<LabelTransport>(state));
        usdcc::assets::registerVersioning("ver", std::make_shared<LabelVersioning>(state));
        usdcc::assets::Config config;
        config.environment = "prod";
        usdcc::assets::Endpoint& lib = config.endpoints["lib"];
        lib.id = "lib";
        lib.scheme = "ver";
        lib.url = "ver-lib";
        config.environments["prod"]["ver"]["lib"] = {"lib"};
        usdcc::assets::setDefaultConfig(config);
        usdcc::assets::forgetLookups();
    }
    ~LabelServer() {
        usdcc::assets::registerVersioning("ver", nullptr);
        usdcc::assets::registerTransport("ver", nullptr);
        usdcc::assets::useDefaultConfigFile();
        usdcc::assets::forgetLookups();
    }
    std::vector<std::string> asked() const {
        const std::lock_guard<std::mutex> lock(state->mutex);
        return state->calls;
    }
    std::vector<std::string> labelsOf(const std::string& file, const std::string& revision) const {
        const std::lock_guard<std::mutex> lock(state->mutex);
        for (const usdcc::assets::Revision& each : state->files[file]) {
            if (each.id == revision) return each.labels;
        }
        return {};
    }
};

// The Label submenu of `contexts`, once the server has said everything it's made from.
QMenu* labelMenu(QMenu* menu, const std::vector<AssetPathContext>& contexts, const std::string& revision = {}) {
    fillLabelMenu(menu, contexts, revision);
    waitFor([&]() {
        Q_EMIT usdcc::usd::AssetAnswers::instance().changed();
        const QList<QAction*> entries = menu->actions();
        return !entries.isEmpty() && std::none_of(entries.begin(), entries.end(), [](QAction* entry) {
            return entry->text() == QStringLiteral("Loading…") || entry->toolTip() == QStringLiteral("Asking the server…");
        });
    });
    return menu;
}

// Picks `entry`, and answers the question it asks with `yes`. What was asked.
QString pickLabel(QAction* entry, bool yes) {
    auto asked = std::make_shared<QString>();
    answerDialog([asked, yes](QWidget* open) {
        auto* box = qobject_cast<QMessageBox*>(open);
        if (!box) return;
        *asked = box->text();
        box->button(yes ? QMessageBox::Yes : QMessageBox::No)->click();
    });
    entry->trigger();
    return *asked;
}

}  // namespace

// Label ▸ (docs/done/REVISION_LABELS.md §4.2): the server's list, checked where the revision has
// the label, a question that says what paths pinned to it read afterwards, and the call.
USDCC_TEST(asset_path_menu_labels) {
    Fixture f;
    CHECK(f.stage, "the stage opened");
    if (!f.stage) return;
    AssetPathActions::instance().clear();
    LabelServer server;
    const AssetPathContext context = attributePathContext(f.attribute("hero"));  // @approved, which is revision 12

    QMenu menu;
    addAssetPathActions(&menu, context);
    QAction* entry = named(&menu, "usdcc.label");
    CHECK(entry && entry->menu() && entry->menu()->objectName() == QStringLiteral("usdcc.label.menu"), "a Label submenu");
    CHECK(!named(&menu, "usdcc.approve") && !named(&menu, "usdcc.move_label"), "and no Approve or Move Label… beside it");
    if (!entry || !entry->menu()) return;

    QMenu* labels = labelMenu(entry->menu(), {context});
    CHECK(texts(labels) == QStringList({QStringLiteral("approved"), QStringLiteral("review"), QStringLiteral("final")}),
          "the server's labels in its order, without a retired one no revision has: %s", qPrintable(texts(labels).join(QLatin1Char('|'))));
    QAction* approved = named(labels, "usdcc.label.approved");
    QAction* review = named(labels, "usdcc.label.review");
    QAction* final = named(labels, "usdcc.label.final");
    if (!approved || !review || !final) return;
    CHECK(approved->isChecked() && !review->isChecked() && review->isEnabled(), "the one the revision has is checked");
    CHECK(review->toolTip() == QStringLiteral("Ready for dailies"), "its description is its tooltip: %s", qPrintable(review->toolTip()));
    CHECK(!final->isEnabled() && final->toolTip() == QStringLiteral("You need the right 'admin' in this library"),
          "one the user hasn't the right for is greyed with why: %s", qPrintable(final->toolTip()));

    // A shared label on a first revision. Said no to, nothing is asked of the server.
    QString asked = pickLabel(review, false);
    CHECK(asked == QStringLiteral("review goes on revision 12 of hero.usda. Paths pinned to @review read 12 from now on."),
          "the question: %s", qPrintable(asked));
    QCoreApplication::processEvents();
    CHECK(server.asked().empty(), "no: nothing done");
    pickLabel(named(labelMenu(labels, {context}), "usdcc.label.review"), true);
    CHECK(waitFor([&]() { return server.asked().size() == 1; }) &&
              server.asked()[0] == "put_label /chars/hero.usda@approved {\"label\":\"review\",\"revision\":12}",
          "yes: the label put on the revision the path reads: %s", server.asked().empty() ? "" : server.asked()[0].c_str());
    CHECK(waitFor([&]() {
              QAction* now = named(labelMenu(labels, {context}), "usdcc.label.review");
              return now && now->isChecked();
          }),
          "and the menu has it checked once the server said");

    // On a second revision too, and a unique one that moves.
    f.attribute("hero").Set(SdfAssetPath("ver://lib/chars/hero.usda@14"));
    const AssetPathContext fourteen = attributePathContext(f.attribute("hero"));
    QMenu other;
    labelMenu(&other, {fourteen});
    CHECK(named(&other, "usdcc.label.approved") && !named(&other, "usdcc.label.approved")->isChecked(), "revision 14 hasn't 'approved'");
    asked = pickLabel(named(&other, "usdcc.label.review"), true);
    CHECK(asked == QStringLiteral("review goes on revision 14 of hero.usda too. Paths pinned to @review read 14 from now on."),
          "a shared label on another revision: %s", qPrintable(asked));
    CHECK(waitFor([&]() { return server.asked().size() == 2; }), "put on");
    asked = pickLabel(named(labelMenu(&other, {fourteen}), "usdcc.label.approved"), true);
    CHECK(asked == QStringLiteral("approved moves from revision 12 to 14 of hero.usda. Paths pinned to @approved read 14 from now on."),
          "a unique label moves: %s", qPrintable(asked));
    CHECK(waitFor([&]() { return server.asked().size() == 3; }) &&
              server.labelsOf("/chars/hero.usda", "12") == std::vector<std::string>{"review"} &&
              server.labelsOf("/chars/hero.usda", "14") == std::vector<std::string>({"review", "approved"}),
          "and it's on 14 only");

    // Taken off: a path pinned to it reads an older revision, the same one, or nothing.
    CHECK(waitFor([&]() {
              QAction* now = named(labelMenu(&other, {fourteen}), "usdcc.label.approved");
              return now && now->isChecked();
          }),
          "checked on 14 now");
    asked = pickLabel(named(&other, "usdcc.label.review"), true);
    CHECK(asked == QStringLiteral("review comes off revision 14 of hero.usda. Paths pinned to @review will read revision 12 instead."),
          "off the newest with it: %s", qPrintable(asked));
    CHECK(waitFor([&]() { return server.asked().size() == 4; }) &&
              server.asked()[3] == "remove_label /chars/hero.usda@14 {\"label\":\"review\",\"revision\":14}",
          "off that revision only: %s", server.asked().back().c_str());
    asked = pickLabel(named(labelMenu(&other, {fourteen}), "usdcc.label.approved"), false);
    CHECK(asked == QStringLiteral("approved comes off revision 14 of hero.usda. Paths pinned to @approved will stop reading."),
          "off the only one with it: %s", qPrintable(asked));

    // A row of the history: the labels of that revision, whatever the path reads.
    QMenu row;
    labelMenu(&row, {fourteen}, "12");
    CHECK(named(&row, "usdcc.label.review") && named(&row, "usdcc.label.review")->isChecked() &&
              !named(&row, "usdcc.label.approved")->isChecked(),
          "revision 12's labels for its row");
    asked = pickLabel(named(&row, "usdcc.label.approved"), false);
    CHECK(asked == QStringLiteral("approved moves from revision 14 to 12 of hero.usda. Paths pinned to @approved read 12 from now on."),
          "put on from there: %s", qPrintable(asked));
    CHECK(!runAssetPathAction("usdcc.show_history", fourteen), "Show History… opens");
    QWidget* history = topLevel("usdcc.history.dialog");
    auto* list = history ? history->findChild<QTreeWidget*>(QStringLiteral("revisionHistory")) : nullptr;
    CHECK(list && list->contextMenuPolicy() == Qt::CustomContextMenu && list->topLevelItemCount() == 2 &&
              list->topLevelItem(0)->text(1) == QStringLiteral("approved") && list->topLevelItem(1)->text(1) == QStringLiteral("review"),
          "its rows have a menu, and each revision's labels");
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (widget->objectName() == QLatin1String("usdcc.history.dialog")) widget->close();
    }

    // A retired label: there where a revision has it, to be taken off.
    {
        const std::lock_guard<std::mutex> lock(server.state->mutex);
        server.state->files["/chars/hero.usda"][0].labels.push_back("old");
        server.state->files["/chars/hero.usda"][0].labels.push_back("typed");
    }
    fourteen.forget();
    QMenu retired;
    labelMenu(&retired, {fourteen});
    CHECK(texts(&retired) == QStringList({QStringLiteral("approved"), QStringLiteral("review"), QStringLiteral("final"), QStringLiteral("old"),
                                          QStringLiteral("typed")}) &&
              named(&retired, "usdcc.label.old")->isChecked() && named(&retired, "usdcc.label.old")->isEnabled() &&
              named(&retired, "usdcc.label.typed")->isChecked(),
          "a retired label and one from before the list, where the revision has them: %s", qPrintable(texts(&retired).join(QLatin1Char('|'))));

    // Several files of one server: one question, a call each, and one refused doesn't stop the
    // rest.
    f.attribute("other").Set(SdfAssetPath("ver://lib/chars/prop.usda"));
    const AssetPathContext prop = attributePathContext(f.attribute("other"));
    QMenu several;
    addAssetPathActions(&several, {fourteen, prop}, f.undo.get(), f.stage);
    QAction* both = named(&several, "usdcc.label");
    CHECK(both && both->menu(), "Label for several files of one server");
    QMenu mixed;
    addAssetPathActions(&mixed, {fourteen, attributePathContext(f.tex())}, f.undo.get(), f.stage);
    CHECK(!named(&mixed, "usdcc.label"), "but not with a file that's on none");
    if (!both || !both->menu()) return;
    labelMenu(both->menu(), {fourteen, prop});
    CHECK(named(both->menu(), "usdcc.label.approved") && !named(both->menu(), "usdcc.label.approved")->isChecked(),
          "checked only when every file's revision has it");
    asked = pickLabel(named(both->menu(), "usdcc.label.old"), false);
    CHECK(asked == QStringLiteral("old comes off revision 14 of hero.usda. Paths pinned to @old will stop reading."),
          "a retired one only some have comes off those: %s", qPrintable(asked));
    asked = pickLabel(named(both->menu(), "usdcc.label.approved"), false);
    CHECK(asked == QStringLiteral("approved moves from revision 1 to 3 of prop.usda. Paths pinned to @approved read 3 from now on."),
          "put on the one that hasn't it: %s", qPrintable(asked));
    {
        const std::lock_guard<std::mutex> lock(server.state->mutex);
        server.state->refused.insert("/chars/hero.usda");
    }
    const size_t before = server.asked().size();
    asked = pickLabel(named(both->menu(), "usdcc.label.review"), true);
    CHECK(asked == QStringLiteral("review goes on the revisions of 2 files. Paths pinned to @review read what it's on from now on."),
          "one question for both: %s", qPrintable(asked));
    CHECK(waitFor([&]() { return server.asked().size() == before + 2; }) &&
              server.labelsOf("/chars/prop.usda", "3") == std::vector<std::string>{"review"},
          "a call each, and the one the server took is done");

    // The words for several files.
    CHECK(labelQuestion("approved", true, {{"a.usd", "3", "1", "3", "1"}, {"b.usd", "2", "", "2", ""}}) ==
              QStringLiteral("approved goes on the revisions of 2 files. On 1 of them it moves from another revision. Paths pinned to "
                             "@approved read what it's on from now on."),
          "put on several: %s", qPrintable(labelQuestion("approved", true, {{"a.usd", "3", "1", "3", "1"}, {"b.usd", "2", "", "2", ""}})));
    CHECK(labelQuestion("review", false, {{"a.usd", "3", "3", "", ""}, {"b.usd", "2", "2", "1", ""}, {"c.usd", "1", "4", "4", ""}}) ==
              QStringLiteral("review comes off the revisions of 3 files. Paths pinned to @review will stop reading on 1 of them. On 1 "
                             "they will read an older revision instead."),
          "taken off several");
}

// Manage Labels... (docs/done/REVISION_LABELS.md §4.5): a server command for a server that keeps a
// list of labels, and its dialog: the list read, changed by an admin, and written.
USDCC_TEST(manage_labels_dialog) {
    Fixture f;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()), f.dir.filePath(QStringLiteral("ui.ini")));
    LabelServer server;
    const usdcc::assets::Endpoint lib = usdcc::assets::defaultConfig()->endpoints.at("lib");
    QMenu row;
    addServerActions(&row, serverRowContext(lib));
    CHECK(named(&row, "usdcc.manage_labels"), "Manage Labels… for a server that keeps a list");
    usdcc::assets::Endpoint other = lib;
    other.scheme = "file";
    QMenu none;
    addServerActions(&none, serverRowContext(other));
    CHECK(!named(&none, "usdcc.manage_labels"), "and for no other");

    // Without the right: the list, to be read.
    {
        ManageLabelsDialog reading({lib});
        CHECK(waitFor([&]() { return !reading.busy(); }) && reading.listView()->topLevelItemCount() == 4, "the server's list: %d",
              reading.listView()->topLevelItemCount());
        CHECK(!reading.saveButton()->isEnabled() && !reading.descriptionEdit()->isEnabled() && !reading.addLabel("wip") &&
                  reading.statusLabel()->text() == QStringLiteral("You need the right 'admin' in this library to change its labels."),
              "read only, with why: %s", qPrintable(reading.statusLabel()->text()));
        CHECK(!reading.libraryBox()->isVisibleTo(&reading) && reading.windowTitle() == QStringLiteral("Labels of lib"),
              "one library: named in the title");
    }

    {
        const std::lock_guard<std::mutex> lock(server.state->mutex);
        server.state->may.insert("admin");
    }
    usdcc::assets::forgetRights();
    ManageLabelsDialog dialog({lib});
    CHECK(waitFor([&]() { return !dialog.busy(); }) && dialog.saveButton()->isEnabled(), "an admin may change it");
    QTreeWidget* list = dialog.listView();
    CHECK(list->topLevelItem(0)->text(0) == QStringLiteral("approved") && list->topLevelItem(0)->text(1) == QStringLiteral("one revision") &&
              !list->topLevelItem(0)->icon(0).isNull() && list->topLevelItem(1)->text(1) == QStringLiteral("any revisions") &&
              list->topLevelItem(1)->text(2) == QStringLiteral("write") && list->topLevelItem(1)->text(3) == QStringLiteral("Ready for dailies") &&
              list->topLevelItem(3)->text(1) == QStringLiteral("retired"),
          "each label with what it is");
    CHECK(dialog.uniqueBox()->isChecked() && dialog.colorBox()->currentData().toString() == QStringLiteral("green") &&
              dialog.needsBox()->currentData().toString() == QStringLiteral("labels") && !dialog.upButton()->isEnabled() &&
              dialog.downButton()->isEnabled(),
          "the first one's fields under the list");

    // A label added, described, and moved up.
    CHECK(!dialog.addLabel("Final!") && dialog.statusLabel()->text().contains(QStringLiteral("can't be a label")) &&
              !dialog.addLabel("newest") && !dialog.addLabel("review") &&
              dialog.statusLabel()->text() == QStringLiteral("The list has 'review' already."),
          "a name that can't be a label, and one the list has, aren't added: %s", qPrintable(dialog.statusLabel()->text()));
    CHECK(dialog.addLabel("client") && dialog.kinds().size() == 5 && list->currentItem()->text(0) == QStringLiteral("client"), "one added");
    QTreeWidgetItem* clientRow = list->currentItem();
    dialog.descriptionEdit()->setText(QStringLiteral("Shown to the client"));
    dialog.descriptionEdit()->setCursorPosition(5);
    Q_EMIT dialog.descriptionEdit()->textEdited(dialog.descriptionEdit()->text());
    CHECK(list->currentItem() == clientRow && dialog.descriptionEdit()->cursorPosition() == 5 &&
              clientRow->text(3) == QStringLiteral("Shown to the client"),
          "editing the description updates the row in place without moving the cursor");
    dialog.retiredBox()->setChecked(true);
    CHECK(clientRow->data(0, Qt::ForegroundRole).isValid(), "retiring dims the row");
    dialog.retiredBox()->setChecked(false);
    CHECK(!clientRow->data(0, Qt::ForegroundRole).isValid(), "unretiring restores its normal text color");
    dialog.uniqueBox()->setChecked(true);
    dialog.colorBox()->setCurrentIndex(dialog.colorBox()->findData(QStringLiteral("blue")));
    dialog.needsBox()->setCurrentIndex(dialog.needsBox()->findData(QStringLiteral("admin")));
    dialog.upButton()->click();
    CHECK(dialog.kinds()[3].name == "client" && dialog.kinds()[3].unique && dialog.kinds()[3].color == "blue" &&
              dialog.kinds()[3].needs == "admin" && dialog.kinds()[3].description == "Shown to the client" && dialog.kinds()[4].name == "old",
          "its fields taken, and moved above the retired one");

    // One that's on a revision can't go: the server says so, and it's retired instead.
    list->setCurrentItem(list->topLevelItem(0));
    dialog.removeButton()->click();
    CHECK(dialog.kinds().size() == 4 && dialog.kinds()[0].name == "review", "'approved' taken out here");
    dialog.accept();
    CHECK(waitFor([&]() { return !dialog.busy(); }) &&
              dialog.statusLabel()->text() == QStringLiteral("The labels weren't saved: 'approved' is on a revision: retire it instead") &&
              dialog.result() != QDialog::Accepted,
          "the server's refusal, and the dialog stays: %s", qPrintable(dialog.statusLabel()->text()));
    {
        const std::lock_guard<std::mutex> lock(server.state->mutex);
        CHECK(server.state->kinds.size() == 4 && server.state->kinds[0].name == "approved", "nothing written");
    }

    // Read again, retired, and saved.
    ManageLabelsDialog again({lib});
    waitFor([&]() { return !again.busy(); });
    CHECK(again.addLabel("client"), "added again");
    again.listView()->setCurrentItem(again.listView()->topLevelItem(1));
    again.retiredBox()->setChecked(true);
    usdcc::assets::Cancel cancel;
    CHECK(usdcc::assets::askLabels("ver://lib/chars/hero.usda", usdcc::assets::Context(*usdcc::assets::defaultConfig(), "prod"), {}, cancel).value.size() == 4,
          "the menus know four");
    again.accept();
    CHECK(waitFor([&]() { return again.result() == QDialog::Accepted; }), "saved, and closed: %s", qPrintable(again.statusLabel()->text()));
    {
        const std::lock_guard<std::mutex> lock(server.state->mutex);
        CHECK(server.state->kinds.size() == 5 && server.state->kinds[1].name == "review" && server.state->kinds[1].retired &&
                  server.state->kinds[4].name == "client" && server.state->listVersion == 2,
              "the server has the list as it was made");
    }
    const AssetPathContext context = attributePathContext(f.attribute("hero"));
    CHECK(waitFor([&]() {
              try {
                  return context.labelKinds().size() == 5;
              } catch (const std::exception&) {
                  return false;
              }
          }),
          "and the menus ask again");

    // Saved over a list someone else changed since it was read.
    ManageLabelsDialog stale({lib});
    waitFor([&]() { return !stale.busy(); });
    {
        const std::lock_guard<std::mutex> lock(server.state->mutex);
        ++server.state->listVersion;
    }
    stale.addLabel("late");
    stale.accept();
    CHECK(waitFor([&]() { return !stale.busy(); }) && stale.statusLabel()->text().contains(QStringLiteral("changed meanwhile")) &&
              stale.result() != QDialog::Accepted,
          "refused: %s", qPrintable(stale.statusLabel()->text()));

    // Several libraries: one is chosen.
    usdcc::assets::Endpoint second = lib;
    second.id = "lib2";
    ManageLabelsDialog two({lib, second});
    CHECK(two.libraryBox()->count() == 2 && two.windowTitle() == QStringLiteral("Manage Labels"), "several libraries to choose from");
    waitFor([&]() { return !two.busy(); });
}

namespace {

// The asset field's ⋮ button, and its menu as it is when opened.
QMenu* openedMoreMenu(properties::PropertyEditor* editor) {
    for (QToolButton* button : editor->findChildren<QToolButton*>()) {
        if (button->accessibleName() != QStringLiteral("More for this path") || !button->menu()) continue;
        Q_EMIT button->menu()->aboutToShow();
        return button->menu();
    }
    return nullptr;
}

}  // namespace

USDCC_TEST(asset_path_menu_asset_field) {
    Fixture f;
    CHECK(f.stage, "the stage opened");
    if (!f.stage) return;
    // Its own, as theme::apply() would make: the field binds its sizes to one.
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       f.dir.filePath(QStringLiteral("ui.ini")));
    AssetPathActions& actions = AssetPathActions::instance();
    actions.clear();
    actions.add(action("test.pin", "Pin to Revision 12",
                       [](const AssetPathContext& c) { c.replacePath("Pin to Revision 12", "./a@12.usda"); }));
    // The file is there, so it resolves: the whole block, Copy Resolved Path too.
    QFile a(f.dir.filePath(QStringLiteral("a.usda")));
    CHECK(a.open(QIODevice::WriteOnly) && a.write("#usda 1.0\n") > 0, "a.usda written");
    a.close();
    const QStringList block{"Browse...", "-", "Open as Stage", "Show USDA",
                            "Show Prims", usdcc::ui::showInFileManagerText(), "Copy Path", "Copy Resolved Path"};

    // Without a context (Add Input's field): only its own entries.
    {
        std::unique_ptr<properties::PropertyEditor> plain(
            properties::createPropertyEditor(SdfValueTypeNames->Asset, properties::EditorHints::forAttribute(f.tex())));
        plain->setValue(VtValue(SdfAssetPath("./a.usda")));
        QMenu* menu = openedMoreMenu(plain.get());
        CHECK(menu, "a ⋮ button with a menu");
        if (!menu) return;
        CHECK(texts(menu) == block, "Browse, then the block: %s",
              qPrintable(texts(menu).join(", ")));
    }

    // With one, as the Attribute Editor makes it: the path's commands after them.
    properties::EditorHints hints = properties::EditorHints::forAttribute(f.tex());
    const UsdAttribute attribute = f.tex();
    UndoManager* undo = f.undo.get();
    const StageRefPtr stage = f.stage;
    int made = 0;
    hints.assetPathContext = [&made, attribute, undo, stage]() {
        ++made;
        AssetPathContext context = attributePathContext(attribute);
        bindAssetPathUndo(context, *undo, stage);
        return context;
    };
    std::unique_ptr<properties::PropertyEditor> editor(properties::createPropertyEditor(SdfValueTypeNames->Asset, hints));
    editor->setValue(VtValue(SdfAssetPath("./a.usda")));
    CHECK(made == 0, "no context until the menu opens");
    QMenu* menu = openedMoreMenu(editor.get());
    CHECK(menu && made == 1, "made when it opens");
    if (!menu) return;
    CHECK((texts(menu) == block + QStringList{"-", "Pin to Revision 12"}), "the block, then the plugin's: %s",
          qPrintable(texts(menu).join(", ")));

    QUndoStack* history = f.undo->stack(f.stage);
    const int steps = history->count();
    menu->actions().back()->trigger();
    CHECK(f.value() == "./a@12.usda" && history->count() == steps + 1, "the pin, one undo step: %s", f.value().c_str());

    // Opened again, it's made again: no entry twice.
    menu = openedMoreMenu(editor.get());
    CHECK(made == 2 && texts(menu).count(QStringLiteral("Pin to Revision 12")) == 1, "made afresh, each entry once");

    // An empty field has no path: Browse alone.
    editor->setValue(VtValue(SdfAssetPath()));
    menu = openedMoreMenu(editor.get());
    CHECK(made == 2 && texts(menu) == QStringList{"Browse..."}, "empty: Browse alone: %s",
          qPrintable(texts(menu).join(", ")));
}

// The asset field's revision button (docs/done/ASSET_PATH_ACTIONS.md §4.2): its pin, a menu of the
// others whose pick is the field's edit, and none for a path without revisions; and the summary
// the field's second line, the Dependencies column and the Layer Editor's tooltip show.
USDCC_TEST(asset_path_menu_asset_field_revision) {
    Fixture f;
    CHECK(f.stage, "the stage opened");
    if (!f.stage) return;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       f.dir.filePath(QStringLiteral("ui.ini")));
    AssetPathActions::instance().clear();
    const auto versioning = std::make_shared<GatedVersioning>();
    versioning->open = true;
    usdcc::assets::registerVersioning("ver", versioning);

    std::unique_ptr<properties::PropertyEditor> editor(properties::createPropertyEditor(
        SdfValueTypeNames->Asset, properties::EditorHints::forAttribute(f.attribute("hero"))));
    editor->setValue(VtValue(SdfAssetPath("ver://lib/chars/hero.usda@approved")));
    QToolButton* button = nullptr;
    for (QToolButton* candidate : editor->findChildren<QToolButton*>()) {
        if (candidate->accessibleName() == QStringLiteral("Revision")) button = candidate;
    }
    CHECK(button && button->isVisibleTo(editor.get()) && button->text() == QStringLiteral("@approved") && button->menu(),
          "a revision button, its pin on it: %s", button ? qPrintable(button->text()) : "none");
    if (!button || !button->menu()) {
        usdcc::assets::registerVersioning("ver", nullptr);
        return;
    }
    QMenu* menu = button->menu();
    Q_EMIT menu->aboutToShow();
    CHECK(waitFor([menu]() { return menu->actions().size() > 2; }), "the revisions came: %s",
          qPrintable(texts(menu).join(QLatin1Char('|'))));
    std::string written;
    QObject::connect(editor.get(), &properties::PropertyEditor::valueEdited, [&written](const VtValue& value) {
        if (value.IsHolding<SdfAssetPath>()) written = value.UncheckedGet<SdfAssetPath>().GetAssetPath();
    });
    menu->actions()[0]->trigger();
    CHECK(written == "ver://lib/chars/hero.usda", "Newest picked: the field's edit, %s", written.c_str());
    CHECK(button->text() == QStringLiteral("Newest"), "and the button says so: %s", qPrintable(button->text()));

    editor->setValue(VtValue(SdfAssetPath("./a.usda")));
    CHECK(!button->isVisibleTo(editor.get()), "a path without revisions: no button");

    const auto summary = [](const char* path) { return revisionSummary(pickedPathContext(path)); };
    CHECK(summary("ver://lib/chars/hero.usda@approved") == QStringLiteral("@approved → 12 · newer: 14"),
          "a label: what it is, and the newer one: %s", qPrintable(summary("ver://lib/chars/hero.usda@approved")));
    CHECK(summary("ver://lib/chars/hero.usda@14") == QStringLiteral("@14"), "the newest, by its number: %s",
          qPrintable(summary("ver://lib/chars/hero.usda@14")));
    CHECK(summary("ver://lib/chars/hero.usda") == QStringLiteral("newest → 14"), "unpinned: %s",
          qPrintable(summary("ver://lib/chars/hero.usda")));
    CHECK(summary("./a.usda").isEmpty(), "none for a path without revisions");
    usdcc::assets::registerVersioning("ver", nullptr);
}

USDCC_TEST(asset_path_menu_layer_editor) {
    Fixture f;
    CHECK(f.stage, "the stage opened");
    if (!f.stage) return;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       f.dir.filePath(QStringLiteral("ui.ini")));
    AssetPathActions& actions = AssetPathActions::instance();
    actions.clear();
    std::string seen;
    AssetPathAction repoint = action("test.repoint", "Point to Other", [&seen](const AssetPathContext& c) {
        seen = c.assetPath;
        c.replacePath("Point to Other", "./other.usda");
    });
    actions.add(repoint);

    const SdfLayerHandle root = f.stage->usdStage()->GetRootLayer();
    const std::string weak = root->GetSubLayerPaths()[0];
    const std::string weakId = SdfLayer::FindRelativeToLayer(root, weak)->GetIdentifier();
    LayerEditorViewPanel panel(&f.stages, f.stage, f.undo);

    {
        QMenu menu;
        panel.populateLayerMenu(&menu, root->GetIdentifier());
        QAction* entry = named(&menu, "test.repoint");
        CHECK(entry, "the root layer has the path's commands too");
    }

    QMenu menu;
    panel.populateLayerMenu(&menu, weakId);
    QAction* entry = named(&menu, "test.repoint");
    CHECK(entry && menu.actions().back() == entry, "after the menu's own entries");
    if (!entry) return;
    QUndoStack* history = f.undo->stack(f.stage);
    const int steps = history->count();
    entry->trigger();
    CHECK(seen == "./weak.usda", "the path as its parent writes it: %s", seen.c_str());
    CHECK(root->GetSubLayerPaths()[0] == "./other.usda", "the parent's entry rewritten: %s",
          std::string(root->GetSubLayerPaths()[0]).c_str());
    CHECK(history->count() == steps + 1 && history->undoText() == QStringLiteral("Point to Other"), "one undo step");
    history->undo();
    CHECK(root->GetSubLayerPaths()[0] == "./weak.usda", "undone");
}

// docs/done/ASSET_PATH_ACTIONS.md §5.5: the protocols' commands on servers, in the status bar's
// environment menu and the Asset Servers editor's row menu.
USDCC_TEST(asset_path_menu_server_actions) {
    usdcc::assets::Config config;
    for (const char* id : {"prod", "test", "bucket"}) {
        usdcc::assets::Endpoint& endpoint = config.endpoints[id];
        endpoint.id = id;
        endpoint.scheme = std::string(id) == "bucket" ? "s3" : "webdav";
        endpoint.url = std::string("https://") + id + ".example";
    }
    config.environments["test"]["webdav"]["studio"] = {"test", "prod"};
    config.environments["test"]["webdav"]["lib"] = {"prod"};
    config.environments["mixed"]["s3"]["bucket"] = {"bucket"};
    config.extends["mixed"] = {"test"};

    const ServerActionContext test = environmentServerContext(config, "test");
    CHECK(test.place == ServerActionContext::Place::Environment && test.environment == "test" &&
              test.endpoints.size() == 2 && test.endpoints[0].id == "prod" && test.endpoints[1].id == "test",
          "an environment's servers, each once: its stacks by name (lib, studio), each top first");
    const ServerActionContext mixed = environmentServerContext(config, "mixed");
    CHECK(mixed.endpoints.size() == 3 && mixed.endpoint("prod") && mixed.endpointsOf("s3").size() == 1,
          "and those of the environments it extends");
    CHECK(environmentServerContext(config, "nowhere").endpoints.empty(), "an environment there isn't has none");
    const ServerActionContext row = serverRowContext(config.endpoints.at("bucket"));
    CHECK(row.place == ServerActionContext::Place::Server && row.environment.empty() && row.endpoints.size() == 1,
          "a row: its one server");

    auto& registry = ServerActions::instance();
    std::vector<std::string> ran;
    const auto command = [](const char* id, const char* label, std::vector<std::string> schemes,
                            std::function<void(const ServerActionContext&)> run,
                            std::function<bool(const ServerActionContext&)> applies = {}) {
        ServerAction action;
        action.id = id;
        action.label = label;
        action.schemes = std::move(schemes);
        action.run = std::move(run);
        action.applies = std::move(applies);
        return action;
    };
    registry.add(command("test.web", "Open the Server's Web Page", {"WebDAV"},
                         [&ran](const ServerActionContext& context) { ran.push_back("web " + context.environment); }));
    registry.add(command(
        "test.labels", "Labels/Manage Labels...", {},
        [&ran](const ServerActionContext& context) { ran.push_back("labels " + context.endpoints[0].id); },
        [](const ServerActionContext& context) { return context.place == ServerActionContext::Place::Server; }));
    registry.add(command("test.fails", "Fails", {},
                         [](const ServerActionContext&) { throw std::runtime_error("no server"); }));
    const auto broken = [](const ServerActionContext&) -> bool { throw std::runtime_error("broken"); };
    registry.add(command("test.broken", "Broken", {}, [](const ServerActionContext&) {}, broken));
    CHECK(!registry.add(command("test.empty", "", {}, [](const ServerActionContext&) {})), "a command has a label");
    CHECK(registry.find("test.web") && registry.find("test.web")->schemes == std::vector<std::string>{"webdav"},
          "its protocols, lowercased");

    QMenu environmentMenu;
    environmentMenu.addAction(QStringLiteral("prod"));
    CHECK(addServerActions(&environmentMenu, test) == 2, "the environment's: by protocol and by applies");
    const QList<QAction*> entries = environmentMenu.actions();
    CHECK(entries.size() == 4 && entries[1]->isSeparator() &&
              entries[2]->text() == QStringLiteral("Open the Server's Web Page") &&
              entries[3]->text() == QStringLiteral("Fails"),
          "after a separator, in the order added");
    entries[2]->trigger();
    CHECK(ran == std::vector<std::string>{"web test"}, "it runs with the environment");
    entries[3]->trigger();  // a toast, nothing more

    QMenu rowMenu;
    CHECK(addServerActions(&rowMenu, row) == 2, "a WebDAV command isn't an S3 server's");
    QMenu* labels = rowMenu.actions().value(0) ? rowMenu.actions().value(0)->menu() : nullptr;
    CHECK(labels && rowMenu.actions()[0]->text() == QStringLiteral("Labels") && labels->actions().size() == 1 &&
              labels->actions()[0]->text() == QStringLiteral("Manage Labels..."),
          "\"Group/Name\" in a submenu");
    if (labels) labels->actions()[0]->trigger();
    CHECK(ran.size() == 2 && ran[1] == "labels bucket", "it runs with the row's server");
    CHECK(runServerAction("test.gone", row).has_value(), "one that's gone says so");

    for (const char* id : {"test.web", "test.labels", "test.fails", "test.broken"}) registry.remove(id);
    CHECK(registry.actions().empty(), "removed");
}
