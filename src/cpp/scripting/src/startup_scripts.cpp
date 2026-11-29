#include "usdcc/scripting/startup_scripts.h"

#include "usdcc/core/log.h"
#include "usdcc/scripting/python_runtime.h"
#include "usdcc/ui/settings.h"

#include <QString>

#include <algorithm>
#include <vector>

namespace usdcc::scripting {

namespace {
std::string toUtf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

QString fileName(const std::filesystem::path& path) {
    return QString::fromStdU16String(path.filename().u16string());
}

// The *.py files directly in `folder`, in name order, ignoring case.
std::vector<std::filesystem::path> scriptsIn(const std::filesystem::path& folder) {
    std::vector<std::filesystem::path> scripts;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
        if (entry.is_regular_file(error) && entry.path().extension() == ".py") scripts.push_back(entry.path());
    }
    std::sort(scripts.begin(), scripts.end(), [](const auto& a, const auto& b) {
        return fileName(a).compare(fileName(b), Qt::CaseInsensitive) < 0;
    });
    return scripts;
}
}  // namespace

std::filesystem::path userScriptsFolder() {
    const QString folder = usdcc::ui::userDataFolder() + "/scripts";
    return std::filesystem::path(folder.toStdU16String());
}

StartupScriptsResult runStartupScripts(PythonRuntime& runtime, const std::filesystem::path& scriptsFolder,
                                       bool runStartup) {
    StartupScriptsResult result;
    if (!runtime.isAvailable()) return result;
    runtime.addToPath(scriptsFolder);

    const std::filesystem::path startupFolder = scriptsFolder / "startup";
    std::error_code error;
    std::filesystem::create_directories(startupFolder, error);
    if (!runStartup) {
        USDCC_LOG_INFO("usdcc.python", "Startup scripts skipped (--no-startup-scripts)");
        return result;
    }

    const std::vector<std::filesystem::path> scripts = scriptsIn(startupFolder);
    if (scripts.empty()) return result;

    USDCC_LOG_INFO("usdcc.python", "Running {} startup {} from {}", scripts.size(),
                   scripts.size() == 1 ? "script" : "scripts", toUtf8(startupFolder));
    for (const std::filesystem::path& script : scripts) {
        ++result.ran;
        if (!runtime.runFile(script)) ++result.failed;
    }
    if (result.ran == 1 && result.failed == 1) {
        USDCC_LOG_WARNING("usdcc.python", "The startup script stopped with an error");
    } else if (result.failed > 0) {
        USDCC_LOG_WARNING("usdcc.python", "{} of {} startup scripts stopped with an error", result.failed, result.ran);
    }
    return result;
}

StartupScriptsResult runStudioStartupScripts(PythonRuntime& runtime, const std::vector<std::filesystem::path>& folders,
                                             bool runStartup) {
    StartupScriptsResult result;
    if (!runtime.isAvailable() || folders.empty()) return result;
    if (!runStartup) {
        USDCC_LOG_INFO("usdcc.python", "The studio's startup scripts skipped (--no-startup-scripts)");
        return result;
    }
    for (const std::filesystem::path& folder : folders) {
        std::error_code error;
        if (!std::filesystem::is_directory(folder, error)) {
            USDCC_LOG_WARNING("usdcc.python", "The studio's startup scripts folder {} isn't there", toUtf8(folder));
            continue;
        }
        runtime.addToPath(folder);
        const std::vector<std::filesystem::path> scripts = scriptsIn(folder);
        if (scripts.empty()) continue;
        USDCC_LOG_INFO("usdcc.python", "Running the studio's {} startup {} from {}", scripts.size(),
                       scripts.size() == 1 ? "script" : "scripts", toUtf8(folder));
        for (const std::filesystem::path& script : scripts) {
            ++result.ran;
            if (!runtime.runFile(script)) ++result.failed;
        }
    }
    if (result.failed > 0) {
        USDCC_LOG_WARNING("usdcc.python", "{} of the studio's {} startup {} stopped with an error", result.failed, result.ran,
                          result.ran == 1 ? "script" : "scripts");
    }
    return result;
}

}  // namespace usdcc::scripting
