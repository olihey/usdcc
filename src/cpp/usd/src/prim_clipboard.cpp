#include "usdcc/usd/prim_clipboard.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/core/toast.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QAction>
#include <QKeyEvent>
#include <QMenu>
#include <QMimeData>

#include <algorithm>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd::prim_clipboard {

namespace {
USDCC_DECLARE_TR_FUNCTION("usdcc::usd::prim_clipboard")

using usdcc::core::qs;

// The USDA text on the clipboard: a snapshot's, or a USDA file someone copied as text.
QString clipboardText() {
    const QClipboard* clipboard = QGuiApplication::clipboard();
    const QMimeData* data = clipboard ? clipboard->mimeData() : nullptr;
    if (!data) return {};
    if (data->hasFormat(QString::fromLatin1(kMimeType))) return QString::fromUtf8(data->data(QString::fromLatin1(kMimeType)));
    const QString text = data->hasText() ? data->text() : QString();
    return text.trimmed().startsWith(QLatin1String("#usda")) ? text : QString();
}

// The prims of `paths` that are in the stage, without those under another of them.
std::vector<SdfPath> topmost(const StageRefPtr& stage, const std::vector<SdfPath>& paths) {
    std::vector<SdfPath> top;
    for (const SdfPath& path : paths) {
        if (path.IsAbsoluteRootPath() || !stage->usdStage()->GetPrimAtPath(path)) continue;
        const bool under =
            std::any_of(paths.begin(), paths.end(), [&path](const SdfPath& other) { return other != path && path.HasPrefix(other); });
        if (!under && std::find(top.begin(), top.end(), path) == top.end()) top.push_back(path);
    }
    return top;
}

void select(StageManager* stageManager, const StageRefPtr& stage, const std::vector<SdfPath>& paths) {
    if (stageManager && !paths.empty()) stageManager->setSelectedPaths(stage, paths);
}

}  // namespace

QString copy(const StageRefPtr& stage, const std::vector<SdfPath>& paths) {
    if (!stage) return tr("There's no stage to copy from");
    const prim_copy::Snapshot snapshot = prim_copy::copySnapshot(stage, paths);
    if (!snapshot.ok()) return snapshot.error;
    QClipboard* clipboard = QGuiApplication::clipboard();
    if (!clipboard) return tr("There's no clipboard");
    const QByteArray text = QByteArray::fromStdString(prim_copy::snapshotText(snapshot));
    auto* data = new QMimeData;
    data->setData(QString::fromLatin1(kMimeType), text);
    data->setText(QString::fromUtf8(text));
    clipboard->setMimeData(data);
    return {};
}

QString cut(UndoManager& undo, StageManager* stageManager, const StageRefPtr& stage, const std::vector<SdfPath>& paths,
            QWidget* dialogParent) {
    if (const QString why = copy(stage, paths); !why.isEmpty()) return why;
    deletePrimsAsking(undo, stageManager, stage, paths, dialogParent);
    return {};
}

bool canPaste() { return !clipboardText().isEmpty(); }

prim_actions::CreateTarget pasteTarget(const StageRefPtr& stage, const std::vector<SdfPath>& selection) {
    if (!stage) return {SdfPath(), tr("There's no stage to paste into")};
    if (selection.size() != 1) {
        const UsdPrim fallback = stage->usdStage()->GetDefaultPrim();
        if (fallback && prim_actions::whyNotCreateUnder(fallback).isEmpty()) return {fallback.GetPath(), QString()};
    }
    return prim_actions::createTarget(stage, selection.size() == 1 ? selection : std::vector<SdfPath>());
}

prim_copy::Copied paste(UndoManager& undo, const StageRefPtr& stage, const std::vector<SdfPath>& selection,
                        const prim_copy::Options& options) {
    prim_copy::Copied refused;
    const QString text = clipboardText();
    if (text.isEmpty()) {
        refused.error = tr("The clipboard holds no prims");
        return refused;
    }
    prim_copy::Snapshot snapshot = prim_copy::snapshotFromText(text.toStdString());
    // An unsaved stage's name means that stage only in the program it was copied in.
    const QClipboard* clipboard = QGuiApplication::clipboard();
    if (clipboard && !clipboard->ownsClipboard() && SdfLayer::IsAnonymousLayerIdentifier(snapshot.source)) snapshot.source.clear();
    const prim_actions::CreateTarget target = pasteTarget(stage, selection);
    if (!target.problem.isEmpty()) {
        refused.error = target.problem;
        return refused;
    }
    return prim_copy::copyPrims(undo, stage, snapshot, target.parent, options);
}

prim_copy::Copied duplicate(UndoManager& undo, StageManager* stageManager, const StageRefPtr& stage, const std::vector<SdfPath>& paths) {
    prim_copy::Copied all;
    if (!stage) {
        all.error = tr("There's no stage");
        return all;
    }
    const std::vector<SdfPath> top = topmost(stage, paths);
    if (top.empty()) {
        all.error = tr("Nothing is selected to duplicate");
        return all;
    }
    // Each beside itself: one copy for each parent, in the order the parents first come.
    std::vector<std::pair<SdfPath, std::vector<SdfPath>>> byParent;
    for (const SdfPath& path : top) {
        const SdfPath parent = path.GetParentPath();
        auto found = std::find_if(byParent.begin(), byParent.end(), [&parent](const auto& each) { return each.first == parent; });
        if (found == byParent.end()) {
            byParent.push_back({parent, {}});
            found = std::prev(byParent.end());
        }
        found->second.push_back(path);
    }
    prim_copy::Options options;
    // Under the same parent it stands where it stood with its own transform, untouched.
    options.place = prim_copy::Place::Local;
    options.fixUnits = false;
    const QString description = top.size() == 1 ? tr("Duplicate %1").arg(qs(top.front().GetName())) : tr("Duplicate %1 Prims").arg(top.size());
    options.description = description;

    const UndoManager::SelectionScope selection(undo, stage);
    undo.beginEdit(stage, description);
    for (const auto& [parent, prims] : byParent) {
        const prim_copy::Copied copied = prim_copy::copyPrims(undo, stage, prim_copy::copySnapshot(stage, prims), parent, options);
        if (!copied.ok()) {
            undo.cancelEdit(stage);
            prim_copy::Copied refused;
            refused.error = copied.error;
            return refused;
        }
        all.prims.insert(all.prims.end(), copied.prims.begin(), copied.prims.end());
        all.companions.insert(all.companions.end(), copied.companions.begin(), copied.companions.end());
        all.outside.insert(all.outside.end(), copied.outside.begin(), copied.outside.end());
        all.notes.insert(all.notes.end(), copied.notes.begin(), copied.notes.end());
    }
    undo.endEdit(stage);
    select(stageManager, stage, all.prims);
    return all;
}

QString whyNot(Command command, const StageRefPtr& stage, const std::vector<SdfPath>& selected) {
    if (!stage) return tr("No stage is open");
    if (command == Command::Paste) {
        if (!canPaste()) return tr("The clipboard holds no prims");
        return pasteTarget(stage, selected).problem;
    }
    const std::vector<SdfPath> top = topmost(stage, selected);
    if (top.empty()) return tr("No prim is selected");
    if (command == Command::Duplicate) {
        for (const SdfPath& path : top) {
            const QString why = prim_actions::whyNotCreateUnder(stage->usdStage()->GetPrimAtPath(path.GetParentPath()));
            if (!why.isEmpty()) return why;
        }
    }
    return {};
}

bool run(Command command, UndoManager& undo, StageManager* stageManager, const StageRefPtr& stage, QWidget* dialogParent) {
    if (!stage) return false;
    return run(command, undo, stageManager, stage, stageManager ? stageManager->selectedPaths(stage) : std::vector<SdfPath>(),
               dialogParent);
}

bool run(Command command, UndoManager& undo, StageManager* stageManager, const StageRefPtr& stage,
         const std::vector<SdfPath>& selected, QWidget* dialogParent) {
    if (!stage) return false;
    QString why;
    std::string title;
    switch (command) {
        case Command::Copy:
            title = "Can't copy";
            why = selected.empty() ? tr("No prim is selected") : copy(stage, selected);
            break;
        case Command::Cut:
            title = "Can't cut";
            why = selected.empty() ? tr("No prim is selected") : cut(undo, stageManager, stage, selected, dialogParent);
            break;
        case Command::Paste:
            title = "Can't paste";
            why = paste(undo, stage, selected).error;
            break;
        case Command::Duplicate:
            title = "Can't duplicate";
            why = duplicate(undo, stageManager, stage, selected).error;
            break;
    }
    if (why.isEmpty()) return true;
    const usdcc::core::ToastRequest toast{.kind = usdcc::core::ToastKind::Warning, .title = title};
    USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Warning, "usdcc.stage", toast, "{}", why.toStdString());
    return false;
}

QKeySequence shortcut(Command command) {
    switch (command) {
        case Command::Copy:
            return QKeySequence(QKeySequence::Copy);
        case Command::Cut:
            return QKeySequence(QKeySequence::Cut);
        case Command::Paste:
            return QKeySequence(QKeySequence::Paste);
        case Command::Duplicate:
            break;
    }
    return QKeySequence(Qt::CTRL | Qt::Key_D);
}

bool matches(const QKeyEvent& event, Command command) {
    switch (command) {
        case Command::Copy:
            return event.matches(QKeySequence::Copy);
        case Command::Cut:
            return event.matches(QKeySequence::Cut);
        case Command::Paste:
            return event.matches(QKeySequence::Paste);
        case Command::Duplicate:
            break;
    }
    return QKeySequence(event.keyCombination()) == shortcut(command);
}

void addMenuEntries(QMenu* menu, UndoManager* undo, StageManager* stageManager, std::function<StageRefPtr()> stage,
                    QWidget* dialogParent, Where where) {
    if (!menu || !undo || !stage) return;
    menu->setToolTipsVisible(true);
    struct Entry {
        Command command;
        QString label;
        const char* name;
    };
    const Entry entries[] = {
        {Command::Cut, tr("Cu&t"), "primCut"},
        {Command::Copy, tr("&Copy"), "primCopy"},
        {Command::Paste, tr("&Paste"), "primPaste"},
        {Command::Duplicate, tr("&Duplicate"), "primDuplicate"},
    };
    // What the entries act on: the stage's selection, or nothing on the empty space.
    const auto selection = [stageManager, where](const StageRefPtr& current) {
        const bool none = where == Where::EmptySpace || !stageManager || !current;
        return none ? std::vector<SdfPath>() : stageManager->selectedPaths(current);
    };
    std::vector<std::pair<Command, QAction*>> added;
    for (const Entry& entry : entries) {
        if (where == Where::EmptySpace && entry.command != Command::Paste) continue;
        QAction* action =
            menu->addAction(entry.label, menu, [command = entry.command, undo, stageManager, stage, selection, dialogParent]() {
                const StageRefPtr current = stage();
                run(command, *undo, stageManager, current, selection(current), dialogParent);
            });
        action->setObjectName(QString::fromLatin1(entry.name));
        bool showKey = true;
#ifdef Q_OS_MACOS
        showKey = where != Where::MenuBar;
#endif
        if (showKey) {
            action->setShortcut(shortcut(entry.command));
            // Shown, and the menu's alone: it never fires from a panel.
            action->setShortcutContext(Qt::WidgetShortcut);
            action->setShortcutVisibleInContextMenu(true);
        }
        added.emplace_back(entry.command, action);
    }
    const auto refresh = [added, stage, selection]() {
        const StageRefPtr current = stage();
        for (const auto& [command, action] : added) {
            const QString why = whyNot(command, current, selection(current));
            action->setEnabled(why.isEmpty());
            action->setToolTip(why);
        }
    };
    refresh();
    QObject::connect(menu, &QMenu::aboutToShow, menu, refresh);
}

}  // namespace usdcc::usd::prim_clipboard
