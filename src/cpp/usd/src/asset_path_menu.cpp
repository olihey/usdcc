#include "usdcc/usd/asset_path_menu.h"

#include "usdcc/core/log.h"
#include "usdcc/core/worker.h"
#include "usdcc/ui/file_manager.h"
#include "usdcc/usd/asset_answers.h"
#include "usdcc/usd/asset_settings.h"
#include "usdcc/usd/manage_labels_dialog.h"
#include "usdcc/usd/preview_stage.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/prim_tree_dialog.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usda_preview_dialog.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QStringList>
#include <QTreeWidget>
#include <QVBoxLayout>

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

// The server's operation on `context`'s path, sent on a worker (§7): a failure is a toast in
// the server's words; on success what servers said of the path is forgotten, so the panels ask
// again, and `done` gets the answer.
void callServer(const AssetPathContext& context, const std::string& operation, const QJsonObject& with, const QString& title,
                std::function<void(const QJsonObject& answer)> done) {
    const std::string json = QJsonDocument(with).toJson(QJsonDocument::Compact).toStdString();
    usdcc::core::runOnWorker(
        QCoreApplication::instance(), {.category = "usdcc.assets", .what = title.toStdString()},
        [context, operation, json]() {
            usdcc::assets::Cancel cancel;
            return context.call(operation, json, cancel);
        },
        [context, title, done = std::move(done)](std::optional<usdcc::assets::Result<std::string>> answer) {
            if (!answer) return;  // threw: logged
            if (!answer->ok()) {
                USDCC_LOG_TOAST(usdcc::core::LogLevel::Error, "usdcc.assets", "{} failed: {}", title.toStdString(),
                                answer->message.empty() ? std::string(usdcc::assets::statusName(answer->status)) : answer->message);
                return;
            }
            context.forget();
            if (done) done(QJsonDocument::fromJson(QByteArray::fromStdString(answer->value)).object());
        });
}

// Publishes the files of `contexts` with one note, on a worker, one call per file: each that
// changed becomes its next revision (docs/done/FILE_REVISIONS.md §4.3). One toast says what came of
// it.
void publishFiles(const std::vector<AssetPathContext>& contexts, const QString& note) {
    struct Outcome {
        std::vector<std::pair<std::string, int>> published;  // name, revision
        std::vector<std::string> unchanged;
        std::vector<std::string> failed;  // "name: why"
    };
    const std::string json =
        QJsonDocument(QJsonObject{{QStringLiteral("note"), note}}).toJson(QJsonDocument::Compact).toStdString();
    usdcc::core::runOnWorker(
        QCoreApplication::instance(), {.category = "usdcc.assets", .what = "Publish"},
        [contexts, json]() {
            Outcome outcome;
            for (const AssetPathContext& context : contexts) {
                usdcc::assets::Cancel cancel;
                const usdcc::assets::Result<std::string> answer = context.call("publish", json, cancel);
                if (!answer.ok()) {
                    outcome.failed.push_back(context.name() + ": " +
                                             (answer.message.empty() ? std::string(usdcc::assets::statusName(answer.status))
                                                                     : answer.message));
                    continue;
                }
                const QJsonObject made = QJsonDocument::fromJson(QByteArray::fromStdString(answer.value)).object();
                const QJsonArray published = made.value(QStringLiteral("published")).toArray();
                if (published.isEmpty()) {
                    outcome.unchanged.push_back(context.name());
                } else {
                    outcome.published.emplace_back(context.name(), published.first().toObject().value(QStringLiteral("revision")).toInt());
                }
            }
            return outcome;
        },
        [contexts](std::optional<Outcome> outcome) {
            if (!outcome) return;  // threw: logged
            for (const AssetPathContext& context : contexts) context.forget();
            for (const std::string& failure : outcome->failed) {
                USDCC_LOG_TOAST(usdcc::core::LogLevel::Error, "usdcc.assets", "Publish failed: {}", failure);
            }
            if (outcome->published.size() == 1 && outcome->unchanged.empty()) {
                USDCC_LOG_TOAST(usdcc::core::LogLevel::Info, "usdcc.assets", "Published {} as revision {}",
                                outcome->published.front().first, outcome->published.front().second);
            } else if (outcome->published.empty() && outcome->unchanged.size() == 1) {
                USDCC_LOG_TOAST(usdcc::core::LogLevel::Info, "usdcc.assets",
                                "{} hasn't changed since its last revision: nothing published", outcome->unchanged.front());
            } else if (!outcome->published.empty() || !outcome->unchanged.empty()) {
                USDCC_LOG_TOAST(usdcc::core::LogLevel::Info, "usdcc.assets", "Published {} {}; {} hadn't changed",
                                outcome->published.size(), outcome->published.size() == 1 ? "file" : "files",
                                outcome->unchanged.size());
            }
        });
}

// The note for a publish of `what`, or nothing when it's cancelled.
std::optional<QString> askPublishNote(const QString& what) {
    bool ok = false;
    const QString note = QInputDialog::getMultiLineText(
        QApplication::activeWindow(), QObject::tr("Publish"),
        QObject::tr("%1, as it is now, becomes its next revision, unless it hasn't changed. A note for its history:").arg(what),
        QString(), &ok);
    if (!ok) return std::nullopt;
    return note;
}

// What a command of the server's needs first: that the protocol has it, and the right.
std::optional<std::string> whyNotOnServer(const AssetPathContext& context, const char* right) {
    if (!context.can(right)) {
        return std::string(right) == "write" ? QObject::tr("You may not write to this library").toStdString()
                                             : QObject::tr("You may not move labels in this library").toStdString();
    }
    return std::nullopt;
}

// The revision `context` is, for a command on it: why there's none.
std::optional<std::string> whyNoRevision(const AssetPathContext& context) {
    std::string why;
    if (!pinnedRevision(context, &why)) {
        return why.empty() || why.find("no revision ") != std::string::npos ? QObject::tr("Nothing is published yet").toStdString() : why;
    }
    return std::nullopt;
}

// Why there are no revisions to show or label: none published, or the server couldn't say.
// AskingServer while it's asked.
std::optional<std::string> whyNoRevisions(const AssetPathContext& context) {
    try {
        if (context.revisions().empty()) return QObject::tr("Nothing is published yet").toStdString();
    } catch (const AskingServer&) {
        throw;
    } catch (const std::exception& error) {
        return std::string(error.what());
    }
    return std::nullopt;
}

// The path anyone can open that revision with: absolute, and pinned to its number.
std::string revisionLink(const AssetPathContext& context, const std::string& id) {
    const std::string uri = assetPathScheme(context.assetPath).empty() ? context.serverPath() : context.assetPath;
    const std::shared_ptr<usdcc::assets::Versioning> versioning = context.versioning();
    return versioning ? versioning->withPin(uri, id) : uri;
}

// Move Label…: a label (one there is, or a new name) and the revision to put it on. Nothing
// when it's cancelled.
std::optional<std::pair<std::string, std::string>> askLabelMove(const AssetPathContext& context,
                                                                const std::vector<usdcc::assets::Revision>& revisions,
                                                                const std::string& now) {
    QDialog dialog(QApplication::activeWindow());
    dialog.setObjectName(QStringLiteral("usdcc.move_label.dialog"));
    dialog.setWindowTitle(QObject::tr("Move Label"));
    auto* label = new QComboBox(&dialog);
    label->setObjectName(QStringLiteral("assetLabel"));
    label->setEditable(true);
    std::set<std::string> labels;
    for (const usdcc::assets::Revision& revision : revisions) labels.insert(revision.labels.begin(), revision.labels.end());
    labels.insert("approved");
    for (const std::string& name : labels) label->addItem(QString::fromStdString(name));
    auto* revision = new QComboBox(&dialog);
    revision->setObjectName(QStringLiteral("assetLabelRevision"));
    for (const usdcc::assets::Revision& each : revisions) {
        revision->addItem(revisionLine(each), QString::fromStdString(each.id));
        if (each.id == now) revision->setCurrentIndex(revision->count() - 1);
    }
    auto* form = new QFormLayout;
    form->addRow(QObject::tr("Label:"), label);
    form->addRow(QObject::tr("On revision:"), revision);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(QObject::tr("Paths pinned to the label read the revision it's on: %1")
                                     .arg(QString::fromStdString(context.name())),
                                 &dialog));
    layout->addLayout(form);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return std::nullopt;
    const std::string name = label->currentText().trimmed().toStdString();
    if (name.empty() || revision->currentIndex() < 0) return std::nullopt;
    return std::make_pair(name, revision->currentData().toString().toStdString());
}

// Show History…: the revisions, newest first, in a window of their own. A row's menu has the
// labels, for that revision (docs/done/REVISION_LABELS.md §4.2): how one goes on a revision the
// path isn't at. The rows follow what the server says after a change.
void showHistory(const AssetPathContext& context, const std::vector<usdcc::assets::Revision>& revisions) {
    auto* dialog = new QDialog(QApplication::activeWindow());
    dialog->setObjectName(QStringLiteral("usdcc.history.dialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QObject::tr("History of %1").arg(QString::fromStdString(context.name())));
    auto* list = new QTreeWidget(dialog);
    list->setObjectName(QStringLiteral("revisionHistory"));
    list->setRootIsDecorated(false);
    list->setHeaderLabels({QObject::tr("Revision"), QObject::tr("Labels"), QObject::tr("When"), QObject::tr("By"), QObject::tr("Note")});
    // Only when they're others than the rows show: servers answer about many things.
    const auto shown = std::make_shared<std::string>();
    const auto fill = [list, context, shown](const std::vector<usdcc::assets::Revision>& all) {
        std::string showing;
        for (const usdcc::assets::Revision& revision : all) {
            showing += revision.id + "\n";
            for (const std::string& name : revision.labels) showing += name + "\n";
        }
        if (list->topLevelItemCount() > 0 && showing == *shown) return;
        *shown = showing;
        const QString chosen = list->currentItem() ? list->currentItem()->text(0) : QString();
        list->clear();
        const usdcc::assets::Revision* now = usdcc::assets::revisionFor(all, context.pin().value_or(""));
        for (const usdcc::assets::Revision& revision : all) {
            QStringList labels;
            for (const std::string& name : revision.labels) labels << QString::fromStdString(name);
            auto* row = new QTreeWidgetItem(list, {QString::fromStdString(revision.id), labels.join(QStringLiteral(", ")),
                                                   revision.time > 0 ? QDateTime::fromSecsSinceEpoch(static_cast<qint64>(revision.time)).toString(QStringLiteral("d MMM yyyy hh:mm")) : QString(),
                                                   QString::fromStdString(revision.by), QString::fromStdString(revision.note)});
            if (now && now->id == revision.id) {
                QFont bold = row->font(0);
                bold.setBold(true);
                for (int column = 0; column < 5; ++column) row->setFont(column, bold);
            }
            if (row->text(0) == chosen) list->setCurrentItem(row);
        }
    };
    fill(revisions);
    list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    // What the server said since: after a label went on or came off here, or anywhere.
    QObject::connect(&AssetAnswers::instance(), &AssetAnswers::changed, list, [fill, context]() {
        try {
            fill(context.revisions());
        } catch (const std::exception&) {  // NOLINT(bugprone-empty-catch): asked, or it couldn't say; the rows stay
        }
    });
    if (context.offers("put_label")) {
        list->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(list, &QTreeWidget::customContextMenuRequested, list, [list, context, dialog](const QPoint& at) {
            QTreeWidgetItem* row = list->itemAt(at);
            if (!row) return;
            QMenu menu(list);
            menu.setObjectName(QStringLiteral("usdcc.history.menu"));
            QMenu* labels = menu.addMenu(QObject::tr("Label"));
            labels->setObjectName(QStringLiteral("usdcc.label.menu"));
            fillLabelMenu(labels, {context}, row->text(0).toStdString(), dialog);
            menu.exec(list->viewport()->mapToGlobal(at));
        });
    }
    auto* layout = new QVBoxLayout(dialog);
    layout->addWidget(new QLabel(QString::fromStdString(context.serverPath().empty() ? context.assetPath : context.serverPath()), dialog));
    layout->addWidget(list);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    layout->addWidget(buttons);
    dialog->resize(640, 360);
    dialog->show();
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

    // A path's revisions as the server has them (§5.5): the list, and a link to one. Anywhere
    // it's shown, the Open dialog too: neither writes the path.
    static bool (*const hasRevisions)(const AssetPathContext&) = [](const AssetPathContext& c) {
        return c.versioning() != nullptr;
    };
    actions.addBuiltIn(builtIn(
        "usdcc.show_history", QObject::tr("Show History..."), [](const AssetPathContext& c) { showHistory(c, c.revisions()); },
        whyNoRevisions, hasRevisions));
    actions.addBuiltIn(builtIn(
        "usdcc.copy_revision_link", QObject::tr("Copy Link to This Revision"),
        [](const AssetPathContext& c) {
            const std::optional<usdcc::assets::Revision> now = c.revision();
            if (!now) throw std::runtime_error(QObject::tr("Nothing is published yet").toStdString());
            QApplication::clipboard()->setText(QString::fromStdString(revisionLink(c, now->id)));
        },
        whyNoRevision, hasRevisions));

    // Changes on the server, for a protocol that has them (the asset server's): no undo, so each
    // asks or says what it does first (§5.3).
    AssetPathAction publish = builtIn(
        "usdcc.publish", QObject::tr("Publish..."),
        [](const AssetPathContext& c) {
            if (const std::optional<QString> note = askPublishNote(QString::fromStdString(c.name()))) publishFiles({c}, *note);
        },
        [](const AssetPathContext& c) { return whyNotOnServer(c, "write"); },
        [](const AssetPathContext& c) { return c.versioning() != nullptr && c.offers("publish"); });
    publish.runMany = [](const std::vector<AssetPathContext>& contexts) {
        if (contexts.empty()) return;
        const QString what = contexts.size() == 1 ? QString::fromStdString(contexts.front().name())
                                                  : QObject::tr("Each of the %1 files").arg(contexts.size());
        if (const std::optional<QString> note = askPublishNote(what)) publishFiles(contexts, *note);
    };
    actions.addBuiltIn(std::move(publish));
    // The labels of the server's list (docs/done/REVISION_LABELS.md §4.2). Its entries are a
    // submenu, filled when the menu is (attachLabelMenu()).
    actions.addBuiltIn(builtIn(
        "usdcc.label", QObject::tr("Label"), [](const AssetPathContext&) {}, whyNoRevision,
        [](const AssetPathContext& c) { return c.versioning() != nullptr && c.offers("put_label"); }));
    // A server whose labels are any name, with no list of them: one command for `approved`,
    // and a dialog for the rest.
    static bool (*const typedLabels)(const AssetPathContext&) = [](const AssetPathContext& c) {
        return c.versioning() != nullptr && c.offers("move_label") && !c.offers("put_label");
    };
    AssetPathAction approve = builtIn(
        "usdcc.approve", QObject::tr("Approve This Revision"),
        [](const AssetPathContext& c) {
            const std::optional<usdcc::assets::Revision> now = c.revision();
            if (!now) throw std::runtime_error(QObject::tr("Nothing is published yet").toStdString());
            const int number = QString::fromStdString(now->id).toInt();
            callServer(c, "move_label", QJsonObject{{QStringLiteral("label"), QStringLiteral("approved")}, {QStringLiteral("revision"), number}},
                       QObject::tr("Approve"), [number](const QJsonObject&) {
                           USDCC_LOG_TOAST(usdcc::core::LogLevel::Info, "usdcc.assets", "Revision {} is approved", number);
                       });
        },
        [](const AssetPathContext& c) -> std::optional<std::string> {
            if (std::optional<std::string> why = whyNotOnServer(c, "labels")) return why;
            if (std::optional<std::string> why = whyNoRevision(c)) return why;
            const std::optional<usdcc::assets::Revision> now = c.revision();
            if (std::find(now->labels.begin(), now->labels.end(), "approved") != now->labels.end()) {
                return QObject::tr("It's approved already").toStdString();
            }
            return std::nullopt;
        },
        typedLabels);
    approve.confirm = QObject::tr("Approve this revision of {name}? Paths pinned to @approved read it from now on.").toStdString();
    actions.addBuiltIn(std::move(approve));
    actions.addBuiltIn(builtIn(
        "usdcc.move_label", QObject::tr("Move Label..."),
        [](const AssetPathContext& c) {
            const std::vector<usdcc::assets::Revision> revisions = c.revisions();
            const std::optional<usdcc::assets::Revision> now = c.revision();
            const auto moved = askLabelMove(c, revisions, now ? now->id : std::string());
            if (!moved) return;
            const int number = QString::fromStdString(moved->second).toInt();
            const QString label = QString::fromStdString(moved->first);
            callServer(c, "move_label", QJsonObject{{QStringLiteral("label"), label}, {QStringLiteral("revision"), number}},
                       QObject::tr("Move Label"), [label, number](const QJsonObject&) {
                           USDCC_LOG_TOAST(usdcc::core::LogLevel::Info, "usdcc.assets", "{} is on revision {}", label.toStdString(), number);
                       });
        },
        [](const AssetPathContext& c) -> std::optional<std::string> {
            if (std::optional<std::string> why = whyNotOnServer(c, "labels")) return why;
            return whyNoRevisions(c);
        },
        typedLabels));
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

// The Label entry `menu` has, made a submenu of the labels of the files' server.
void attachLabelMenu(QMenu* menu, const std::vector<AssetPathContext>& contexts, QWidget* dialogParent) {
    for (QAction* entry : menu->actions()) {
        if (entry->objectName() != QLatin1String("usdcc.label")) continue;
        auto* labels = new QMenu(menu);
        labels->setObjectName(QStringLiteral("usdcc.label.menu"));
        entry->setMenu(labels);
        fillLabelMenu(labels, contexts, {}, dialogParent);
        // Opened again: what the server has said since.
        QObject::connect(labels, &QMenu::aboutToShow, labels,
                         [labels, contexts, dialogParent]() { fillLabelMenu(labels, contexts, {}, dialogParent); });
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
    attachLabelMenu(menu, {context}, dialogParent);
    return added;
}

int addServerActions(QMenu* menu, const ServerActionContext& context) {
    const std::vector<const ServerAction*> actions = ServerActions::instance().applicable(context);
    const bool labels = offersManageLabels(context);
    if (actions.empty() && !labels) return 0;
    if (!menu->actions().isEmpty() && !menu->actions().back()->isSeparator()) menu->addSeparator();
    // The app's own, before the plugins': not in their registry.
    if (labels) {
        QAction* manage = menu->addAction(QObject::tr("Manage Labels..."));
        manage->setObjectName(QStringLiteral("usdcc.manage_labels"));
        QObject::connect(manage, &QAction::triggered, menu, [context]() { showManageLabels(context); });
    }
    for (const ServerAction* found : actions) {
        QMenu* parent = menu;
        const QStringList parts = QString::fromStdString(found->label).split(QLatin1Char('/'));
        for (int i = 0; i + 1 < parts.size(); ++i) {
            QMenu* sub = nullptr;
            for (QAction* existing : parent->actions()) {
                if (existing->menu() && existing->text() == parts[i]) sub = existing->menu();
            }
            parent = sub ? sub : parent->addMenu(parts[i]);
        }
        QAction* action = parent->addAction(parts.back());
        action->setObjectName(QString::fromStdString(found->id));
        const QString title = QString(parts.back()).remove(QStringLiteral("..."));
        // The context as the menu had it: the command runs once the menu has closed.
        QObject::connect(action, &QAction::triggered, menu, [id = found->id, title, context]() {
            reportFailure(title, runServerAction(id, context));
        });
    }
    return int(actions.size()) + (labels ? 1 : 0);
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
    attachLabelMenu(menu, {context}, dialogParent);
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
    // A submenu of revisions is one file's: none for several. Labels are a server's: for several
    // files of one, which then have one list.
    const std::string server = contexts.front().serverId();
    const bool oneServer = !server.empty() && std::all_of(contexts.begin(), contexts.end(), [&server](const AssetPathContext& c) {
        return c.serverId() == server;
    });
    const auto applicable = [contexts, oneServer]() {
        std::vector<ApplicableAssetPathAction> actions = AssetPathActions::instance().applicable(contexts);
        actions.erase(std::remove_if(actions.begin(), actions.end(),
                                     [oneServer](const ApplicableAssetPathAction& a) {
                                         return a.id == "usdcc.revision" || (a.id == "usdcc.label" && !oneServer);
                                     }),
                      actions.end());
        return actions;
    };
    const std::vector<ApplicableAssetPathAction> actions = applicable();
    watchAsking(menu, actions, applicable);
    const int added = addEntries(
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
    attachLabelMenu(menu, contexts, dialogParent);
    return added;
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

namespace {

// A file a label is put on or taken off: where, which revision of it, and what the question
// says of it.
struct LabelTarget {
    AssetPathContext context;
    LabelChange change;
    bool has = false;  // the revision has the label now
};

// A revision's id as a server's operation takes it: a number where it is one.
QJsonValue revisionValue(const std::string& id) {
    bool number = false;
    const int value = QString::fromStdString(id).toInt(&number);
    return number ? QJsonValue(value) : QJsonValue(QString::fromStdString(id));
}

// The first of `ids` in the order of `revisions` (newest first): what a pin to a label reads.
std::string newestOf(const std::vector<usdcc::assets::Revision>& revisions, const std::set<std::string>& ids) {
    for (const usdcc::assets::Revision& revision : revisions) {
        if (ids.count(revision.id)) return revision.id;
    }
    return {};
}

// What putting `kind` on the revision of `context`'s file (`put`), or taking it off, changes.
// Throws as AssetPathContext::revisions() does, and when the file has no such revision.
LabelTarget labelTarget(const AssetPathContext& context, const std::string& revision, const usdcc::assets::LabelKind& kind) {
    const std::vector<usdcc::assets::Revision> revisions = context.revisions();
    const usdcc::assets::Revision* at = usdcc::assets::revisionFor(revisions, revision.empty() ? context.pin().value_or("") : revision);
    if (!at) throw std::runtime_error(QObject::tr("Nothing is published yet").toStdString());
    LabelTarget target{context, {}, false};
    // Its name without the pin: the label is the file's, whatever this path reads.
    const auto versioning = context.versioning();
    target.change.name = versioning ? versioning->parse(context.name()).base : context.name();
    target.change.revision = at->id;
    std::set<std::string> holders;
    for (const usdcc::assets::Revision& each : revisions) {
        if (std::find(each.labels.begin(), each.labels.end(), kind.name) != each.labels.end()) holders.insert(each.id);
    }
    target.has = holders.count(at->id) > 0;
    target.change.before = newestOf(revisions, holders);
    if (target.has) {
        holders.erase(at->id);
    } else {
        if (kind.unique) {
            target.change.movedFrom = target.change.before;
            holders.clear();
        }
        holders.insert(at->id);
    }
    target.change.after = newestOf(revisions, holders);
    return target;
}

// Puts `label` on the revisions of `targets` (`put`), or takes it off them, on a worker, one call
// a file: not all or nothing. One toast says what came of it, and one for each file refused.
void changeLabel(const std::vector<LabelTarget>& targets, const std::string& label, bool put) {
    struct Outcome {
        int done = 0;
        std::vector<std::string> failed;  // "name: why"
    };
    usdcc::core::runOnWorker(
        QCoreApplication::instance(), {.category = "usdcc.assets", .what = "Label"},
        [targets, label, put]() {
            Outcome outcome;
            for (const LabelTarget& target : targets) {
                const QJsonObject with{{QStringLiteral("label"), QString::fromStdString(label)},
                                       {QStringLiteral("revision"), revisionValue(target.change.revision)}};
                usdcc::assets::Cancel cancel;
                const usdcc::assets::Result<std::string> answer = target.context.call(
                    put ? "put_label" : "remove_label", QJsonDocument(with).toJson(QJsonDocument::Compact).toStdString(), cancel);
                if (answer.ok()) {
                    ++outcome.done;
                } else {
                    outcome.failed.push_back(target.change.name + ": " +
                                             (answer.message.empty() ? std::string(usdcc::assets::statusName(answer.status))
                                                                     : answer.message));
                }
            }
            return outcome;
        },
        [targets, label, put](std::optional<Outcome> outcome) {
            if (!outcome) return;  // threw: logged
            for (const LabelTarget& target : targets) target.context.forget();
            for (const std::string& failure : outcome->failed) {
                USDCC_LOG_TOAST(usdcc::core::LogLevel::Error, "usdcc.assets", "Label failed: {}", failure);
            }
            if (targets.size() == 1) {
                if (outcome->done == 1) {
                    USDCC_LOG_TOAST(usdcc::core::LogLevel::Info, "usdcc.assets", "{} is {} revision {} of {}", label, put ? "on" : "off",
                                    targets.front().change.revision, targets.front().change.name);
                }
            } else {
                USDCC_LOG_TOAST(usdcc::core::LogLevel::Info, "usdcc.assets", "{} is {} {} of {} files", label, put ? "on" : "off",
                                outcome->done, targets.size());
            }
        });
}

}  // namespace

QString labelQuestion(const std::string& label, bool put, const std::vector<LabelChange>& files) {
    const QString name = QString::fromStdString(label);
    if (files.empty()) return {};
    if (files.size() == 1) {
        const LabelChange& file = files.front();
        const QString revision = QString::fromStdString(file.revision), of = QString::fromStdString(file.name);
        const QString after = QString::fromStdString(file.after);
        if (put) {
            QString what;
            if (!file.movedFrom.empty()) {
                what = QObject::tr("%1 moves from revision %2 to %3 of %4.").arg(name, QString::fromStdString(file.movedFrom), revision, of);
            } else if (file.before.empty()) {
                what = QObject::tr("%1 goes on revision %2 of %3.").arg(name, revision, of);
            } else {
                what = QObject::tr("%1 goes on revision %2 of %3 too.").arg(name, revision, of);
            }
            const QString reads = file.after == file.before ? QObject::tr("Paths pinned to @%1 still read %2.").arg(name, after)
                                                            : QObject::tr("Paths pinned to @%1 read %2 from now on.").arg(name, after);
            return what + QLatin1Char(' ') + reads;
        }
        const QString what = QObject::tr("%1 comes off revision %2 of %3.").arg(name, revision, of);
        QString reads;
        if (file.after.empty()) {
            reads = QObject::tr("Paths pinned to @%1 will stop reading.").arg(name);
        } else if (file.after == file.before) {
            reads = QObject::tr("Paths pinned to @%1 still read revision %2.").arg(name, after);
        } else {
            reads = QObject::tr("Paths pinned to @%1 will read revision %2 instead.").arg(name, after);
        }
        return what + QLatin1Char(' ') + reads;
    }
    const int count = int(files.size());
    if (put) {
        const int moved = int(std::count_if(files.begin(), files.end(), [](const LabelChange& file) { return !file.movedFrom.empty(); }));
        QString text = QObject::tr("%1 goes on the revisions of %2 files.").arg(name).arg(count);
        if (moved > 0) text += QLatin1Char(' ') + QObject::tr("On %1 of them it moves from another revision.").arg(moved);
        return text + QLatin1Char(' ') + QObject::tr("Paths pinned to @%1 read what it's on from now on.").arg(name);
    }
    const int stopped = int(std::count_if(files.begin(), files.end(), [](const LabelChange& file) { return file.after.empty(); }));
    const int older = int(std::count_if(files.begin(), files.end(), [](const LabelChange& file) {
        return !file.after.empty() && file.after != file.before;
    }));
    QString text = QObject::tr("%1 comes off the revisions of %2 files.").arg(name).arg(count);
    if (stopped > 0) text += QLatin1Char(' ') + QObject::tr("Paths pinned to @%1 will stop reading on %2 of them.").arg(name).arg(stopped);
    if (older > 0) text += QLatin1Char(' ') + QObject::tr("On %1 they will read an older revision instead.").arg(older);
    return text;
}

void fillLabelMenu(QMenu* menu, const std::vector<AssetPathContext>& contexts, const std::string& revision, QWidget* dialogParent) {
    if (!menu || contexts.empty()) return;
    menu->clear();
    menu->setToolTipsVisible(true);
    // The server's list, then for each file what each label of it would change.
    std::vector<usdcc::assets::LabelKind> kinds;
    std::vector<std::vector<LabelTarget>> targets;  // by label, then by file
    QString problem;
    // Filled again as servers answer, until the menu closes; one watcher however often.
    const auto watch = [menu, contexts, revision, dialogParent]() {
        const QString watching = QStringLiteral("usdcc.label.watcher");
        if (menu->findChild<QObject*>(watching, Qt::FindDirectChildrenOnly)) return;
        auto* watcher = new QObject(menu);
        watcher->setObjectName(watching);
        QObject::connect(&AssetAnswers::instance(), &AssetAnswers::changed, watcher,
                         [menu, contexts, revision, dialogParent]() { fillLabelMenu(menu, contexts, revision, dialogParent); });
        QObject::connect(menu, &QMenu::aboutToHide, watcher, [watcher]() {
            watcher->setObjectName(QString());  // not found if it opens again meanwhile
            watcher->deleteLater();
        });
    };
    try {
        kinds = contexts.front().labelKinds();
        // Labels typed before the server had a list, where a revision has one: taken off as any.
        for (const AssetPathContext& context : contexts) {
            for (const usdcc::assets::Revision& each : context.revisions()) {
                for (const std::string& name : each.labels) {
                    const bool listed = std::any_of(kinds.begin(), kinds.end(), [&name](const usdcc::assets::LabelKind& kind) { return kind.name == name; });
                    if (!listed) kinds.push_back(usdcc::assets::LabelKind{name, {}, false, "labels", {}, true});
                }
            }
        }
        for (const usdcc::assets::LabelKind& kind : kinds) {
            std::vector<LabelTarget> of;
            for (const AssetPathContext& context : contexts) {
                try {
                    of.push_back(labelTarget(context, revision, kind));
                } catch (const AskingServer&) {
                    throw;
                } catch (const std::exception& error) {
                    // Of several, which one it is.
                    if (contexts.size() == 1) throw;
                    throw std::runtime_error(context.name() + ": " + error.what());
                }
            }
            targets.push_back(std::move(of));
        }
    } catch (const AskingServer&) {
        problem = QObject::tr("Loading…");
        watch();
    } catch (const std::exception& error) {
        problem = QString::fromStdString(error.what());
    }
    if (!problem.isEmpty()) {
        menu->addAction(problem)->setEnabled(false);
        return;
    }
    for (std::size_t i = 0; i < kinds.size(); ++i) {
        const usdcc::assets::LabelKind& kind = kinds[i];
        const std::vector<LabelTarget>& of = targets[i];
        const bool any = std::any_of(of.begin(), of.end(), [](const LabelTarget& target) { return target.has; });
        const bool all = std::all_of(of.begin(), of.end(), [](const LabelTarget& target) { return target.has; });
        // A retired one is there to be seen and taken off, where a revision has it.
        if (kind.retired && !any) continue;
        QAction* action = menu->addAction(QString::fromStdString(kind.name));
        action->setObjectName(QStringLiteral("usdcc.label.") + QString::fromStdString(kind.name));
        action->setCheckable(true);
        action->setChecked(all);
        action->setToolTip(QString::fromStdString(kind.description));
        QString why;
        try {
            if (!contexts.front().can(kind.needs)) {
                why = QObject::tr("You need the right '%1' in this library").arg(QString::fromStdString(kind.needs));
            }
        } catch (const AskingServer& asking) {
            why = QString::fromUtf8(asking.what());
            watch();
        }
        if (!why.isEmpty()) {
            action->setEnabled(false);
            action->setToolTip(why);
            continue;
        }
        // Checked: off every file's revision. Else: on those that haven't it, but a retired one,
        // which isn't put on any more, off those that have it.
        const bool put = !all && !kind.retired;
        if (kind.retired) action->setToolTip(QObject::tr("Retired: it isn't put on any more, only taken off"));
        std::vector<LabelTarget> changed;
        for (const LabelTarget& target : of) {
            if (target.has != put) changed.push_back(target);
        }
        QObject::connect(action, &QAction::triggered, menu, [changed, name = kind.name, put, dialogParent]() {
            std::vector<LabelChange> changes;
            for (const LabelTarget& target : changed) changes.push_back(target.change);
            QWidget* parent = dialogParent ? dialogParent : QApplication::activeWindow();
            if (QMessageBox::question(parent, QObject::tr("Label"), labelQuestion(name, put, changes)) != QMessageBox::Yes) return;
            changeLabel(changed, name, put);
        });
    }
    if (menu->isEmpty()) menu->addAction(QObject::tr("The server has no labels"))->setEnabled(false);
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
