#pragma once

#include "usdcc/core/export.h"

class QWidget;

namespace usdcc::ui {

class PeersController;

// Settings > Peers > Edit Relays... (docs/done/PEERS.md §14.6): the relays a room can be hosted
// through (peer_relays.h), as a table of name, URL, token and what each answered when it
// was last asked. Add, Remove and Test; a change is stored at once, as in the Settings
// dialog, once its row has a name and a URL. What a studio config locks can't be edited,
// and a line says whose it is. Modal: back when it is closed.
USDCC_UI_API void showPeerRelaysDialog(PeersController* controller, QWidget* parent);

}  // namespace usdcc::ui
