#include "usdcc/ui/settings.h"

#include "usdcc/core/install_paths.h"
#include "usdcc/core/qt_text.h"

#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>

namespace usdcc::ui {

namespace {

QString userFolder(QStandardPaths::StandardLocation location) {
    QString folder = QStandardPaths::writableLocation(location);
#ifdef _WIN32
    // Both locations are %LOCALAPPDATA%\<application name> on Windows.
    folder += QStringLiteral("_config");
#endif
    return folder;
}

}  // namespace

QSettings appSettings() {
    const QString configDir = userConfigFolder();
    QDir().mkpath(configDir);
    return QSettings(configDir + "/usdcc.ini", QSettings::IniFormat);
}

QString userConfigFolder() { return userFolder(QStandardPaths::AppConfigLocation); }

QString userDataFolder() { return userFolder(QStandardPaths::AppLocalDataLocation); }

QString userDataFolder(const QString& applicationName) {
    // AppLocalDataLocation without the application's name, as usdcc sets no organization.
    QString folder = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QLatin1Char('/') + applicationName;
#ifdef _WIN32
    folder += QStringLiteral("_config");
#endif
    return folder;
}

QString userCacheFolder() {
#ifdef _WIN32
    return userDataFolder() + QStringLiteral("/cache");
#else
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
#endif
}

namespace {

std::filesystem::path programFolder() {
    return usdcc::core::toPath(QCoreApplication::applicationDirPath());
}

using usdcc::core::toQString;

}  // namespace

QString installFolder() { return QDir::cleanPath(toQString(usdcc::core::installRoot(programFolder()))); }

QString programDataFolder() { return QDir::cleanPath(toQString(usdcc::core::programDataDir(programFolder()))); }

}  // namespace usdcc::ui
