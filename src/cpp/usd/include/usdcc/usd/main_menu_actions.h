#pragma once

#include <QString>

#include <functional>
#include <string>
#include <vector>

class QAction;

namespace usdcc::ui {
class MainWindow;
}

namespace usdcc::usd {

class StageManager;
class UndoManager;

// Runs `run` as one undo step, however many stages it edits, named `label`
// (docs/done/PLUGINS.md §3.7). `run` returns whether it worked; if not, the step says
// it failed. Inside a global edit it belongs to that edit's step. Either manager
// may be null, and then it just runs.
void runAsOneUndoStep(UndoManager* undo, StageManager* stages, const std::string& label,
                      const std::function<bool()>& run);

// Adds an entry to the main menu. `path` is "Menu/Action" or "Menu/Submenu/Action";
// menus that don't exist yet are made, new top-level ones after Create. Adding a
// path again replaces its callback. False, with nothing added, for a path with no menu.
bool addMainMenuAction(usdcc::ui::MainWindow& window, const QString& path, std::function<void()> callback,
                       const QString& shortcut = {}, const QString& tip = {});
// False if there's no such entry.
bool removeMainMenuAction(usdcc::ui::MainWindow& window, const QString& path);

// An entry of the main menu that can be triggered.
struct MainMenuEntry {
    QString path;  // "File/Save Stage"
    QAction* action = nullptr;
};
// What the main menu has at this moment, from top to bottom. The menus that are filled as they
// open are filled first, unless the user has one open: the entries are those the user would see.
// An `action` is good until the event loop turns.
std::vector<MainMenuEntry> mainMenuEntries(usdcc::ui::MainWindow& window);

}  // namespace usdcc::usd
