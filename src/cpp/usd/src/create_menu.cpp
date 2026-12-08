#include "usdcc/usd/create_menu.h"

#include "usdcc/core/qt_text.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/prim_creation_catalog.h"
#include "usdcc/usd/prim_icons.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/base/tf/token.h>

#include <QAction>
#include <QCoreApplication>
#include <QFontMetrics>
#include <QStringList>
#include <QTextDocument>

#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd {

namespace {

using usdcc::core::qs;

QIcon typeIcon(const std::string& type) { return prim_icons::icon(prim_icons::iconNameForType(PXR_NS::TfToken(type))); }

// The schema's first paragraph, wrapped: a schema's documentation can be long.
QString firstParagraph(const std::string& documentation) {
    return Qt::convertFromPlainText(qs(documentation).trimmed().section(QStringLiteral("\n\n"), 0, 0));
}

// The room a prim's path has in the first line, in characters of the menu's font. Not in scaled
// pixels: UiScaleController::instance() makes a controller where there's none, which a menu
// shouldn't do, and the font already follows the scale.
constexpr int kMaxPathCharacters = 40;

// `path` as the first line shows it. The menu is as wide as its longest entry, so a path deep in
// the hierarchy would make every entry that wide: one with no room keeps its first name and as
// many of its last as fit, "/World/…/Chairs/Chair_03".
QString cappedPath(const QString& path, const QFontMetrics& metrics) {
    const int room = metrics.horizontalAdvance(QString(kMaxPathCharacters, QLatin1Char('n')));
    if (metrics.horizontalAdvance(path) <= room) return path;
    const QStringList names = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QString shortest = path;
    for (qsizetype kept = names.size() - 2; kept >= 1; --kept) {
        shortest = QStringLiteral("/%1/…/%2").arg(names.front(), names.mid(names.size() - kept).join(QLatin1Char('/')));
        if (metrics.horizontalAdvance(shortest) <= room) return shortest;
    }
    return metrics.elidedText(shortest, Qt::ElideMiddle, room);  // the names themselves are too long
}

USDCC_DECLARE_TR_FUNCTION("usdcc::usd::PrimCreateMenu")

}  // namespace

void addCreateEntries(QMenu* menu, StageManager* stageManager, const StageRefPtr& stage, UndoManager* undo,
                      const prim_actions::CreateTarget& target) {
    const bool usable = target.problem.isEmpty();
    if (stage) {  // with no stage there's no "where" to say
        const QString full = qs(target.parent.GetString());
        const QString capped = cappedPath(full, menu->fontMetrics());
        // The line, naming the parent as `path`.
        const auto whereWith = [&](const QString& path) {
            if (!usable) {
                // whyNotCreateUnder() names the parent by its whole path.
                return path == full ? target.problem : QString(target.problem).replace(full, path);
            }
            const QString where = target.parent.IsAbsoluteRootPath() ? tr("At the root of the stage") : tr("In %1").arg(path);
            const std::optional<VariantEdit>& edit = stage->variantEdit();
            return edit ? tr("%1, in %2=%3").arg(where, qs(edit->set), qs(edit->variant)) : where;
        };
        QAction* where = menu->addAction(whereWith(capped));
        where->setToolTip(whereWith(full));  // the whole path, where the line has it shortened
        where->setEnabled(false);
        menu->addSeparator();
    }

    const PXR_NS::SdfPath parent = target.parent;
    // The entries hold the stage weakly: the Create menu is built before it is first shown, and
    // a closed stage mustn't stay in memory (with its layers, and edits Close Stage discarded)
    // until it is shown again. One that has gone since does nothing.
    const std::weak_ptr<Stage> weakStage = stage;
    auto addEntry = [=](QMenu* into, const QString& label, const std::string& type, const QString& toolTip) {
        QAction* action = into->addAction(typeIcon(type), label, menu, [=]() {
            const StageRefPtr alive = weakStage.lock();
            if (!alive) return;
            const UndoManager::SelectionScope selection(*undo, alive);  // selecting it is part of the step
            const PXR_NS::SdfPath path = prim_actions::createPrim(*undo, alive, parent, type);
            if (!path.IsEmpty() && stageManager) stageManager->setSelectedPaths(alive, {path});
        });
        action->setToolTip(toolTip);
        action->setEnabled(usable);
    };
    addEntry(menu, tr("Prim (no type)"), std::string(),
             tr("A prim with no type of its own, which takes the type of what it references or has as a payload."));

    bool separated = false;
    for (const PrimCreationCatalog::Category& category : PrimCreationCatalog::instance().categories()) {
        const bool topLevel = category.name == PrimCreationCatalog::kTopLevel;
        if (!topLevel && !separated) {
            menu->addSeparator();
            separated = true;
        }
        QMenu* into = menu;
        if (!topLevel) {
            into = menu->addMenu(typeIcon(category.groups.front().front().type), qs(category.name));
            into->setToolTipsVisible(true);
        }
        for (std::size_t group = 0; group < category.groups.size(); ++group) {
            if (group > 0) into->addSeparator();
            for (const PrimCreationCatalog::Item& item : category.groups[group]) {
                addEntry(into, qs(item.label), item.type, firstParagraph(item.documentation));
            }
        }
    }
}

PrimCreateMenu::PrimCreateMenu(StageManager* stageManager, std::shared_ptr<UndoManager> undo, QWidget* parent)
    : QMenu(QCoreApplication::translate("usdcc::usd::PrimCreateMenu", "&Create"), parent),
      m_stageManager(stageManager),
      m_undo(std::move(undo)) {
    setToolTipsVisible(true);
    connect(this, &QMenu::aboutToShow, this, &PrimCreateMenu::rebuild);
    rebuild();  // not only then: macOS leaves an empty menu out of its menu bar
}

void PrimCreateMenu::rebuild() {
    // clear() deletes only the actions; the submenus addMenu() made are this
    // menu's children and would pile up.
    for (QMenu* submenu : findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly)) submenu->deleteLater();
    clear();
    const StageRefPtr stage = m_stageManager->currentStage();
    prim_actions::CreateTarget target;
    if (stage) {
        target = prim_actions::createTarget(stage, m_stageManager->selectedPaths(stage));
    } else {
        target.problem = tr("No stage is open");  // what can be made is still listed, disabled
    }
    addCreateEntries(this, m_stageManager, stage, m_undo.get(), target);
}

}  // namespace usdcc::usd
