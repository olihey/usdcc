#pragma once

#include <QString>

namespace usdcc::scripting {

// What the user has to finish before something from outside (an editor, an AI client) may run in
// the app: "usdcc is showing a dialog: Save changes?", or that a menu is open. Empty when nothing
// is in the way. A dialog turns its own event loop, where a script could close the stage it is
// about. Main thread only.
QString openDialogText();

}  // namespace usdcc::scripting
