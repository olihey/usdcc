#pragma once

// Copy Value and Paste Value in a menu (docs/done/VALUE_CLIPBOARD.md §5): what a PropertyRow's
// menu and a bare editor's, such as the Add Input dialog's default, both have. And what a
// paste offers, without a widget, for the other editors and for tests.

#include "usdcc/core/export.h"
#include "usdcc/usd/properties/value_clipboard.h"
#include "usdcc/usd/value_convert.h"

#include <pxr/base/tf/token.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/valueTypeName.h>

#include <QColor>
#include <QIcon>
#include <QString>

#include <functional>
#include <optional>
#include <string>
#include <vector>

class QMenu;

namespace usdcc::usd::properties {

class PropertyEditor;
struct EditorHints;

// One way the clipboard's value can be pasted onto a type.
struct PasteChoice {
    QString label;          // "X", "Converted to lin_rec709_scene"; empty when it's the only way
    PXR_NS::VtValue value;  // of the target's type
    Fidelity fidelity = Fidelity::Same;
};

// What pasting a copy onto a type offers: the ways, or why there is none.
struct PasteOffer {
    std::vector<PasteChoice> choices;
    QString reason;  // when there are no choices
    // One way, and nothing lost: Paste Value pastes it. Otherwise the choices are a submenu.
    bool direct() const { return choices.size() == 1 && choices.front().fidelity != Fidelity::Lossy; }
};

// The limits `hints` put on a value (value_convert.h).
USDCC_USD_UI_API ValueLimits valueLimits(const EditorHints& hints);

// What `copy` can be pasted as onto a `target` made with `hints`: its value converted by
// conversions(), a color between the copy's color space and the hints', and a relative asset
// path rewritten for the layer the hints say it is written to. A copy of targets alone pastes
// as their paths.
USDCC_USD_UI_API PasteOffer pasteOffer(const CopiedProperty& copy, const PXR_NS::SdfValueTypeName& target,
                                       const EditorHints& hints);

// A menu entry's text for a choice: "X: 0.5", or the value alone.
USDCC_USD_UI_API QString pasteChoiceText(const PasteChoice& choice);

// What a swatch shows for a color of `type` in `colorSpace`, as the row's own swatch does
// (docs/done/COLOR_MANAGEMENT.md §7): an array's first color. Nothing for what isn't a color.
struct Swatch {
    QColor color;
    bool outOfRange = false;  // brighter than a swatch can show
};
USDCC_USD_UI_API std::optional<Swatch> swatchOf(const PXR_NS::VtValue& value, const PXR_NS::SdfValueTypeName& type,
                                                const PXR_NS::TfToken& colorSpace);
// The same as a menu entry's icon, with the corner mark of a color out of range. A null icon
// for what isn't a color.
USDCC_USD_UI_API QIcon swatchIcon(const PXR_NS::VtValue& value, const PXR_NS::SdfValueTypeName& type,
                                  const PXR_NS::TfToken& colorSpace);

// Adds what `offer` gives: Paste Value, Paste Value (a → b), the Paste Converted submenu, or
// a greyed Paste Value with the offer's reason. `paste` is given the value of the way picked.
// `copiedType` is the a and `type` the b; a color's entries show it as `colorSpace` has it.
USDCC_USD_UI_API void addPasteActions(QMenu* menu, const PasteOffer& offer, const PXR_NS::SdfValueTypeName& copiedType,
                                      const PXR_NS::SdfValueTypeName& type, const PXR_NS::TfToken& colorSpace,
                                      std::function<void(const PXR_NS::VtValue&)> paste);
// A greyed Paste Value that says `why` in its tooltip.
USDCC_USD_UI_API void addNoPaste(QMenu* menu, const QString& why);

struct ValueMenuOptions {
    QString from;  // the property the copy says it comes from
    // What the copy records besides the editor's value: its stage, a connection's source.
    std::function<void(CopiedProperty&)> details;
    bool paste = true;    // false: Copy Value alone
    QString whyNotPaste;  // not empty: Paste Value is greyed, with this as its tooltip
};

// Adds Copy Value and, by what the clipboard holds, Paste Value, Paste Value (a → b), the
// Paste Converted submenu, or a greyed Paste Value that says why not in its tooltip. A paste
// is PropertyEditor::applyValue(): one edit, named "Paste %1".
//
// The entries are named for tests: "copyValue", "pasteValue", and the submenu "pasteConverted".
USDCC_USD_UI_API void addValueActions(QMenu* menu, PropertyEditor* editor, const ValueMenuOptions& options = {});

// The copy Copy Value makes of `editor`: its value, type, color space and the folder its
// asset paths are relative to, then `options.details`.
USDCC_USD_UI_API CopiedProperty copyOf(const PropertyEditor* editor, const ValueMenuOptions& options = {});

}  // namespace usdcc::usd::properties
