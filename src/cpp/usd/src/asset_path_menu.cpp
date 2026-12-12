#include "usdcc/usd/asset_path_menu.h"

#include "usdcc/core/log.h"
#include "usdcc/ui/file_manager.h"
#include "usdcc/usd/asset_answers.h"
#include "usdcc/usd/asset_settings.h"
#include "usdcc/usd/preview_stage.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/prim_tree_dialog.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usda_preview_dialog.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QStringList>

#include <algorithm>
#include <functional>
#include <memory>
#include <set>
#include <stdexcept>

namespace usdcc::usd {

namespace {

using State = AssetPathContext::State;

// The file to open or show: as the place resolved it, else as written (an in-memory layer's
// identifier).
QString fileOf(const AssetPathContext& context) {
    return QString::fromStdString(context.resolvedPath.empty() ? context.assetPath : context.resolvedPath);
}

// Why the file can't be opened or shown, or nothing when it can.
std::optional<std::string> whyNotThere(const AssetPathContext& context) {
    switch (context.state) {
        case State::Missing: return QObject::tr("The file can't be found").toStdString();
        case State::Resolving: return QObject::tr("The server hasn't answered yet").toStdString();
        case State::Unknown: return QObject::tr("Not found").toStdString();
        case State::Found: break;
    }
    return std::nullopt;
}

// As whyNotThere(), and for a file that isn't a USD layer (a texture).
std::optional<std::string> whyNotLayer(const AssetPathContext& context) {
    if (std::optional<std::string> why = whyNotThere(context)) return why;
    if (!canPreviewUsda(fileOf(context))) return QObject::tr("Not a USD layer").toStdString();
    return std::nullopt;
}

// `context`'s path rewritten to `newPath`, as the undo step `what`; throws why when nothing
// could be written.
void rewriteTo(const AssetPathContext& context, const QString& what, const std::string& newPath) {
    const AssetPathRewrite result = context.replacePath(what.toStdString(), newPath);
    if (result.changed == 0 && !result.refused.empty()) throw std::runtime_error(result.refused.front().second);
}

// The revision `context`'s pin names now, for Pin to This Revision: why there's none, or
// AskingServer while its revisions are asked.
std::optional<usdcc::assets::Revision> pinnedRevision(const AssetPathContext& context, std::string* why) {
    std::vector<usdcc::assets::Revision> revisions;
    try {
        revisions = context.revisions();
    } catch (const AskingServer&) {
        throw;
    } catch (const std::exception& error) {
        *why = error.what();
        return std::nullopt;
    }
    const std::string pin = context.pin().value_or("");
    const usdcc::assets::Revision* now = usdcc::assets::revisionFor(revisions, pin);
    if (!now) {
        *why = QObject::tr("The server has no revision %1").arg(QString::fromStdString(pin)).toStdString();
        return std::nullopt;
    }
    return *now;
}

AssetPathAction builtIn(const char* id, const QString& label, std::function<void(const AssetPathContext&)> run,
                        std::function<std::optional<std::string>(const AssetPathContext&)> disabled = {},
                        std::function<bool(const AssetPathContext&)> applies = {}) {
    AssetPathAction action;
    action.id = id;
    action.label = label.toStdString();
    action.run = std::move(run);
    action.disabled = std::move(disabled);
    action.applies = std::move(applies);
    return action;
}

}  // namespace

void ensureBuiltInAssetPathActions() {
    AssetPathActions& actions = AssetPathActions::instance();
    if (!actions.builtIns().empty()) return;
    actions.addBuiltIn(builtIn(
        "usdcc.open_as_stage", QObject::tr("Open as Stage"), [](const AssetPathContext& c) { openStageFile(fileOf(c)); },
        [](const AssetPathContext& c) -> std::optional<std::string> {
            if (std::optional<std::string> why = whyNotLayer(c)) return why;
            if (c.stage && c.stage->GetRootLayer()->GetIdentifier() == fileOf(c).toStdString()) {
                return QObject::tr("It's this stage's root layer").toStdString();
            }
            return std::nullopt;
        },
        // The Open dialog is choosing a file, not opening one beside it.
        [](const AssetPathContext& c) { return c.place != AssetPathContext::Place::Picker; }));
    actions.addBuiltIn(builtIn(
        "usdcc.show_usda", QObject::tr("Show USDA"),
        [](const AssetPathContext& c) { showUsdaPreview(fileOf(c), QApplication::activeWindow()); }, whyNotLayer));
    actions.addBuiltIn(builtIn(
        "usdcc.show_prims", QObject::tr("Show Prims"),
        [](const AssetPathContext& c) { showPrimTree(fileOf(c), QApplication::activeWindow()); }, whyNotLayer));
    actions.addBuiltIn(builtIn(
        "usdcc.show_in_file_manager", usdcc::ui::showInFileManagerText(),
        [](const AssetPathContext& c) { usdcc::ui::showInFileManager(fileOf(c)); },
        [](const AssetPathContext& c) -> std::optional<std::string> {
            if (std::optional<std::string> why = whyNotThere(c)) return why;
            if (!QFileInfo::exists(fileOf(c))) return QObject::tr("Not a file on this computer").toStdString();
            return std::nullopt;
        }));
    // Several files: one line each.
    const auto lines = [](QString (*of)(const AssetPathContext&)) {
        return [of](const std::vector<AssetPathContext>& contexts) {
            QStringList text;
            for (const AssetPathContext& c : contexts) text << of(c);
            QApplication::clipboard()->setText(text.join(QLatin1Char('\n')));
        };
    };
    static QString (*const asWritten)(const AssetPathContext&) = [](const AssetPathContext& c) {
        return QString::fromStdString(c.assetPath);
    };
    static QString (*const asResolved)(const AssetPathContext&) = [](const AssetPathContext& c) {
        return displayPath(fileOf(c));
    };
    AssetPathAction copy = builtIn("usdcc.copy_path", QObject::tr("Copy Path"),
                                   [](const AssetPathContext& c) { QApplication::clipboard()->setText(asWritten(c)); });
    copy.runMany = lines(asWritten);
    actions.addBuiltIn(std::move(copy));
    AssetPathAction copyResolved = builtIn(
        "usdcc.copy_resolved_path", QObject::tr("Copy Resolved Path"),
        [](const AssetPathContext& c) { QApplication::clipboard()->setText(asResolved(c)); }, {},
        [](const AssetPathContext& c) { return !c.resolvedPath.empty() && c.resolvedPath != c.assetPath; });
    copyResolved.runMany = lines(asResolved);
    actions.addBuiltIn(std::move(copyResolved));

    // Revisions (§4.2), for a path that has them. Not in the Open dialog: it chooses which
    // revision it writes instead.
    static bool (*const versioned)(const AssetPathContext&) = [](const AssetPathContext& c) {
        return c.place != AssetPathContext::Place::Picker && c.versioning() != nullptr;
    };
    // Its entries are a submenu, filled when the menu is (attachRevisionMenu()).
    actions.addBuiltIn(builtIn(
        "usdcc.revision", QObject::tr("Revision"), [](const AssetPathContext&) {},
        [](const AssetPathContext& c) { return c.whyNotRewritable(); }, versioned));
    actions.addBuiltIn(builtIn(
        "usdcc.pin_to_revision", QObject::tr("Pin to This Revision"),
        [](const AssetPathContext& c) {
            std::string why;
            const std::optional<usdcc::assets::Revision> now = pinnedRevision(c, &why);
            if (!now) throw std::runtime_error(why);
            const QString id = QString::fromStdString(now->id);
            rewriteTo(c, QObject::tr("Pin to Revision %1").arg(id), c.withPin(now->id));
        },
        [](const AssetPathContext& c) -> std::optional<std::string> {
            if (std::optional<std::string> why = c.whyNotRewritable()) return why;
            std::string why;
            const std::optional<usdcc::assets::Revision> now = pinnedRevision(c, &why);
            if (!now) return why;
            if (now->id == c.pin().value_or("")) {
                return QObject::tr("Already pinned to revision %1").arg(QString::fromStdString(now->id)).toStdString();
            }
            return std::nullopt;
        },
        versioned));
    actions.addBuiltIn(builtIn(
        "usdcc.use_newest", QObject::tr("Use Newest"),
        [](const AssetPathContext& c) { rewriteTo(c, QObject::tr("Use Newest"), c.withPin({})); },
        [](const AssetPathContext& c) -> std::optional<std::string> {
            if (std::optional<std::string> why = c.whyNotRewritable()) return why;
            if (c.pin().value_or("").empty()) return QObject::tr("It's the newest already").toStdString();
            return std::nullopt;
        },
        versioned));
}

void bindAssetPathUndo(AssetPathContext& context, UndoManager& undo, const StageRefPtr& stage) {
    context.rewriter = [undo = &undo, weak = std::weak_ptr<Stage>(stage), sites = context.sites](
                           const std::string& what, const std::function<std::string(const std::string&)>& rewrite) {
        AssetPathRewrite result;
        const StageRefPtr locked = weak.lock();
        if (!locked) return result;
        undo->applyAcrossLayers(locked, siteLayers(sites), QString::fromStdString(what), [&]() {
            result = rewriteAssetPaths(locked->usdStage(), sites, rewrite);
            return result.changed > 0;  // nothing written: no step
        });
        return result;
    };
}

namespace {

// The entries for `actions`, at the end of `menu`; `trigger` runs one, by id and its title.
int addEntries(QMenu* menu, const std::vector<ApplicableAssetPathAction>& actions,
               const std::function<void(const std::string& id, const QString& title)>& trigger) {
    if (actions.empty()) return 0;
    if (!menu->actions().isEmpty() && !menu->actions().back()->isSeparator()) menu->addSeparator();
    bool builtIns = actions.front().builtIn;
    for (const ApplicableAssetPathAction& found : actions) {
        // The plugins' after the app's own block.
        if (builtIns && !found.builtIn) menu->addSeparator();
        builtIns = found.builtIn;
        QMenu* parent = menu;
        const QStringList parts = QString::fromStdString(found.label).split(QLatin1Char('/'));
        for (int i = 0; i + 1 < parts.size(); ++i) {
            QMenu* sub = nullptr;
            for (QAction* existing : parent->actions()) {
                if (existing->menu() && existing->text() == parts[i]) sub = existing->menu();
            }
            parent = sub ? sub : parent->addMenu(parts[i]);
            parent->setToolTipsVisible(true);
        }
        QAction* action = parent->addAction(parts.back());
        action->setObjectName(QString::fromStdString(found.id));
        if (found.disabled) {
            action->setEnabled(false);
            action->setToolTip(QString::fromStdString(*found.disabled));
        }
        const std::string id = found.id;
        const QString title = QString(parts.back()).remove(QStringLiteral("..."));
        QObject::connect(action, &QAction::triggered, menu, [id, title, trigger]() { trigger(id, title); });
    }
    menu->setToolTipsVisible(true);
    return int(actions.size());
}

// The entries of registered commands in `menu` brought up to date with `now`, what applies
// now: greyed or not, with the reason, or hidden when it doesn't apply any more.
void updateEntries(QMenu* menu, const std::vector<ApplicableAssetPathAction>& now) {
    for (QAction* action : menu->findChildren<QAction*>()) {
        const std::string id = action->objectName().toStdString();
        if (id.empty() || !AssetPathActions::instance().find(id)) continue;
        const auto found = std::find_if(now.begin(), now.end(), [&id](const ApplicableAssetPathAction& a) { return a.id == id; });
        action->setVisible(found != now.end());
        if (found == now.end()) continue;
        action->setEnabled(!found->disabled);
        action->setToolTip(QString::fromStdString(found->disabled.value_or("")));
    }
}

// While an entry waits for the server (AskingServer), the menu is brought up to date each time
// servers answer, until it closes (§6.2). `applicable` says what applies now.
void watchAsking(QMenu* menu, const std::vector<ApplicableAssetPathAction>& actions,
                 std::function<std::vector<ApplicableAssetPathAction>()> applicable) {
    if (std::none_of(actions.begin(), actions.end(), [](const ApplicableAssetPathAction& a) { return a.asking; })) return;
    auto* watcher = new QObject(menu);
    QObject::connect(&AssetAnswers::instance(), &AssetAnswers::changed, watcher,
                     [menu, applicable = std::move(applicable)]() { updateEntries(menu, applicable()); });
    // A menu filled each time it opens makes a new one then.
    QObject::connect(menu, &QMenu::aboutToHide, watcher, &QObject::deleteLater);
}

// Asks `question`, if there is one: whether to go on.
bool confirmed(const std::string& question, const QString& title, QWidget* dialogParent) {
    return question.empty() ||
           QMessageBox::question(dialogParent, title, QString::fromStdString(question)) == QMessageBox::Yes;
}

void reportFailure(const QString& title, const std::optional<std::string>& error) {
    if (error) USDCC_LOG_TOAST(usdcc::core::LogLevel::Error, "usdcc.assets", "{} failed: {}", title.toStdString(), *error);
}

}  // namespace

namespace {

// A revision's line in the Revision menu: "12 · ben · 3 Dec 2026 · first look".
QString revisionLine(const usdcc::assets::Revision& revision) {
    QStringList parts{QString::fromStdString(revision.id)};
    if (!revision.by.empty()) parts << QString::fromStdString(revision.by);
    if (revision.time > 0) {
        parts << QDateTime::fromSecsSinceEpoch(static_cast<qint64>(revision.time)).toString(QStringLiteral("d MMM yyyy"));
    }
    if (!revision.note.empty()) parts << QString::fromStdString(revision.note);
    return parts.join(QStringLiteral("  ·  "));
}

// The Revision entry `menu` has, made a submenu of `context`'s revisions, each a rewrite of the
// path where it's written.
void attachRevisionMenu(QMenu* menu, const AssetPathContext& context) {
    for (QAction* entry : menu->actions()) {
        if (entry->objectName() != QLatin1String("usdcc.revision")) continue;
        auto* revisions = new QMenu(menu);
        revisions->setObjectName(QStringLiteral("usdcc.revision.menu"));
        entry->setMenu(revisions);
        const auto pick = [context](const QString& what, const std::string& path) {
            try {
                rewriteTo(context, what, path);
            } catch (const std::exception& error) {
                reportFailure(what, std::string(error.what()));
            }
        };
        fillRevisionMenu(revisions, context, pick);
        // Opened again: what the server has said since.
        QObject::connect(revisions, &QMenu::aboutToShow, revisions,
                         [revisions, context, pick]() { fillRevisionMenu(revisions, context, pick); });
    }
}

// Runs the command `id` on `context` from a menu entry.
std::function<void(const std::string&, const QString&)> runner(const AssetPathContext& context, QWidget* dialogParent) {
    return [context, dialogParent](const std::string& id, const QString& title) {
        // Found again: the menu may outlive a plugin's command.
        const AssetPathAction* command = AssetPathActions::instance().find(id);
        if (!command || !confirmed(confirmationText(*command, context), title, dialogParent)) return;
        reportFailure(title, runAssetPathAction(id, context));
    };
}

}  // namespace

int addAssetPathActions(QMenu* menu, const AssetPathContext& context, QWidget* dialogParent) {
    if (!menu) return 0;
    ensureBuiltInAssetPathActions();
    const std::vector<ApplicableAssetPathAction> actions = AssetPathActions::instance().applicable(context);
    watchAsking(menu, actions, [context]() { return AssetPathActions::instance().applicable(context); });
    const int added = addEntries(menu, actions, runner(context, dialogParent));
    attachRevisionMenu(menu, context);
    return added;
}

int addBuiltInAssetPathActions(QMenu* menu, const AssetPathContext& context, QWidget* dialogParent) {
    if (!menu) return 0;
    ensureBuiltInAssetPathActions();
    const auto builtIns = [context]() {
        std::vector<ApplicableAssetPathAction> actions = AssetPathActions::instance().applicable(context);
        actions.erase(std::remove_if(actions.begin(), actions.end(), [](const ApplicableAssetPathAction& a) { return !a.builtIn; }),
                      actions.end());
        return actions;
    };
    const std::vector<ApplicableAssetPathAction> actions = builtIns();
    watchAsking(menu, actions, builtIns);
    const int added = addEntries(menu, actions, runner(context, dialogParent));
    attachRevisionMenu(menu, context);
    return added;
}

int addAssetPathActions(QMenu* menu, const std::vector<AssetPathContext>& contexts, UndoManager* undo,
                        const StageRefPtr& stage, QWidget* dialogParent) {
    if (!menu || contexts.empty()) return 0;
    if (contexts.size() == 1) {
        AssetPathContext context = contexts.front();
        if (undo && stage) bindAssetPathUndo(context, *undo, stage);
        return addAssetPathActions(menu, context, dialogParent);
    }
    ensureBuiltInAssetPathActions();
    const std::weak_ptr<Stage> weak = stage;
    // A submenu of revisions is one file's: none for several.
    const auto applicable = [contexts]() {
        std::vector<ApplicableAssetPathAction> actions = AssetPathActions::instance().applicable(contexts);
        actions.erase(std::remove_if(actions.begin(), actions.end(),
                                     [](const ApplicableAssetPathAction& a) { return a.id == "usdcc.revision"; }),
                      actions.end());
        return actions;
    };
    const std::vector<ApplicableAssetPathAction> actions = applicable();
    watchAsking(menu, actions, applicable);
    return addEntries(
        menu, actions,
        [contexts, undo, weak, dialogParent](const std::string& id, const QString& title) {
            const AssetPathAction* command = AssetPathActions::instance().find(id);
            if (!command || !confirmed(confirmationText(*command, contexts), title, dialogParent)) return;
            const StageRefPtr locked = weak.lock();
            // The app's own write nothing: no step to wrap them in.
            const std::vector<AssetPathAction>& builtIns = AssetPathActions::instance().builtIns();
            const bool builtIn = std::any_of(builtIns.begin(), builtIns.end(),
                                             [&id](const AssetPathAction& a) { return a.id == id; });
            if (!undo || !locked || builtIn) {
                reportFailure(title, runAssetPathAction(id, contexts));
                return;
            }
            // Every file's rewrites in one step: each writes directly, inside it, counting.
            std::vector<AssetPathContext> batch = contexts;
            std::vector<PXR_NS::SdfLayerHandle> layers;
            const auto changed = std::make_shared<int>(0);
            for (AssetPathContext& context : batch) {
                for (const PXR_NS::SdfLayerHandle& layer : siteLayers(context.sites)) {
                    if (std::find(layers.begin(), layers.end(), layer) == layers.end()) layers.push_back(layer);
                }
                context.rewriter = [usd = locked->usdStage(), sites = context.sites, changed](
                                       const std::string&, const std::function<std::string(const std::string&)>& rewrite) {
                    AssetPathRewrite result = rewriteAssetPaths(usd, sites, rewrite);
                    *changed += result.changed;
                    return result;
                };
            }
            std::optional<std::string> error;
            undo->applyAcrossLayers(locked, layers, title, [&]() {
                error = runAssetPathAction(id, batch);
                return *changed > 0;  // nothing written: no step
            });
            reportFailure(title, error);
        });
}

void fillRevisionMenu(QMenu* menu, const AssetPathContext& context,
                      std::function<void(const QString& what, const std::string& path)> pick) {
    if (!menu) return;
    menu->clear();
    const std::string pin = context.pin().value_or("");
    const auto add = [menu, &context, &pin, &pick](const QString& text, const std::string& to, const QString& what) {
        QAction* action = menu->addAction(text);
        action->setCheckable(true);
        action->setChecked(to == pin);
        QObject::connect(action, &QAction::triggered, menu, [pick, path = context.withPin(to), what]() { pick(what, path); });
    };
    add(QObject::tr("Newest"), {}, QObject::tr("Use Newest"));
    std::vector<usdcc::assets::Revision> revisions;
    QString problem;
    try {
        revisions = context.revisions();
    } catch (const AskingServer&) {
        problem = QObject::tr("Loading…");
        // Filled again as servers answer, until the menu closes; one watcher however often.
        const QString watching = QStringLiteral("usdcc.revision.watcher");
        if (!menu->findChild<QObject*>(watching, Qt::FindDirectChildrenOnly)) {
            auto* watcher = new QObject(menu);
            watcher->setObjectName(watching);
            QObject::connect(&AssetAnswers::instance(), &AssetAnswers::changed, watcher,
                             [menu, context, pick]() { fillRevisionMenu(menu, context, pick); });
            QObject::connect(menu, &QMenu::aboutToHide, watcher, [watcher]() {
                watcher->setObjectName(QString());  // not found if it opens again meanwhile
                watcher->deleteLater();
            });
        }
    } catch (const std::exception& error) {
        problem = QString::fromStdString(error.what());
    }
    if (!problem.isEmpty()) {
        menu->addAction(problem)->setEnabled(false);
        return;
    }
    std::set<std::string> labels;
    for (const usdcc::assets::Revision& revision : revisions) {
        for (const std::string& label : revision.labels) {
            if (!labels.insert(label).second) continue;
            add(QStringLiteral("%1 → %2").arg(QString::fromStdString(label), QString::fromStdString(revision.id)), label,
                QObject::tr("Pin to %1").arg(QString::fromStdString(label)));
        }
    }
    if (!revisions.empty()) menu->addSeparator();
    for (const usdcc::assets::Revision& revision : revisions) {
        add(revisionLine(revision), revision.id, QObject::tr("Pin to Revision %1").arg(QString::fromStdString(revision.id)));
    }
}

QString revisionSummary(const AssetPathContext& context) {
    if (!context.versioning()) return {};
    const std::string pin = context.pin().value_or("");
    const QString pinned = pin.empty() ? QObject::tr("newest") : QStringLiteral("@") + QString::fromStdString(pin);
    std::vector<usdcc::assets::Revision> revisions;
    try {
        revisions = context.revisions();
    } catch (const std::exception&) {
        return pinned;  // asked, or the server couldn't say
    }
    const usdcc::assets::Revision* now = usdcc::assets::revisionFor(revisions, pin);
    if (!now) return pinned;
    QString summary = now->id == pin ? pinned : QStringLiteral("%1 → %2").arg(pinned, QString::fromStdString(now->id));
    if (!revisions.empty() && revisions.front().id != now->id) {
        summary += QObject::tr(" · newer: %1").arg(QString::fromStdString(revisions.front().id));
    }
    return summary;
}

}  // namespace usdcc::usd
