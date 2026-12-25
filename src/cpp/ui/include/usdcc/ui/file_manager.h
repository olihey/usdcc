#pragma once

#include "usdcc/core/export.h"

#include <QString>

namespace usdcc::ui {

// What the file manager is called here: "Explorer" on Windows, "Finder" on macOS,
// "File Manager" elsewhere. For a menu entry of its own: tr("Open in %1").
USDCC_UI_API QString fileManagerName();

// The menu entry that calls showInFileManager(): "Show in Explorer", "Show in Finder",
// "Show in File Manager". Every such entry in the app has this text.
USDCC_UI_API QString showInFileManagerText();

// Opens the file manager on the folder that holds `path`, with `path` (a file or a
// folder) picked. Where the file manager can't pick (Linux), the folder just opens.
// A path that's gone opens the nearest folder that's still there. False when nothing
// could be shown.
USDCC_UI_API bool showInFileManager(const QString& path);

// The text of a button or menu entry that calls openInFileManager(): "Open in Explorer",
// "Open in Finder", "Open in File Manager".
USDCC_UI_API QString openInFileManagerText();

// Opens the file manager in `folder` itself, or in the nearest folder that's still there
// when it's gone. False when nothing could be opened.
USDCC_UI_API bool openInFileManager(const QString& folder);

}  // namespace usdcc::ui
