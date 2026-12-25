#pragma once

// The C++ types a USD value can hold, and calling a template for the one a TfType or a
// VtValue names. For value_type_info.cpp and value_convert.cpp, which do the same thing to
// every type.

// GfDuration (the "duration" value type) isn't in every OpenUSD build usdcc
// is built against; without it, that type is simply not there.
#if __has_include(<pxr/base/gf/duration.h>)
#include <pxr/base/gf/duration.h>
#define USDCC_HAS_GF_DURATION 1
#else
#define USDCC_HAS_GF_DURATION 0
#endif
#include <pxr/base/gf/half.h>
#include <pxr/base/gf/matrix2d.h>
#include <pxr/base/gf/matrix3d.h>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/quatd.h>
#include <pxr/base/gf/quatf.h>
#include <pxr/base/gf/quath.h>
#include <pxr/base/gf/timeCode.h>
#include <pxr/base/gf/traits.h>
#include <pxr/base/gf/vec2d.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec2h.h>
#include <pxr/base/gf/vec2i.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/gf/vec3h.h>
#include <pxr/base/gf/vec3i.h>
#include <pxr/base/gf/vec4d.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/gf/vec4h.h>
#include <pxr/base/gf/vec4i.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/tf/type.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/pathExpression.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>

namespace usdcc::usd::detail {

// Every element type a value (or array element) can have, for the
// type-dispatching helpers below. SdfOpaqueValue (opaque/group) is left out
// on purpose: no value of it can be authored.
template <class... Ts>
struct TypeList {};
#if USDCC_HAS_GF_DURATION
using ElementTypes =
    TypeList<bool, unsigned char, int, unsigned int, int64_t, uint64_t, PXR_NS::GfHalf, float, double, PXR_NS::GfTimeCode,
             PXR_NS::GfDuration, std::string, PXR_NS::TfToken, PXR_NS::SdfAssetPath, PXR_NS::SdfPathExpression,
             PXR_NS::GfVec2i, PXR_NS::GfVec3i, PXR_NS::GfVec4i, PXR_NS::GfVec2h, PXR_NS::GfVec3h, PXR_NS::GfVec4h,
             PXR_NS::GfVec2f, PXR_NS::GfVec3f, PXR_NS::GfVec4f, PXR_NS::GfVec2d, PXR_NS::GfVec3d, PXR_NS::GfVec4d,
             PXR_NS::GfQuath, PXR_NS::GfQuatf, PXR_NS::GfQuatd, PXR_NS::GfMatrix2d, PXR_NS::GfMatrix3d,
             PXR_NS::GfMatrix4d>;
template <class T>
constexpr bool kIsDuration = std::is_same_v<T, PXR_NS::GfDuration>;
#else
using ElementTypes =
    TypeList<bool, unsigned char, int, unsigned int, int64_t, uint64_t, PXR_NS::GfHalf, float, double, PXR_NS::GfTimeCode,
             std::string, PXR_NS::TfToken, PXR_NS::SdfAssetPath, PXR_NS::SdfPathExpression, PXR_NS::GfVec2i,
             PXR_NS::GfVec3i, PXR_NS::GfVec4i, PXR_NS::GfVec2h, PXR_NS::GfVec3h, PXR_NS::GfVec4h, PXR_NS::GfVec2f,
             PXR_NS::GfVec3f, PXR_NS::GfVec4f, PXR_NS::GfVec2d, PXR_NS::GfVec3d, PXR_NS::GfVec4d, PXR_NS::GfQuath,
             PXR_NS::GfQuatf, PXR_NS::GfQuatd, PXR_NS::GfMatrix2d, PXR_NS::GfMatrix3d, PXR_NS::GfMatrix4d>;
template <class T>
constexpr bool kIsDuration = false;
#endif

// Calls f.template operator()<T>() for the T whose TfType is `type`.
template <class F, class... Ts>
bool visitType(const PXR_NS::TfType& type, F&& f, TypeList<Ts...>) {
    return ((type == PXR_NS::TfType::Find<Ts>() ? (f.template operator()<Ts>(), true) : false) || ...);
}
template <class F>
bool visitType(const PXR_NS::TfType& type, F&& f) {
    return visitType(type, std::forward<F>(f), ElementTypes{});
}

// Calls f.template operator()<T>() for the T such that `value` holds a VtArray<T>.
template <class F, class... Ts>
bool visitArray(const PXR_NS::VtValue& value, F&& f, TypeList<Ts...>) {
    return ((value.IsHolding<PXR_NS::VtArray<Ts>>() ? (f.template operator()<Ts>(), true) : false) || ...);
}
template <class F>
bool visitArray(const PXR_NS::VtValue& value, F&& f) {
    return visitArray(value, std::forward<F>(f), ElementTypes{});
}

template <class T>
constexpr bool kIsNumber = (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) || std::is_same_v<T, PXR_NS::GfHalf> ||
                           std::is_same_v<T, PXR_NS::GfTimeCode> || kIsDuration<T>;

template <class T>
double toDouble(const T& v) {
    if constexpr (std::is_same_v<T, PXR_NS::GfHalf>) {
        return static_cast<float>(v);
    } else if constexpr (std::is_same_v<T, PXR_NS::GfTimeCode> || kIsDuration<T>) {
        return v.GetValue();
    } else {
        return static_cast<double>(v);
    }
}

template <class T>
T fromDouble(double d) {
    if constexpr (std::is_same_v<T, PXR_NS::GfHalf>) {
        return PXR_NS::GfHalf(static_cast<float>(d));
    } else if constexpr (std::is_same_v<T, PXR_NS::GfTimeCode> || kIsDuration<T>) {
        return T(d);
    } else if constexpr (std::is_integral_v<T>) {
        const double lo = static_cast<double>(std::numeric_limits<T>::lowest());
        const double hi = static_cast<double>(std::numeric_limits<T>::max());
        return static_cast<T>(std::clamp(std::round(d), lo, hi));
    } else {
        return static_cast<T>(d);
    }
}

}  // namespace usdcc::usd::detail
