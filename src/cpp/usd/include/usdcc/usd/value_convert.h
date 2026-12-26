#pragma once

// A value of one USD value type as a value of another (docs/done/VALUE_CLIPBOARD.md §3), and
// values as text and back. Without Qt, so that tests and Python can use it: what pasting a
// copied value onto an attribute of another type offers.

#include <pxr/base/tf/token.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/valueTypeName.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace usdcc::usd {

// How much of a value a conversion keeps, from all to none.
enum class Fidelity {
    Same,      // the value as it is: one C++ type, nothing changed
    Lossless,  // another type or shape that holds all of it
    Lossy,     // something is gone: digits, components, elements, what a range cut off
    Impossible,
};

// What the attribute a value is converted for takes, beyond its type: the part of
// properties::EditorHints a conversion has to respect.
struct ValueLimits {
    std::vector<PXR_NS::TfToken> allowedTokens;  // a token or string is one of these
    std::vector<int> intOptions;                 // an int is one of these
    // A number, and each component of a vector, is clamped to it.
    std::optional<std::pair<double, double>> hardRange;
    // Colors (docs/done/VALUE_CLIPBOARD.md §5.1): the OpenUSD color space the value is in, and the
    // one the attribute it is converted for is in; empty for the working space. When a color
    // goes from one to another, conversions() gives it both ways: converted, labelled
    // "Converted to lin_rec709_scene", and its numbers as they are, labelled
    // "Numbers as They Are (lin_ap1_scene)".
    PXR_NS::TfToken sourceColorSpace;
    PXR_NS::TfToken targetColorSpace;
};

// One way a value can become a value of another type.
struct Conversion {
    PXR_NS::VtValue value;  // of the target's C++ type; empty when Impossible
    Fidelity fidelity = Fidelity::Impossible;
    // What tells it from the other ways, for a menu: "X", "Average", "First of 12". Empty
    // when it's the only one.
    std::string label;
    std::string reason;  // why not, when Impossible
};

// Every way `value`, of type `source`, can be a `target`: one, or the choices where
// something has to go (which component of a vector a number takes). Never empty: when
// there is no way, a single Impossible one with the reason.
//
// An array is converted element by element, and is as faithful as its worst element; one
// element that can't be converted makes the whole array Impossible. A value of the same C++
// type that `limits` leave alone comes back as it is, sharing an array's data.
std::vector<Conversion> conversions(const PXR_NS::VtValue& value, const PXR_NS::SdfValueTypeName& source,
                                    const PXR_NS::SdfValueTypeName& target, const ValueLimits& limits = {});

// The value text typed or copied elsewhere stands for, as a `target`: "0.5", "1 2 3",
// "(1, 2, 3)", "true", a path. An array is "[a, b, c]", or one element a line. Empty when
// the text isn't one.
PXR_NS::VtValue valueFromText(const std::string& text, const PXR_NS::SdfValueTypeName& target);
// The text valueFromText() reads back as the same value: every digit and every element.
// Strings in an array are quoted.
std::string valueAsText(const PXR_NS::VtValue& value);

}  // namespace usdcc::usd
