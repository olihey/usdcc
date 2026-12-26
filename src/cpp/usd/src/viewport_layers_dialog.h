#pragma once

// Edit Layers... (docs/in-progress/VIEWPORT_LAYERS.md §6): the layers over a viewport's
// renderer, in a dialog that stays open beside it: put them in order, and say what each is.
// Edits apply at once.

class QDialog;

namespace usdcc::usd {
class ViewportViewPanel;

// Follows the layers as anything else changes them, and deletes itself when it's closed.
QDialog* makeViewportLayersDialog(ViewportViewPanel* panel);

}  // namespace usdcc::usd
