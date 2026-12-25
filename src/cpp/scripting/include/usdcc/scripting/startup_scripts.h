#pragma once

#include <filesystem>
#include <vector>

namespace usdcc::scripting {

class PythonRuntime;

// The user's scripts folder, scripts in ui::userDataFolder()
// (%LOCALAPPDATA%/usdcc_config/scripts on Windows; docs/done/SCRIPTING.md §6). Its startup/
// subfolder holds the startup scripts. Needs the Qt application object.
std::filesystem::path userScriptsFolder();

struct StartupScriptsResult {
    int ran = 0;
    int failed = 0;
};

// Puts `scriptsFolder` on sys.path, for modules the scripts share, and, if
// `runStartup`, runs every *.py in its startup/ subfolder: in name order
// (ignoring case), each in a fresh namespace. A script that raises is logged
// and the rest still run. They get no undo step of their own; a script that
// edits a stage uses usdcc.usd.edit(). Creates startup/ if it's missing, so
// the user finds where scripts go. Main thread only.
StartupScriptsResult runStartupScripts(PythonRuntime& runtime, const std::filesystem::path& scriptsFolder,
                                       bool runStartup = true);

// A studio config's startup scripts (docs/done/STUDIO_CONFIG.md §7): every *.py directly in each
// of `folders`, in name order, the folders in the order given; before the user's. Each
// folder goes on sys.path, for modules its scripts share. A folder that isn't there (a share
// that's offline) is logged and skipped. Nothing is created. Main thread only.
StartupScriptsResult runStudioStartupScripts(PythonRuntime& runtime, const std::vector<std::filesystem::path>& folders,
                                             bool runStartup = true);

}  // namespace usdcc::scripting
