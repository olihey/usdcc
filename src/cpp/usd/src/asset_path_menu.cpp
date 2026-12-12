#include "usdcc/usd/asset_path_menu.h"

#include "usdcc/core/log.h"
#include "usdcc/ui/file_manager.h"
#include "usdcc/usd/asset_settings.h"
#include "usdcc/usd/preview_stage.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/prim_tree_dialog.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usda_preview_dialog.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QStringList>

#include <memory>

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
    actions.addBuiltIn(builtIn("usdcc.copy_path", QObject::tr("Copy Path"), [](const AssetPathContext& c) {
        QApplication::clipboard()->setText(QString::fromStdString(c.assetPath));
    }));
    actions.addBuiltIn(builtIn(
        "usdcc.copy_resolved_path", QObject::tr("Copy Resolved Path"),
        [](const AssetPathContext& c) { QApplication::clipboard()->setText(displayPath(fileOf(c))); }, {},
        [](const AssetPathContext& c) { return !c.resolvedPath.empty() && c.resolvedPath != c.assetPath; }));
}

void bindAssetPathUndo(AssetPathContext& context, UndoManager& undo, const StageRefPtr& stage) {
    context.rewriter = [undo = &undo, weak = std::weak_ptr<Stage>(stage), sites = context.sites](
                           const std::string& what, const std::function<std::string(const std::string&)>& rewrite) {
        AssetPathRewrite result;
        const StageRefPtr stage = weak.lock();
        if (!stage) return result;
        undo->applyAcrossLayers(stage, siteLayers(sites), QString::fromStdString(what), [&]() {
            result = rewriteAssetPaths(stage->usdStage(), sites, rewrite);
            return result.changed > 0;  // nothing written: no step
        });
        return result;
    };
}

int addAssetPathActions(QMenu* menu, const AssetPathContext& context, QWidget* dialogParent) {
    if (!menu) return 0;
    ensureBuiltInAssetPathActions();
    const std::vector<ApplicableAssetPathAction> actions = AssetPathActions::instance().applicable(context);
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
        QObject::connect(action, &QAction::triggered, menu, [id, title, context, dialogParent]() {
            // Found again: the menu may outlive a plugin's command.
            const AssetPathAction* command = AssetPathActions::instance().find(id);
            if (!command) return;
            const std::string question = confirmationText(*command, context);
            if (!question.empty() &&
                QMessageBox::question(dialogParent, title, QString::fromStdString(question)) != QMessageBox::Yes) {
                return;
            }
            if (const std::optional<std::string> error = runAssetPathAction(id, context)) {
                USDCC_LOG_TOAST(usdcc::core::LogLevel::Error, "usdcc.assets", "{} failed: {}", title.toStdString(), *error);
            }
        });
    }
    menu->setToolTipsVisible(true);
    return int(actions.size());
}

}  // namespace usdcc::usd
