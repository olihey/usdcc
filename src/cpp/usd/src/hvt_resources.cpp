#include "usdcc/usd/hvt_resources.h"

#include "usdcc/ui/settings.h"

#include <hvt/tasks/resources.h>

#include <QDir>
#include <QFileInfo>

namespace usdcc::usd {

QString hvtResourceFolder() {
    // Deployed, bin/usdcc.exe has resources/ next to it.
    const QString deployed = QDir(usdcc::ui::installFolder()).absoluteFilePath(QStringLiteral("resources/hvt"));
    if (QFileInfo(deployed).isDir()) return QDir::cleanPath(deployed);
#ifdef USDCC_HVT_RESOURCES_DIR
    const QString source = QStringLiteral(USDCC_HVT_RESOURCES_DIR);
    if (QFileInfo(source).isDir()) return QDir::cleanPath(source);
#endif
    return {};
}

bool useHvtResources() {
    const QString folder = hvtResourceFolder();
    if (folder.isEmpty()) return false;
    hvt::SetResourceDirectory(std::filesystem::path(folder.toStdWString()));
    return true;
}

}  // namespace usdcc::usd
