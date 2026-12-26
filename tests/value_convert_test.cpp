// conversions(), valueFromText() and valueAsText() (docs/done/VALUE_CLIPBOARD.md §3): every value
// type onto every other gives a value of the target's C++ type or says why not, each rule of
// §3.1 does what the page says, limits are kept, a value's text reads back as the value, and
// a color goes from one color space to another both ways (§5.1).
#include "test_harness.h"

#include "usdcc/usd/value_convert.h"
#include "usdcc/usd/value_type_info.h"

#include <pxr/base/gf/color.h>
#include <pxr/base/gf/colorSpace.h>
#include <pxr/base/gf/matrix3d.h>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/quatd.h>
#include <pxr/base/gf/quatf.h>
#include <pxr/base/gf/quath.h>
#include <pxr/base/gf/rotation.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/gf/vec3i.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/types.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <set>

using namespace PXR_NS;
using namespace usdcc::usd;

namespace {

const char* fidelityName(Fidelity fidelity) {
    switch (fidelity) {
        case Fidelity::Same: return "Same";
        case Fidelity::Lossless: return "Lossless";
        case Fidelity::Lossy: return "Lossy";
        case Fidelity::Impossible: return "Impossible";
    }
    return "?";
}

// The only way `value` converts, checked to be the only one.
Conversion only(const VtValue& value, const SdfValueTypeName& source, const SdfValueTypeName& target,
                const ValueLimits& limits = {}) {
    const std::vector<Conversion> ways = conversions(value, source, target, limits);
    CHECK(ways.size() == 1, "%s to %s: one way (%zu)", source.GetAsToken().GetText(), target.GetAsToken().GetText(), ways.size());
    return ways.empty() ? Conversion{} : ways.front();
}

// The way with `label`, or an Impossible one when there is none.
Conversion labelled(const std::vector<Conversion>& ways, const std::string& label) {
    for (const Conversion& way : ways) {
        if (way.label == label) return way;
    }
    CHECK(false, "a way called '%s'", label.c_str());
    return {};
}

// Whether `way` is `fidelity` and holds `expected`.
template <class T>
bool gives(const Conversion& way, Fidelity fidelity, const T& expected) {
    const bool ok = way.fidelity == fidelity && way.value.IsHolding<T>() && way.value.UncheckedGet<T>() == expected;
    if (!ok) {
        std::printf("  got %s, %s '%s' (%s)\n", fidelityName(way.fidelity), way.value.GetTypeName().c_str(),
                    valueAsText(way.value).c_str(), way.reason.c_str());
    }
    return ok;
}

bool impossible(const Conversion& way) {
    return way.fidelity == Fidelity::Impossible && way.value.IsEmpty() && !way.reason.empty();
}

// Whether two quaternions are the same rotation: q and -q are.
bool sameRotation(const GfQuatd& a, const GfQuatd& b) {
    const double dot = a.GetReal() * b.GetReal() + GfDot(a.GetImaginary(), b.GetImaginary());
    return std::abs(std::abs(dot) - 1.0) < 1e-6;
}

}  // namespace

// Every canonical type onto every other, from the type's sample value.
USDCC_TEST(value_convert_every_pair) {
    const auto& names = *SdfValueTypeNames;
    const std::vector<SdfValueTypeName> types = canonicalValueTypes();
    int possible = 0;
    for (const SdfValueTypeName& source : types) {
        const VtValue sample = sampleValue(source);
        const ValueTypeInfo from = ValueTypeInfo::classify(source);
        for (const SdfValueTypeName& target : types) {
            const std::string pair = source.GetAsToken().GetString() + " to " + target.GetAsToken().GetString();
            const ValueTypeInfo to = ValueTypeInfo::classify(target);
            const std::vector<Conversion> ways = conversions(sample, source, target);
            CHECK(!ways.empty(), "%s: never no answer", pair.c_str());
            if (ways.empty()) continue;

            const bool noValue = from.scalarKind == ScalarKind::Opaque || to.scalarKind == ScalarKind::Opaque;
            if (noValue) {
                CHECK(ways.size() == 1 && impossible(ways.front()), "%s: a type without values converts to nothing", pair.c_str());
                continue;
            }

            std::set<std::string> labels;
            for (const Conversion& way : ways) {
                labels.insert(way.label);
                if (way.fidelity == Fidelity::Impossible) {
                    CHECK(ways.size() == 1 && impossible(way), "%s: impossible is the only answer, with a reason", pair.c_str());
                    continue;
                }
                ++possible;
                CHECK(way.value.GetType() == target.GetType(), "%s: holds the target's C++ type (%s)", pair.c_str(),
                      way.value.GetTypeName().c_str());
                CHECK(way.reason.empty(), "%s: no reason for a way that works", pair.c_str());
            }
            CHECK(labels.size() == ways.size(), "%s: each way has its own label", pair.c_str());
            CHECK(ways.size() == 1 || !labels.count(""), "%s: a choice has a label on each way", pair.c_str());

            // The same C++ type, whatever the role: the value itself.
            if (source.GetType() == target.GetType()) {
                CHECK(ways.size() == 1 && ways.front().fidelity == Fidelity::Same && ways.front().value == sample,
                      "%s: the same type is the same value (%s)", pair.c_str(), fidelityName(ways.front().fidelity));
                continue;
            }
            for (const Conversion& way : ways) {
                CHECK(way.fidelity != Fidelity::Same, "%s: another C++ type isn't Same", pair.c_str());
            }

            // Lossless means it comes back. A rotation comes back within rounding only, which
            // value_convert_rotations checks.
            const bool rotation = (from.shape == ValueShape::Quaternion && to.shape == ValueShape::Matrix) ||
                                  (from.shape == ValueShape::Matrix && to.shape == ValueShape::Quaternion);
            if (ways.size() == 1 && ways.front().fidelity == Fidelity::Lossless && !rotation) {
                bool back = false;
                for (const Conversion& way : conversions(ways.front().value, target, source)) back = back || way.value == sample;
                CHECK(back, "%s: lossless, so it converts back to '%s' (from '%s')", pair.c_str(), valueAsText(sample).c_str(),
                      valueAsText(ways.front().value).c_str());
            }
        }
    }
    CHECK(possible > 2000, "many pairs convert (%d)", possible);

    CHECK(impossible(only(VtValue(), names.Float, names.Double)), "no value");
    CHECK(impossible(only(VtValue(1.0), names.Float, names.Double)), "a value that isn't of the type it says");
    CHECK(impossible(only(VtValue(1.0f), SdfValueTypeName(), names.Double)), "no source type");
    CHECK(impossible(only(VtValue(1.0f), names.Float, SdfValueTypeName())), "no target type");
    CHECK(impossible(only(VtValue(1.0f), names.Float, names.Opaque)), "onto opaque");
    CHECK(impossible(only(VtValue(1.0f), names.Float, names.Group)), "onto group");
}

// Numbers and bools: casts that keep the value, and those that don't.
USDCC_TEST(value_convert_numbers) {
    const auto& names = *SdfValueTypeNames;

    // One C++ type under two names.
    CHECK(gives(only(VtValue(GfVec3f(1, 2, 3)), names.Float3, names.Color3f), Fidelity::Same, GfVec3f(1, 2, 3)), "float3 to color3f");
    CHECK(gives(only(VtValue(GfVec2f(1, 2)), names.TexCoord2f, names.Float2), Fidelity::Same, GfVec2f(1, 2)), "texCoord2f to float2");
    const VtArray<GfVec3f> points = {GfVec3f(1, 2, 3), GfVec3f(4, 5, 6)};
    const Conversion shared = only(VtValue(points), names.Point3fArray, names.Normal3fArray);
    CHECK(shared.fidelity == Fidelity::Same && shared.value.UncheckedGet<VtArray<GfVec3f>>().cdata() == points.cdata(),
          "an array of the same type isn't copied");

    // Wider.
    CHECK(gives(only(VtValue(5), names.Int, names.Int64), Fidelity::Lossless, int64_t(5)), "int to int64");
    CHECK(gives(only(VtValue(5), names.Int, names.Double), Fidelity::Lossless, 5.0), "int to double");
    CHECK(gives(only(VtValue(5), names.Int, names.Float), Fidelity::Lossless, 5.0f), "a small int to float");
    CHECK(gives(only(VtValue(0.5f), names.Float, names.Double), Fidelity::Lossless, 0.5), "float to double");
    CHECK(gives(only(VtValue(GfHalf(0.5f)), names.Half, names.Float), Fidelity::Lossless, 0.5f), "half to float");
    const int64_t big = std::numeric_limits<int64_t>::max();
    CHECK(gives(only(VtValue(big), names.Int64, names.UInt64), Fidelity::Lossless, uint64_t(big)), "the largest int64 to uint64, exactly");

    // Narrower: lossy only when the value doesn't fit.
    CHECK(gives(only(VtValue(int64_t(7)), names.Int64, names.Int), Fidelity::Lossless, 7), "a small int64 to int");
    CHECK(gives(only(VtValue(big), names.Int64, names.Int), Fidelity::Lossy, std::numeric_limits<int>::max()), "a large int64 to int");
    CHECK(gives(only(VtValue(-1), names.Int, names.UInt), Fidelity::Lossy, 0u), "a negative int to uint");
    CHECK(gives(only(VtValue(300), names.Int, names.UChar), Fidelity::Lossy, static_cast<unsigned char>(255)), "300 to uchar");
    CHECK(gives(only(VtValue(16777217), names.Int, names.Float), Fidelity::Lossy, 16777216.0f), "an int a float can't hold");
    const int64_t past = (int64_t(1) << 53) + 1;
    CHECK(gives(only(VtValue(past), names.Int64, names.Double), Fidelity::Lossy, 9007199254740992.0), "an int64 a double can't hold");
    CHECK(gives(only(VtValue(2.0), names.Double, names.Int), Fidelity::Lossless, 2), "a whole double to int");
    CHECK(gives(only(VtValue(2.5), names.Double, names.Int), Fidelity::Lossy, 3), "2.5 to int");
    CHECK(gives(only(VtValue(-1e30), names.Double, names.Int64), Fidelity::Lossy, std::numeric_limits<int64_t>::lowest()),
          "a double below every int64");
    CHECK(gives(only(VtValue(0.5), names.Double, names.Float), Fidelity::Lossless, 0.5f), "0.5 to float");
    CHECK(gives(only(VtValue(0.1), names.Double, names.Float), Fidelity::Lossy, 0.1f), "0.1 to float");
    CHECK(gives(only(VtValue(1e300), names.Double, names.Float), Fidelity::Lossy, std::numeric_limits<float>::max()),
          "a double past the largest float");
    CHECK(gives(only(VtValue(1e10f), names.Float, names.Half), Fidelity::Lossy, GfHalf(65504.0f)), "a float past the largest half");
    CHECK(gives(only(VtValue(std::nan("")), names.Double, names.Int), Fidelity::Lossy, 0), "not a number to int");

    // Time codes are doubles.
    const Conversion time = only(VtValue(12.5), names.Double, names.TimeCode);
    CHECK(time.fidelity == Fidelity::Lossless && time.value.GetType() == names.TimeCode.GetType(), "double to timecode");
    CHECK(gives(only(time.value, names.TimeCode, names.Double), Fidelity::Lossless, 12.5), "and back");

    // Bools.
    CHECK(gives(only(VtValue(true), names.Bool, names.Int), Fidelity::Lossless, 1), "true to int");
    CHECK(gives(only(VtValue(false), names.Bool, names.Float), Fidelity::Lossless, 0.0f), "false to float");
    CHECK(gives(only(VtValue(0), names.Int, names.Bool), Fidelity::Lossless, false), "0 to bool");
    CHECK(gives(only(VtValue(1.0), names.Double, names.Bool), Fidelity::Lossless, true), "1.0 to bool");
    CHECK(gives(only(VtValue(2), names.Int, names.Bool), Fidelity::Lossy, true), "2 to bool");
    CHECK(gives(only(VtValue(0.5), names.Double, names.Bool), Fidelity::Lossy, true), "0.5 to bool");
    CHECK(impossible(only(VtValue(true), names.Bool, names.Float3)), "bool to a vector");
}

// Vectors: a number onto all components, a component onto a number, longer and shorter.
USDCC_TEST(value_convert_vectors) {
    const auto& names = *SdfValueTypeNames;

    CHECK(gives(only(VtValue(0.25f), names.Float, names.Float3), Fidelity::Lossless, GfVec3f(0.25f)), "a number onto a vector");
    CHECK(gives(only(VtValue(0.25f), names.Float, names.Color4f), Fidelity::Lossless, GfVec4f(0.25f, 0.25f, 0.25f, 1.0f)),
          "a number onto a color with alpha: alpha 1");
    CHECK(gives(only(VtValue(0.25f), names.Float, names.Float4), Fidelity::Lossless, GfVec4f(0.25f)), "onto a plain float4: all four");
    const int64_t past = (int64_t(1) << 53) + 1;
    CHECK(only(VtValue(past), names.Int64, names.Double3).fidelity == Fidelity::Lossy, "an int64 a double3 can't hold");

    // A vector onto a number: a choice.
    const std::vector<Conversion> components = conversions(VtValue(GfVec3f(1, 2, 3)), names.Float3, names.Float);
    CHECK(components.size() == 5, "float3 to float: five ways (%zu)", components.size());
    CHECK(gives(labelled(components, "X"), Fidelity::Lossy, 1.0f), "X");
    CHECK(gives(labelled(components, "Z"), Fidelity::Lossy, 3.0f), "Z");
    CHECK(gives(labelled(components, "Average"), Fidelity::Lossy, 2.0f), "Average");
    CHECK(gives(labelled(components, "Length"), Fidelity::Lossy, std::sqrt(14.0f)), "Length");

    const std::vector<Conversion> color = conversions(VtValue(GfVec4f(0.2f, 0.4f, 0.6f, 0.5f)), names.Color4f, names.Double);
    CHECK(color.size() == 6, "color4f to double: six ways (%zu)", color.size());
    CHECK(labelled(color, "A").value == VtValue(0.5), "A");
    const double average = (double(0.2f) + double(0.4f) + double(0.6f)) / 3.0;
    CHECK(labelled(color, "Average").value == VtValue(average), "Average leaves the alpha out");
    const double luminance = 0.2126 * double(0.2f) + 0.7152 * double(0.4f) + 0.0722 * double(0.6f);
    CHECK(labelled(color, "Luminance").value == VtValue(luminance), "Luminance");

    // Longer and shorter.
    CHECK(gives(only(VtValue(GfVec2f(1, 2)), names.Float2, names.Float3), Fidelity::Lossless, GfVec3f(1, 2, 0)), "float2 to float3");
    CHECK(gives(only(VtValue(GfVec3f(1, 2, 3)), names.Color3f, names.Color4f), Fidelity::Lossless, GfVec4f(1, 2, 3, 1)),
          "color3f to color4f: alpha 1");
    CHECK(gives(only(VtValue(GfVec3f(1, 2, 3)), names.Float3, names.Float4), Fidelity::Lossless, GfVec4f(1, 2, 3, 0)),
          "float3 to float4: 0");
    CHECK(gives(only(VtValue(GfVec4f(1, 2, 3, 0.5f)), names.Color4f, names.Color3f), Fidelity::Lossy, GfVec3f(1, 2, 3)),
          "color4f to color3f");

    // The same shape in another precision, by component.
    CHECK(gives(only(VtValue(GfVec3f(1, 2, 3)), names.Float3, names.Double3), Fidelity::Lossless, GfVec3d(1, 2, 3)), "float3 to double3");
    CHECK(only(VtValue(GfVec3d(0.1, 2, 3)), names.Double3, names.Float3).fidelity == Fidelity::Lossy, "double3 to float3");
    CHECK(gives(only(VtValue(GfVec3f(1.5f, 2, 3)), names.Float3, names.Int3), Fidelity::Lossy, GfVec3i(2, 2, 3)), "float3 to int3");
    CHECK(gives(only(VtValue(GfVec3i(1, 2, 3)), names.Int3, names.Point3f), Fidelity::Lossless, GfVec3f(1, 2, 3)), "int3 to point3f");
}

// Quaternions and matrices as rotations.
USDCC_TEST(value_convert_rotations) {
    const auto& names = *SdfValueTypeNames;
    const GfQuatd turn = GfRotation(GfVec3d(0, 0, 1), 90.0).GetQuat();

    CHECK(gives(only(VtValue(GfQuatf(1, 0, 0, 0)), names.Quatf, names.Matrix3d), Fidelity::Lossless, GfMatrix3d(1.0)),
          "the identity quaternion");
    const Conversion matrix = only(VtValue(turn), names.Quatd, names.Matrix4d);
    CHECK(matrix.fidelity == Fidelity::Lossless && matrix.value.IsHolding<GfMatrix4d>(), "quatd to matrix4d");
    if (matrix.value.IsHolding<GfMatrix4d>()) {
        CHECK(GfIsClose(matrix.value.UncheckedGet<GfMatrix4d>(), GfMatrix4d().SetRotate(turn), 1e-12), "is the rotation matrix");
        const Conversion back = only(matrix.value, names.Matrix4d, names.Quatd);
        CHECK(back.fidelity == Fidelity::Lossless && back.value.IsHolding<GfQuatd>() &&
                  sameRotation(back.value.UncheckedGet<GfQuatd>(), turn),
              "and back to the quaternion (%s)", fidelityName(back.fidelity));
    }
    const GfQuath half(GfHalf(float(turn.GetReal())), GfHalf(0.0f), GfHalf(0.0f), GfHalf(float(turn.GetImaginary()[2])));
    CHECK(only(VtValue(half), names.Quath, names.Matrix3d).fidelity == Fidelity::Lossless, "a unit quaternion in half precision");
    CHECK(gives(only(VtValue(GfQuatd(2, 0, 0, 0)), names.Quatd, names.Matrix3d), Fidelity::Lossy, GfMatrix3d(1.0)),
          "a quaternion that isn't of length 1");
    CHECK(impossible(only(VtValue(GfQuatd(0, 0, 0, 0)), names.Quatd, names.Matrix3d)), "a quaternion of length 0");
    CHECK(gives(only(VtValue(GfQuatd(1, 0.5, 0, 0)), names.Quatd, names.Quatf), Fidelity::Lossless, GfQuatf(1, 0.5f, 0, 0)),
          "quatd to quatf");

    GfMatrix4d moved = GfMatrix4d().SetRotate(turn);
    moved.SetTranslateOnly(GfVec3d(1, 2, 3));
    const Conversion fromMoved = only(VtValue(moved), names.Matrix4d, names.Quatd);
    CHECK(fromMoved.fidelity == Fidelity::Lossy && fromMoved.value.IsHolding<GfQuatd>() &&
              sameRotation(fromMoved.value.UncheckedGet<GfQuatd>(), turn),
          "a matrix that also moves: its rotation, lossy");
    CHECK(only(VtValue(GfMatrix3d(2.0)), names.Matrix3d, names.Quatf).fidelity == Fidelity::Lossy, "a matrix that scales");
    CHECK(impossible(only(VtValue(GfMatrix3d(0.0)), names.Matrix3d, names.Quatd)), "a matrix of zeros");

    // Nothing says which of four numbers is the real part.
    CHECK(impossible(only(VtValue(GfQuatf(1, 0, 0, 0)), names.Quatf, names.Float4)), "quatf to float4");
    CHECK(impossible(only(VtValue(GfVec4f(1, 0, 0, 0)), names.Float4, names.Quatf)), "float4 to quatf");

    const GfMatrix3d rotation(turn);
    const Conversion wide = only(VtValue(rotation), names.Matrix3d, names.Matrix4d);
    CHECK(gives(wide, Fidelity::Lossless, GfMatrix4d().SetRotate(rotation)), "matrix3d to matrix4d");
    CHECK(gives(only(wide.value, names.Matrix4d, names.Matrix3d), Fidelity::Lossless, rotation), "and back");
    CHECK(only(VtValue(moved), names.Matrix4d, names.Matrix3d).fidelity == Fidelity::Lossy, "matrix4d with a translation to matrix3d");
    CHECK(impossible(only(VtValue(GfMatrix2d(1.0)), names.Matrix2d, names.Matrix3d)), "matrix2d to matrix3d");
}

// Strings, tokens and asset paths, and values as text.
USDCC_TEST(value_convert_text) {
    const auto& names = *SdfValueTypeNames;

    CHECK(gives(only(VtValue(TfToken("faceVarying")), names.Token, names.String), Fidelity::Lossless, std::string("faceVarying")),
          "token to string");
    CHECK(gives(only(VtValue(std::string("x y")), names.String, names.Token), Fidelity::Lossless, TfToken("x y")), "string to token");
    CHECK(gives(only(VtValue(std::string("./a.exr")), names.String, names.Asset), Fidelity::Lossless, SdfAssetPath("./a.exr")),
          "string to asset");
    CHECK(gives(only(VtValue(SdfAssetPath("./a.exr")), names.Asset, names.String), Fidelity::Lossless, std::string("./a.exr")),
          "an asset that isn't resolved: as written");
    const std::vector<Conversion> asset = conversions(VtValue(SdfAssetPath("./a.exr", "/show/a.exr")), names.Asset, names.String);
    CHECK(asset.size() == 2, "a resolved asset: two ways (%zu)", asset.size());
    CHECK(gives(labelled(asset, "As Written"), Fidelity::Lossless, std::string("./a.exr")), "As Written");
    CHECK(gives(labelled(asset, "Resolved"), Fidelity::Lossless, std::string("/show/a.exr")), "Resolved");
    CHECK(gives(only(VtValue(SdfAssetPath("./a.exr", "/show/a.exr")), names.Asset, names.AssetArray), Fidelity::Lossless,
                VtArray<SdfAssetPath>{SdfAssetPath("./a.exr", "/show/a.exr")}),
          "an asset keeps what it resolved to");
    CHECK(impossible(only(VtValue(std::string("//[")), names.String, names.PathExpression)), "text that is no path expression");
    CHECK(only(VtValue(std::string("/World//*")), names.String, names.PathExpression).fidelity == Fidelity::Lossless,
          "text that is a path expression");

    // From text.
    CHECK(gives(only(VtValue(std::string("0.5")), names.String, names.Float), Fidelity::Lossless, 0.5f), "\"0.5\" to float");
    CHECK(gives(only(VtValue(TfToken("7")), names.Token, names.Int), Fidelity::Lossless, 7), "\"7\" to int");
    CHECK(gives(only(VtValue(std::string("1 2 3")), names.String, names.Float3), Fidelity::Lossless, GfVec3f(1, 2, 3)),
          "\"1 2 3\" to float3");
    CHECK(gives(only(VtValue(std::string("True")), names.String, names.Bool), Fidelity::Lossless, true), "\"True\" to bool");
    const Conversion word = only(VtValue(std::string("abc")), names.String, names.Float);
    CHECK(impossible(word) && word.reason.find("abc") != std::string::npos, "a word to float: '%s'", word.reason.c_str());
    CHECK(impossible(only(VtValue(std::string("1 2")), names.String, names.Float3)), "two numbers to float3");

    // As text.
    CHECK(gives(only(VtValue(0.5f), names.Float, names.String), Fidelity::Lossless, std::string("0.5")), "float to string");
    CHECK(gives(only(VtValue(GfVec3f(1, 2, 3)), names.Float3, names.String), Fidelity::Lossless, std::string("(1, 2, 3)")),
          "float3 to string");
    CHECK(gives(only(VtValue(true), names.Bool, names.String), Fidelity::Lossless, std::string("true")), "bool to string");
    CHECK(impossible(only(VtValue(0.5), names.Double, names.Token)), "a number is no token");

    // valueAsText().
    CHECK(valueAsText(VtValue(0.1f)) == "0.1", "float: '%s'", valueAsText(VtValue(0.1f)).c_str());
    CHECK(valueAsText(VtValue(1.0 / 3.0)) == "0.3333333333333333", "double: '%s'", valueAsText(VtValue(1.0 / 3.0)).c_str());
    CHECK(valueAsText(VtValue(static_cast<unsigned char>(65))) == "65", "uchar is a number");
    CHECK(valueAsText(VtValue(GfQuatf(1, 2, 3, 4))) == "(1, 2, 3, 4)", "quaternion, real part first");
    CHECK(valueAsText(VtValue(GfMatrix2d(1.0))) == "((1, 0), (0, 1))", "matrix: '%s'", valueAsText(VtValue(GfMatrix2d(1.0))).c_str());
    CHECK(valueAsText(VtValue(std::string("a, b"))) == "a, b", "a string is itself");
    CHECK(valueAsText(VtValue(VtArray<int>{1, 2, 3})) == "[1, 2, 3]", "array");
    CHECK(valueAsText(VtValue(VtArray<std::string>{"a, b", "c\"d"})) == "[\"a, b\", \"c\\\"d\"]", "strings in an array are quoted");
    CHECK(valueAsText(VtValue()).empty(), "no value, no text");

    // valueFromText().
    CHECK(valueFromText("0.5", names.Float) == VtValue(0.5f), "float");
    CHECK(valueFromText(" +7 ", names.Int) == VtValue(7), "int with a sign and blanks");
    CHECK(valueFromText("3.0", names.Int) == VtValue(3), "a whole number written as a real");
    CHECK(valueFromText("3.5", names.Int).IsEmpty(), "3.5 is no int");
    CHECK(valueFromText("300", names.UChar).IsEmpty(), "300 is no uchar");
    CHECK(valueFromText("-1", names.UInt).IsEmpty(), "-1 is no uint");
    CHECK(valueFromText("9223372036854775807", names.Int64) == VtValue(std::numeric_limits<int64_t>::max()), "the largest int64");
    CHECK(valueFromText("18446744073709551615", names.UInt64) == VtValue(std::numeric_limits<uint64_t>::max()), "the largest uint64");
    CHECK(valueFromText("1e400", names.Double) == VtValue(std::numeric_limits<double>::infinity()), "past the largest double");
    CHECK(valueFromText("inf", names.Float) == VtValue(std::numeric_limits<float>::infinity()), "infinity");
    CHECK(valueFromText("1, 2, 3", names.Float3) == VtValue(GfVec3f(1, 2, 3)), "commas");
    CHECK(valueFromText("(1; 2; 3)", names.Color3f) == VtValue(GfVec3f(1, 2, 3)), "brackets and semicolons");
    CHECK(valueFromText("1 2", names.Float3).IsEmpty(), "too few numbers");
    CHECK(valueFromText("1 2 3 4", names.Float3).IsEmpty(), "too many numbers");
    CHECK(valueFromText("", names.Float).IsEmpty(), "nothing is no number");
    CHECK(valueFromText("TRUE", names.Bool) == VtValue(true) && valueFromText("0", names.Bool) == VtValue(false), "bools");
    CHECK(valueFromText("yes", names.Bool).IsEmpty(), "a word that is no bool");
    CHECK(valueFromText("@./a.exr@", names.Asset) == VtValue(SdfAssetPath("./a.exr")), "an asset as a layer writes it");
    CHECK(valueFromText(" a b ", names.String) == VtValue(std::string(" a b ")), "a string keeps its blanks");
    CHECK(valueFromText("1", names.Opaque).IsEmpty(), "opaque has no value");

    CHECK(valueFromText("[1, 2, 3]", names.IntArray) == VtValue(VtArray<int>{1, 2, 3}), "int array");
    CHECK(valueFromText("1\n2\n3", names.IntArray) == VtValue(VtArray<int>{1, 2, 3}), "one a line");
    CHECK(valueFromText("(1, 2, 3) (4, 5, 6)", names.Float3Array) == VtValue(VtArray<GfVec3f>{GfVec3f(1, 2, 3), GfVec3f(4, 5, 6)}),
          "vectors");
    CHECK(valueFromText("1 2 3 4", names.Float3Array).IsEmpty(), "numbers that don't fill the last vector");
    CHECK(valueFromText("[]", names.FloatArray) == VtValue(VtArray<float>()), "an empty array");
    CHECK(valueFromText("[\"a, b\", \"c\\\"d\"]", names.StringArray) == VtValue(VtArray<std::string>{"a, b", "c\"d"}), "quoted strings");
    CHECK(valueFromText("[a, b]", names.TokenArray) == VtValue(VtArray<TfToken>{TfToken("a"), TfToken("b")}), "bare tokens");
    CHECK(valueFromText("a\r\nb\r\n", names.TokenArray) == VtValue(VtArray<TfToken>{TfToken("a"), TfToken("b")}), "tokens, one a line");
    CHECK(valueFromText("[true, false, 1]", names.BoolArray) == VtValue(VtArray<bool>{true, false, true}), "bools");

    // A value's text reads back as the value, for every type and at the edges of the numbers.
    for (const SdfValueTypeName& type : canonicalValueTypes()) {
        const VtValue sample = sampleValue(type);
        if (sample.IsEmpty()) continue;
        const std::string text = valueAsText(sample);
        CHECK(valueFromText(text, type) == sample, "%s: '%s' reads back", type.GetAsToken().GetText(), text.c_str());
    }
    for (const float edge : {std::numeric_limits<float>::max(), std::numeric_limits<float>::denorm_min(), 0.1f, -1e-7f, 16777216.0f,
                             -std::numeric_limits<float>::infinity()}) {
        CHECK(valueFromText(valueAsText(VtValue(edge)), names.Float) == VtValue(edge), "float %g", edge);
    }
    for (const double edge : {std::numeric_limits<double>::max(), std::numeric_limits<double>::denorm_min(), 0.1 + 0.2, -1e-300}) {
        CHECK(valueFromText(valueAsText(VtValue(edge)), names.Double) == VtValue(edge), "double %g", edge);
    }
    const VtValue nan = valueFromText(valueAsText(VtValue(std::nan(""))), names.Double);
    CHECK(nan.IsHolding<double>() && std::isnan(nan.UncheckedGet<double>()), "not a number");
    const VtValue lowest(std::numeric_limits<int64_t>::lowest());
    CHECK(valueFromText(valueAsText(lowest), names.Int64) == lowest, "the lowest int64");
    CHECK(valueFromText(valueAsText(VtValue(GfHalf(65504.0f))), names.Half) == VtValue(GfHalf(65504.0f)), "the largest half");
}

// Between a value and an array, and array to array.
USDCC_TEST(value_convert_arrays) {
    const auto& names = *SdfValueTypeNames;

    CHECK(gives(only(VtValue(1.0f), names.Float, names.FloatArray), Fidelity::Lossless, VtArray<float>{1.0f}), "a value is an array of one");
    CHECK(gives(only(VtValue(1.0f), names.Float, names.DoubleArray), Fidelity::Lossless, VtArray<double>{1.0}),
          "and of another type");
    const Conversion one = only(VtValue(VtArray<float>{5.0f}), names.FloatArray, names.Float);
    CHECK(gives(one, Fidelity::Lossless, 5.0f) && one.label.empty(), "an array of one is a value");
    const Conversion first = only(VtValue(VtArray<float>{5.0f, 6.0f, 7.0f}), names.FloatArray, names.Double);
    CHECK(gives(first, Fidelity::Lossy, 5.0) && first.label == "First of 3", "a longer array: its first element ('%s')",
          first.label.c_str());
    const std::vector<Conversion> choice =
        conversions(VtValue(VtArray<GfVec3f>{GfVec3f(1, 2, 3), GfVec3f(4, 5, 6)}), names.Float3Array, names.Float);
    CHECK(gives(labelled(choice, "First of 2: Y"), Fidelity::Lossy, 2.0f), "a component of the first element");
    const Conversion empty = only(VtValue(VtArray<float>()), names.FloatArray, names.Float);
    CHECK(impossible(empty), "an empty array has no first element");

    CHECK(gives(only(VtValue(VtArray<int>{1, 2, 3}), names.IntArray, names.FloatArray), Fidelity::Lossless, VtArray<float>{1, 2, 3}),
          "int[] to float[]");
    CHECK(gives(only(VtValue(VtArray<double>{0.5, 0.1}), names.DoubleArray, names.FloatArray), Fidelity::Lossy,
                VtArray<float>{0.5f, 0.1f}),
          "one lossy element makes the array lossy");
    CHECK(gives(only(VtValue(VtArray<int>()), names.IntArray, names.FloatArray), Fidelity::Lossless, VtArray<float>()),
          "an empty array stays empty");
    CHECK(gives(only(VtValue(VtArray<float>{1, 2}), names.FloatArray, names.Float3Array), Fidelity::Lossless,
                VtArray<GfVec3f>{GfVec3f(1), GfVec3f(2)}),
          "float[] to float3[]");
    const Conversion words = only(VtValue(VtArray<std::string>{"1", "x"}), names.StringArray, names.IntArray);
    CHECK(impossible(words) && words.reason.find("\"x\"") != std::string::npos, "one element that isn't a number: '%s'",
          words.reason.c_str());
}

// What the target takes beyond its type.
USDCC_TEST(value_convert_limits) {
    const auto& names = *SdfValueTypeNames;

    ValueLimits range;
    range.hardRange = std::make_pair(0.0, 1.0);
    CHECK(gives(only(VtValue(0.5f), names.Float, names.Float, range), Fidelity::Same, 0.5f), "inside the range: the same value");
    CHECK(gives(only(VtValue(2.0f), names.Float, names.Float, range), Fidelity::Lossy, 1.0f), "past the range: clamped");
    CHECK(gives(only(VtValue(GfVec3f(2, 0.5f, -1)), names.Float3, names.Color3f, range), Fidelity::Lossy, GfVec3f(1, 0.5f, 0)),
          "each component is clamped");
    CHECK(gives(only(VtValue(5), names.Int, names.Double, range), Fidelity::Lossy, 1.0), "a converted value too");
    CHECK(gives(only(VtValue(std::string("x")), names.String, names.String, range), Fidelity::Same, std::string("x")),
          "a range means nothing to a string");

    ValueLimits options;
    options.intOptions = {0, 1, 2};
    CHECK(gives(only(VtValue(1), names.Int, names.Int, options), Fidelity::Same, 1), "one of the int's values");
    CHECK(impossible(only(VtValue(5), names.Int, names.Int, options)), "none of the int's values");
    CHECK(gives(only(VtValue(2.0), names.Double, names.Int, options), Fidelity::Lossless, 2), "a double that is one of them");
    CHECK(impossible(only(VtValue(7.0), names.Double, names.Int, options)), "a double that is none of them");
    CHECK(gives(only(VtValue(5), names.Int, names.Float, options), Fidelity::Lossless, 5.0f), "they mean nothing to a float");

    ValueLimits tokens;
    tokens.allowedTokens = {TfToken("none"), TfToken("vertex")};
    CHECK(gives(only(VtValue(TfToken("vertex")), names.Token, names.Token, tokens), Fidelity::Same, TfToken("vertex")),
          "an allowed token");
    const Conversion refused = only(VtValue(TfToken("uniform")), names.Token, names.Token, tokens);
    CHECK(impossible(refused) && refused.reason.find("uniform") != std::string::npos, "a token that isn't allowed: '%s'",
          refused.reason.c_str());
    CHECK(gives(only(VtValue(std::string("none")), names.String, names.Token, tokens), Fidelity::Lossless, TfToken("none")),
          "a string that is an allowed token");
    CHECK(impossible(only(VtValue(std::string("None")), names.String, names.Token, tokens)), "a string that isn't");
    CHECK(impossible(only(VtValue(VtArray<TfToken>{TfToken("none"), TfToken("x")}), names.TokenArray, names.TokenArray, tokens)),
          "an array with one that isn't");
}

// Colors of two color spaces (docs/done/VALUE_CLIPBOARD.md §5.1): both ways, the converted one
// first.
USDCC_TEST(value_convert_color_spaces) {
    const auto& names = *SdfValueTypeNames;
    const GfVec3f copied(0.5f, 0.3f, 0.1f);
    const GfColorSpace ap1(GfColorSpaceNames->LinearAP1);
    const GfColorSpace rec709(GfColorSpaceNames->LinearRec709);
    const GfVec3f converted = GfColor(GfColor(copied, ap1), rec709).GetRGB();

    ValueLimits spaces;
    spaces.sourceColorSpace = GfColorSpaceNames->LinearAP1;  // and no target: the working space
    std::vector<Conversion> ways = conversions(VtValue(copied), names.Color3f, names.Color3f, spaces);
    CHECK(ways.size() == 2, "two ways for two spaces: %zu", ways.size());
    if (ways.size() == 2) {
        CHECK(ways[0].label == "Converted to lin_rec709_scene" && ways[0].fidelity == Fidelity::Lossless, "the converted one first: '%s' %s",
              ways[0].label.c_str(), fidelityName(ways[0].fidelity));
        CHECK(ways[0].value.IsHolding<GfVec3f>() && GfIsClose(ways[0].value.Get<GfVec3f>(), converted, 1e-5),
              "the same color in the target's space");
        CHECK(!GfIsClose(converted, copied, 1e-3), "which is other numbers");
        CHECK(ways[1].label == "Numbers as They Are (lin_ap1_scene)" && ways[1].fidelity == Fidelity::Same, "then the numbers: '%s' %s",
              ways[1].label.c_str(), fidelityName(ways[1].fidelity));
        CHECK(ways[1].value.IsHolding<GfVec3f>() && ways[1].value.Get<GfVec3f>() == copied, "as they are");
    }

    // One way when there is nothing to convert between.
    ValueLimits same;
    same.sourceColorSpace = GfColorSpaceNames->LinearRec709;
    CHECK(gives(only(VtValue(copied), names.Color3f, names.Color3f, same), Fidelity::Same, copied), "the working space named: the same space");
    ValueLimits raw = spaces;
    raw.targetColorSpace = GfColorSpaceNames->Raw;
    CHECK(gives(only(VtValue(copied), names.Color3f, names.Color3f, raw), Fidelity::Same, copied), "raw is no color space to convert to");
    ValueLimits unknown = spaces;
    unknown.sourceColorSpace = TfToken("my_studio_space");
    CHECK(gives(only(VtValue(copied), names.Color3f, names.Color3f, unknown), Fidelity::Same, copied), "nor is a name OpenUSD doesn't know");
    CHECK(gives(only(VtValue(copied), names.Float3, names.Color3f, spaces), Fidelity::Same, copied), "a float3 has no space to convert from");

    // With another conversion: both ways converted that way too, the alpha left alone.
    ways = conversions(VtValue(copied), names.Color3f, names.Color4f, spaces);
    CHECK(ways.size() == 2 && ways[0].value.IsHolding<GfVec4f>() && ways[1].value.IsHolding<GfVec4f>(), "a color3f onto a color4f: %zu ways",
          ways.size());
    if (ways.size() == 2 && ways[0].value.IsHolding<GfVec4f>() && ways[1].value.IsHolding<GfVec4f>()) {
        const GfVec4f first = ways[0].value.Get<GfVec4f>();
        CHECK(GfIsClose(GfVec3f(first[0], first[1], first[2]), converted, 1e-5) && first[3] == 1.0f, "converted, alpha 1");
        CHECK(ways[1].value.Get<GfVec4f>() == GfVec4f(copied[0], copied[1], copied[2], 1.0f), "and the numbers, alpha 1");
    }

    // An array: each color.
    const VtArray<GfVec3f> colors{copied, GfVec3f(1, 1, 1)};
    ways = conversions(VtValue(colors), names.Color3fArray, names.Color3fArray, spaces);
    CHECK(ways.size() == 2 && ways[0].value.IsHolding<VtArray<GfVec3f>>(), "an array has both ways too");
    if (ways.size() == 2 && ways[0].value.IsHolding<VtArray<GfVec3f>>()) {
        const VtArray<GfVec3f> first = ways[0].value.Get<VtArray<GfVec3f>>();
        CHECK(first.size() == 2 && GfIsClose(first[0], converted, 1e-5), "each element converted");
        CHECK(ways[1].value.Get<VtArray<GfVec3f>>() == colors, "or left as it is");
    }
}
