#pragma once

// A copied property on the clipboard (docs/done/VALUE_CLIPBOARD.md §4, §7.1): its value with its
// type, and what else a row has: animation, a connection's source, a relationship's targets.
// One usdcc pastes the value itself, sharing an array's data; another one reads the USDA text
// the clipboard gives it, and any other program the plain text.

#include "usdcc/core/export.h"

#include <pxr/base/tf/token.h>
#include <pxr/base/ts/spline.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/sdf/valueTypeName.h>

#include <QString>

#include <optional>
#include <string>
#include <utility>
#include <vector>

class QMimeData;

namespace usdcc::usd::properties {

// The clipboard format: the USDA text of a layer with the one property.
inline constexpr const char* kValueMimeType = "application/x-usdcc-value";
// An array with more elements than this has formatValue()'s summary as its plain text.
inline constexpr std::size_t kTextElementLimit = 10000;

struct CopiedProperty {
    // The value, at the time it was copied at, and its type. No type for a relationship, and
    // no value for a shader output, which is copied for its path.
    PXR_NS::SdfValueTypeName type;
    PXR_NS::VtValue value;
    // The property it was copied from, for what the menus say; empty without one.
    std::string from;
    // The identifier of the root layer of the stage it was copied in. A connection and
    // targets are paths into that stage, and paste nowhere else.
    std::string stage;
    // The folder an asset path in the value is relative to: that of the layer it was
    // authored in. Empty for a layer that isn't a file.
    std::string anchor;
    // A color's OpenUSD color space; empty for the working space.
    PXR_NS::TfToken colorSpace;

    // Animation (§7.3), in stage time: its time samples, or the spline that drives it.
    std::vector<std::pair<double, PXR_NS::VtValue>> samples;
    PXR_NS::TsSpline spline;
    double timeCodesPerSecond = 0.0;  // of the stage it was copied in; 0 when not known

    // A connected attribute's source, or a shader output itself (§7.4).
    PXR_NS::SdfPath connection;

    // A relationship's targets (§7.2). `relationship` tells one without targets from a copy
    // that is no relationship.
    bool relationship = false;
    PXR_NS::SdfPathVector targets;

    bool hasValue() const { return type && !value.IsEmpty(); }
    bool hasAnimation() const { return type && (!samples.empty() || !spline.IsEmpty()); }
    bool empty() const { return !hasValue() && !hasAnimation() && connection.IsEmpty() && targets.empty(); }
};

// Puts `copy` on the app's clipboard. `text`, when there is some, is what a text editor is
// given in place of propertyAsText(): a table's cells, tab-separated.
USDCC_USD_UI_API void copyProperty(const CopiedProperty& copy, const QString& text = {});
// What the clipboard holds: a copy made in this process, one made in another usdcc, or text
// from anywhere, as a string to convert. Nothing for an empty clipboard, and for anything
// that is neither.
USDCC_USD_UI_API std::optional<CopiedProperty> copiedProperty();

// The same for any mime data. The caller owns what propertyMimeData() makes.
USDCC_USD_UI_API QMimeData* propertyMimeData(const CopiedProperty& copy, const QString& text = {});
USDCC_USD_UI_API std::optional<CopiedProperty> propertyFromMimeData(const QMimeData* data);

// The USDA text of `copy` and back. Nothing for text that isn't such a layer.
USDCC_USD_UI_API std::string propertyAsUsda(const CopiedProperty& copy);
USDCC_USD_UI_API std::optional<CopiedProperty> propertyFromUsda(const std::string& usda);
// What a text editor is given: valueAsText(), or the summary of a long array; targets and a
// source as paths, one a line.
USDCC_USD_UI_API QString propertyAsText(const CopiedProperty& copy);

// The prim or property paths text holds, one a line: what Copy Prim Path gives. Empty unless
// every line is an absolute path.
USDCC_USD_UI_API PXR_NS::SdfPathVector pathsFromText(const QString& text);

// How often a copy was written as USDA or as text since the process started. A paste inside
// one usdcc writes neither: for tests.
USDCC_USD_UI_API int propertyTextsWritten();

}  // namespace usdcc::usd::properties
