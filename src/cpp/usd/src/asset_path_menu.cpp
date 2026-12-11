#include "usdcc/usd/asset_path_menu.h"

#include "usdcc/core/log.h"
#include "usdcc/usd/undo_manager.h"

#include <QAction>
#include <QMenu>
#include <QMessageBox>
#include <QStringList>

#include <memory>

namespace usdcc::usd {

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
    const std::vector<ApplicableAssetPathAction> actions = AssetPathActions::instance().applicable(context);
    if (actions.empty()) return 0;
    if (!menu->actions().isEmpty()) menu->addSeparator();
    for (const ApplicableAssetPathAction& found : actions) {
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
