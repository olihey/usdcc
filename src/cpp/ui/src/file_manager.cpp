#include "usdcc/ui/file_manager.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QProcess>
#include <QUrl>

#if defined(_WIN32)
#include <objbase.h>
#include <shlobj.h>
#endif

namespace usdcc::ui {

namespace {

#if defined(_WIN32)
// Explorer on `native`'s folder with it picked, through the shell. Not
// "explorer.exe /select,<path>": QProcess quotes an argument with a space in it as a
// whole, which Explorer can't read (it opens Documents), and a comma in the path
// breaks it however it's quoted.
bool selectInExplorer(const QString& native) {
    // Qt has COM up on the UI thread; this is for a caller on another one.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool shown = false;
    PIDLIST_ABSOLUTE item = nullptr;
    if (SUCCEEDED(SHParseDisplayName(reinterpret_cast<const wchar_t*>(native.utf16()), nullptr, &item, 0, nullptr)) && item) {
        // No items given: `item` itself is picked, in its parent.
        shown = SUCCEEDED(SHOpenFolderAndSelectItems(item, 0, nullptr, 0));
        CoTaskMemFree(item);
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return shown;
}
#endif

bool openFolder(const QString& folder) { return QDesktopServices::openUrl(QUrl::fromLocalFile(folder)); }

}  // namespace

QString fileManagerName() {
#if defined(_WIN32)
    return QObject::tr("Explorer");
#elif defined(__APPLE__)
    return QObject::tr("Finder");
#else
    return QObject::tr("File Manager");
#endif
}

QString showInFileManagerText() {
#if defined(_WIN32)
    return QObject::tr("Show in Explorer");
#elif defined(__APPLE__)
    return QObject::tr("Show in Finder");
#else
    return QObject::tr("Show in File Manager");
#endif
}

bool showInFileManager(const QString& path) {
    if (path.isEmpty()) return false;
    QFileInfo info(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    if (!info.exists()) {
        // Gone: the nearest folder that's left, opened.
        QString folder = info.absolutePath();
        while (!QFileInfo(folder).isDir()) {
            const QString up = QFileInfo(folder).absolutePath();
            if (up == folder) return false;
            folder = up;
        }
        return openFolder(folder);
    }
    const QString absolute = info.absoluteFilePath();
#if defined(_WIN32)
    if (selectInExplorer(QDir::toNativeSeparators(absolute))) return true;
#elif defined(__APPLE__)
    if (QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-R"), absolute})) return true;
#endif
    return openFolder(info.isRoot() ? absolute : info.absolutePath());
}

}  // namespace usdcc::ui
