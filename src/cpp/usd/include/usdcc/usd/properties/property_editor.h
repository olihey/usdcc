#pragma once

#include "usdcc/core/export.h"

#include "usdcc/usd/asset_path_actions.h"
#include "usdcc/usd/value_type_info.h"

#include <pxr/base/tf/token.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/valueTypeName.h>
#include <pxr/usd/usd/attribute.h>

#include <QString>
#include <QWidget>

#include <cstddef>
#include <functional>

#include <optional>
#include <pxr/usd/ar/resolverContext.h>
#include <utility>
#include <vector>

namespace usdcc::usd::properties {

// Per-attribute information that changes how a value is edited, beyond its
// type (docs/done/ATTRIBUTE_EDITOR.md §4).
struct EditorHints {
    std::vector<PXR_NS::TfToken> allowedTokens;  // token -> combo box
    // An int's named values, as an MDL enum's (docs/done/MATERIAL_EDITOR.md §3.5): a combo box of
    // the names that writes the numbers.
    std::vector<std::pair<std::string, int>> intOptions;
    // Ranges for numeric scalars: a soft range turns a number into a slider,
    // a hard range clamps. From UsdAttribute::GetSoftLimits()/GetHardLimits().
    std::optional<std::pair<double, double>> softRange;
    std::optional<std::pair<double, double>> hardRange;
    // An asset path's value is resolved against this layer: the one it's authored in.
    PXR_NS::SdfLayerHandle anchorLayer;
    // And a new one is written to this layer, the edit target, so it's made relative to it.
    // Without it, the anchor layer.
    PXR_NS::SdfLayerHandle editLayer;
    // And resolved with this: the stage's, so a path on a server means the servers of
    // the stage's environment (docs/in-progress/REMOTE_ASSETS.md §10). Empty: whatever is bound.
    PXR_NS::ArResolverContext resolverContext;
    // Asset paths: makes the context of the path shown, for the field's ⋮ menu of commands
    // (docs/done/ASSET_PATH_ACTIONS.md §5.4), each time it opens. None: only the built-in entries.
    std::function<AssetPathContext()> assetPathContext;
    // Asset paths: the field's own ⋮ button. Off where its row has one with the same block, as a
    // reference's or payload's actions button.
    bool assetMoreButton = true;
    QString suffix;  // e.g. "°"
    // Text fields: shown while empty (e.g. "defaultPrim").
    QString placeholder;
    // Colors: the OpenUSD color space the value is in (UsdColorSpaceAPI, e.g.
    // "lin_ap1_scene"); empty for the working space. The swatch converts from it
    // (docs/done/COLOR_MANAGEMENT.md §7).
    PXR_NS::TfToken colorSpace;

    static EditorHints forAttribute(const PXR_NS::UsdAttribute& attribute);
};

// Base class of every value editor in the attribute editor: one widget that
// shows and edits a VtValue of one SdfValueTypeName (docs/done/ATTRIBUTE_EDITOR.md
// §2.1). setValue() never emits; user edits are reported as editStarted, then
// any number of valueEdited (live), then editFinished — or editCanceled, after
// which the caller restores the value it had at editStarted.
class USDCC_USD_UI_API PropertyEditor : public QWidget {
    Q_OBJECT

public:
    PropertyEditor(ValueTypeInfo info, QWidget* parent = nullptr);

    const ValueTypeInfo& typeInfo() const { return m_info; }

    virtual void setValue(const PXR_NS::VtValue& value) = 0;
    virtual PXR_NS::VtValue value() const = 0;

    // An array's editor that shows only its size and first elements (formatValue()'s
    // summary) can take just those: `head`, the first of `size` elements, with `full` to
    // read the whole array when something needs it (the editor's dialog, a copy). The
    // others are given the whole array.
    virtual bool showsArraySummary() const { return false; }
    virtual void setArraySummary(std::size_t size, const PXR_NS::VtValue& head, const std::function<PXR_NS::VtValue()>& full) {
        (void)size;
        (void)head;
        setValue(full());
    }

    virtual void setReadOnly(bool readOnly);
    bool isReadOnly() const { return m_readOnly; }

    // Shows `value` and reports it as one edit, as if the user had typed it: what a paste
    // does (docs/done/VALUE_CLIPBOARD.md §5). `description` names the undo step, with %1 for the
    // attribute's name ("Paste %1"); without one it is an edit like any other. False, and
    // nothing happens, when the editor is read-only or `value` is empty.
    bool applyValue(const PXR_NS::VtValue& value, const QString& description = QString());
    // During applyValue(): its description. Empty at any other time.
    const QString& editDescription() const { return m_editDescription; }

    // The hints the editor was made with: createPropertyEditor() keeps them here. What a
    // conversion onto this editor's type has to respect is in them.
    const EditorHints& hints() const { return m_hints; }
    void setHints(EditorHints hints) { m_hints = std::move(hints); }

    // True for the read-only text shown for a type no editor handles yet.
    virtual bool isFallback() const { return false; }

    // A button that belongs at the very end of the row (an array's Edit):
    // PropertyRow moves it there, after any note, badge or trailing control.
    // Null for none.
    virtual QWidget* rowButton() const { return nullptr; }
    // A second line under the value (an asset's resolved path): PropertyRow
    // moves it under the row, from the value's left edge to the row's right
    // edge, past any buttons. Null for none.
    virtual QWidget* subLineWidget() const { return nullptr; }

Q_SIGNALS:
    void editStarted();
    void valueEdited(const PXR_NS::VtValue& value);
    void editFinished();
    void editCanceled();

protected:
    // A single-shot edit (a toggle, a committed text field): start, value, finish.
    void emitSingleEdit(const PXR_NS::VtValue& value);

    ValueTypeInfo m_info;
    bool m_readOnly = false;

private:
    EditorHints m_hints;
    QString m_editDescription;
};

// How a file is written as an asset path in a layer in `layerDir`: "./tex.png" or
// "../maps/tex.png" relative to it, or the absolute path when there's no relative one, such
// as on another drive, or when the layer isn't saved yet (an empty `layerDir`).
USDCC_USD_UI_API QString assetPathForFile(const QString& file, const QString& layerDir);
// The folder a relative asset path in `layer` is relative to: that of a layer that's a file,
// or empty for one that isn't, and for a package (.usdz) or a layer inside one, which USD
// anchors relative paths inside of, so a file outside it can only be written absolute.
USDCC_USD_UI_API QString layerFolder(const PXR_NS::SdfLayerHandle& layer);
// The folder of the file `layer` is in, a .usdz's for a layer inside one, or empty: where a
// file dialog starts.
USDCC_USD_UI_API QString layerFileFolder(const PXR_NS::SdfLayerHandle& layer);
// A .usdz, or a layer inside one.
USDCC_USD_UI_API bool isPackageLayer(const PXR_NS::SdfLayerHandle& layer);

// The editor for `typeName` (scalar or array), or a read-only fallback if no
// editor handles it. Never null.
PropertyEditor* createPropertyEditor(const PXR_NS::SdfValueTypeName& typeName, const EditorHints& hints = {},
                                     QWidget* parent = nullptr);

}  // namespace usdcc::usd::properties
