#include "usdcc/scripting/user_dialog.h"

#include <QApplication>
#include <QWidget>

namespace usdcc::scripting {

QString openDialogText() {
    if (const QWidget* modal = QApplication::activeModalWidget()) {
        const QString title = modal->windowTitle();
        return title.isEmpty() ? QStringLiteral("usdcc is showing a dialog.") : QStringLiteral("usdcc is showing a dialog: %1").arg(title);
    }
    if (QApplication::activePopupWidget()) return QStringLiteral("A menu is open in usdcc.");
    return {};
}

}  // namespace usdcc::scripting
