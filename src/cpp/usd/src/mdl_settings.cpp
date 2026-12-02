#include "usdcc/usd/mdl_settings.h"

#include "usdcc/core/worker.h"
#include "usdcc/core/log.h"
#include "usdcc/core/settings.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/mdl_catalog.h"
#include "usdcc/usd/shader_node_catalog.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QString>

#include <algorithm>
#include <map>
#include <memory>

namespace usdcc::usd {

namespace {
// Only the newest change's parse is registered.
core::Latest& parses() {
    static core::Latest latest;
    return latest;
}
bool g_defined = false;
// What plugins added, by source.
std::map<std::string, std::vector<std::string>>& pluginFolders() {
    static std::map<std::string, std::vector<std::string>> folders;
    return folders;
}

void applyMdlSettings() {
    MdlCatalog& catalog = MdlCatalog::instance();
    catalog.setSearchPaths(mdlSearchFolders());
    const QString cache = usdcc::ui::userCacheFolder();
    if (!cache.isEmpty()) catalog.setCacheFolder(QDir(cache).absoluteFilePath(QStringLiteral("mdl")).toStdString());
    if (catalog.searchPaths().empty()) return;
    const core::Latest::Ticket ticket = parses().next();
    QCoreApplication* app = QCoreApplication::instance();
    if (!app) {
        catalog.registerAll();
        return;
    }
    // It reads every module in the search paths, any of which may be anything.
    core::runOnWorker(
        app, {.category = "usdcc.usd", .what = "Reading the MDL modules", .ticket = ticket},
        [] { return MdlCatalog::instance().prepare(); },
        [](std::optional<std::vector<std::string>> prepared) {
            const std::vector<std::string> files = prepared.value_or(std::vector<std::string>());
            const int added = MdlCatalog::instance().registerPrepared(files);
            USDCC_LOG_INFO("usdcc.usd", "{} MDL shader nodes for the Material Editor from {} modules", added, files.size());
            if (added > 0) ShaderNodeCatalog::instance().notifyChanged();
        });
}
}  // namespace

std::vector<std::string> mdlSearchFolders() {
    std::vector<std::string> folders;
    auto& settings = core::Settings::instance();
    if (settings.contains(kMdlSearchPathsKey)) {
        for (const QString& folder : QString::fromStdString(settings.get<std::string>(kMdlSearchPathsKey)).split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
            if (!folder.trimmed().isEmpty()) folders.push_back(folder.trimmed().toStdString());
        }
    }
    for (std::string& folder : mdlEnvironmentSearchPaths()) folders.push_back(std::move(folder));
    for (const auto& [source, added] : pluginFolders()) {
        for (const std::string& folder : added) {
            if (std::find(folders.begin(), folders.end(), folder) == folders.end()) folders.push_back(folder);
        }
    }
    return folders;
}

void addMdlSearchFolders(const std::string& source, const std::vector<std::string>& folders) {
    std::vector<std::string> existing;
    for (const std::string& folder : folders) {
        if (QFileInfo(QString::fromStdString(folder)).isDir()) existing.push_back(QDir::cleanPath(QString::fromStdString(folder)).toStdString());
    }
    auto& all = pluginFolders();
    const auto found = all.find(source);
    if (found != all.end() && found->second == existing) return;
    if (existing.empty()) {
        if (found == all.end()) return;
        all.erase(found);
    } else {
        all[source] = std::move(existing);
    }
    if (g_defined) applyMdlSettings();
}

void defineMdlSettings() {
    auto& settings = core::Settings::instance();
    std::vector<core::SettingDefinition::FixedFolder> environment;
    for (const std::string& folder : mdlEnvironmentSearchPaths()) {
        environment.push_back({.label = "MDL_USER_PATH or MDL_SYSTEM_PATH", .folder = folder, .after = true});
    }
    settings.define({
        .key = kMdlSearchPathsKey,
        .category = "Materials",
        .group = "MDL",
        .label = "MDL search folders",
        .description = "Folders of .mdl modules, as an MDL renderer's search paths: ::OmniSurface::OmniImage is "
                       "OmniSurface/OmniImage.mdl in the first that has it. The Material Editor offers their "
                       "materials and functions, and reads what an MDL shader names from them.",
        .type = core::SettingType::FolderList,
        .defaultValue = std::string(),
        .fixedFolders = std::move(environment),
    });
    static core::Signal<const std::string&>::Connection connection = settings.changed.connect([](const std::string& key) {
        if (key == kMdlSearchPathsKey) applyMdlSettings();
    });
    g_defined = true;
    applyMdlSettings();
}

}  // namespace usdcc::usd
