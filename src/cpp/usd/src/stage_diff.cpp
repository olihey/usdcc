#include "usdcc/usd/stage_diff.h"

#include <pxr/base/gf/half.h>
#include <pxr/base/gf/matrix2d.h>
#include <pxr/base/gf/matrix3d.h>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/quatd.h>
#include <pxr/base/gf/quatf.h>
#include <pxr/base/gf/quath.h>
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
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/pcp/layerStack.h>
#include <pxr/usd/pcp/node.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/layerOffset.h>
#include <pxr/usd/sdf/listOp.h>
#include <pxr/usd/sdf/payload.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/modelAPI.h>
#include <pxr/usd/usd/primCompositionQuery.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/relationship.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/variantSets.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd::diff {

namespace {

// ---------------------------------------------------------------------------------------------
// Values as numbers, for the tolerance and for arrays' largest difference.

struct Numbers {
    std::vector<double> values;
    size_t components = 1;  // per element
    bool array = false;
    size_t elements() const { return components ? values.size() / components : 0; }
};

void flatten(double v, std::vector<double>& out) { out.push_back(v); }
void flatten(float v, std::vector<double>& out) { out.push_back(v); }
void flatten(GfHalf v, std::vector<double>& out) { out.push_back(float(v)); }
void flatten(int v, std::vector<double>& out) { out.push_back(v); }
void flatten(unsigned int v, std::vector<double>& out) { out.push_back(v); }
void flatten(int64_t v, std::vector<double>& out) { out.push_back(double(v)); }
void flatten(uint64_t v, std::vector<double>& out) { out.push_back(double(v)); }
void flatten(unsigned char v, std::vector<double>& out) { out.push_back(v); }
void flatten(bool v, std::vector<double>& out) { out.push_back(v ? 1.0 : 0.0); }

template <typename Vec>
auto flatten(const Vec& v, std::vector<double>& out) -> decltype(Vec::dimension, void()) {
    for (size_t i = 0; i < Vec::dimension; ++i) out.push_back(double(v[i]));
}

template <typename Quat>
auto flatten(const Quat& q, std::vector<double>& out) -> decltype(q.GetImaginary(), void()) {
    out.push_back(double(q.GetReal()));
    flatten(q.GetImaginary(), out);
}

template <typename Matrix>
auto flatten(const Matrix& m, std::vector<double>& out) -> decltype(Matrix::numRows, void()) {
    for (size_t r = 0; r < Matrix::numRows; ++r) {
        for (size_t c = 0; c < Matrix::numColumns; ++c) out.push_back(m[r][c]);
    }
}

template <typename T>
bool asNumbers(const VtValue& value, size_t components, Numbers& out) {
    if (value.IsHolding<T>()) {
        out.components = components;
        flatten(value.UncheckedGet<T>(), out.values);
        return true;
    }
    if (value.IsHolding<VtArray<T>>()) {
        const VtArray<T>& array = value.UncheckedGet<VtArray<T>>();
        out.components = components;
        out.array = true;
        out.values.reserve(array.size() * components);
        for (const T& element : array) flatten(element, out.values);
        return true;
    }
    return false;
}

std::optional<Numbers> numbers(const VtValue& value) {
    Numbers n;
    if (asNumbers<double>(value, 1, n) || asNumbers<float>(value, 1, n) || asNumbers<GfHalf>(value, 1, n) ||
        asNumbers<int>(value, 1, n) || asNumbers<unsigned int>(value, 1, n) || asNumbers<int64_t>(value, 1, n) ||
        asNumbers<uint64_t>(value, 1, n) || asNumbers<unsigned char>(value, 1, n) || asNumbers<bool>(value, 1, n) ||
        asNumbers<GfVec2d>(value, 2, n) || asNumbers<GfVec2f>(value, 2, n) || asNumbers<GfVec2h>(value, 2, n) ||
        asNumbers<GfVec2i>(value, 2, n) || asNumbers<GfVec3d>(value, 3, n) || asNumbers<GfVec3f>(value, 3, n) ||
        asNumbers<GfVec3h>(value, 3, n) || asNumbers<GfVec3i>(value, 3, n) || asNumbers<GfVec4d>(value, 4, n) ||
        asNumbers<GfVec4f>(value, 4, n) || asNumbers<GfVec4h>(value, 4, n) || asNumbers<GfVec4i>(value, 4, n) ||
        asNumbers<GfQuatd>(value, 4, n) || asNumbers<GfQuatf>(value, 4, n) || asNumbers<GfQuath>(value, 4, n) ||
        asNumbers<GfMatrix2d>(value, 4, n) || asNumbers<GfMatrix3d>(value, 9, n) || asNumbers<GfMatrix4d>(value, 16, n)) {
        return n;
    }
    return std::nullopt;
}

// The length of the difference between element `i` of `a` and of `b`.
double elementDelta(const Numbers& a, const Numbers& b, size_t i) {
    double sum = 0.0;
    for (size_t c = 0; c < a.components; ++c) {
        const double d = a.values[i * a.components + c] - b.values[i * a.components + c];
        sum += d * d;
    }
    return std::sqrt(sum);
}

bool equal(const VtValue& a, const VtValue& b, double tolerance) {
    if (tolerance > 0.0 && a.GetType() == b.GetType()) {
        const std::optional<Numbers> na = numbers(a);
        const std::optional<Numbers> nb = numbers(b);
        if (na && nb && na->values.size() == nb->values.size()) {
            for (size_t i = 0; i < na->values.size(); ++i) {
                if (!(std::abs(na->values[i] - nb->values[i]) <= tolerance)) return false;
            }
            return true;
        }
    }
    return a == b;
}

// Elements of an array that differ, for the arrays numbers() doesn't take.
template <typename T>
bool countArray(const VtValue& a, const VtValue& b, ArraySummary& summary) {
    if (!a.IsHolding<VtArray<T>>() || !b.IsHolding<VtArray<T>>()) return false;
    const VtArray<T>& x = a.UncheckedGet<VtArray<T>>();
    const VtArray<T>& y = b.UncheckedGet<VtArray<T>>();
    for (size_t i = 0; i < x.size(); ++i) {
        if (x[i] == y[i]) continue;
        if (!summary.firstIndex) summary.firstIndex = i;
        ++summary.changed;
    }
    return true;
}

ArraySummary summariseArrays(const VtValue& a, const VtValue& b, double tolerance) {
    ArraySummary summary;
    summary.oldLength = a.IsEmpty() ? 0 : a.GetArraySize();
    summary.newLength = b.IsEmpty() ? 0 : b.GetArraySize();
    if (a.IsEmpty() || b.IsEmpty() || summary.oldLength != summary.newLength || a.GetType() != b.GetType()) return summary;
    const std::optional<Numbers> na = numbers(a);
    const std::optional<Numbers> nb = numbers(b);
    if (na && nb && na->values.size() == nb->values.size()) {
        double largest = 0.0;
        for (size_t i = 0; i < na->elements(); ++i) {
            const double delta = elementDelta(*na, *nb, i);
            if (tolerance > 0.0 ? !(delta <= tolerance) : delta != 0.0 || std::isnan(delta)) {
                if (!summary.firstIndex) summary.firstIndex = i;
                ++summary.changed;
                largest = std::max(largest, delta);
            }
        }
        if (summary.changed) summary.maxDelta = largest;
        return summary;
    }
    countArray<TfToken>(a, b, summary) || countArray<std::string>(a, b, summary) || countArray<SdfAssetPath>(a, b, summary);
    return summary;
}

bool summarised(const VtValue& value) { return !value.IsEmpty() && value.IsArrayValued() && value.GetArraySize() > kArrayValuesShown; }

// ---------------------------------------------------------------------------------------------
// Text.

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            default: out += c;
        }
    }
    return out + "\"";
}

template <typename T, typename Format>
bool arrayText(const VtValue& value, const Format& format, std::string& out) {
    if (!value.IsHolding<VtArray<T>>()) return false;
    out = "[";
    bool first = true;
    for (const T& element : value.UncheckedGet<VtArray<T>>()) {
        if (!first) out += ", ";
        first = false;
        out += format(element);
    }
    out += "]";
    return true;
}

std::string withCommas(size_t n) {
    std::string digits = std::to_string(n);
    for (int i = int(digits.size()) - 3; i > 0; i -= 3) digits.insert(size_t(i), ",");
    return digits;
}

std::string shortNumber(double v) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.6g", v);
    return buffer;
}

// A time as a frame: 12, 12.5.
std::string frameText(double t) {
    if (t == std::floor(t) && std::abs(t) < 1e15) return std::to_string(int64_t(t));
    return shortNumber(t);
}

// "10-12, 40": runs of whole frames joined; at most `most` runs, then "...".
std::string framesText(std::vector<double> times, size_t most = 8) {
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    std::string out;
    size_t runs = 0;
    for (size_t i = 0; i < times.size();) {
        size_t j = i;
        while (j + 1 < times.size() && times[j] == std::floor(times[j]) && times[j + 1] == times[j] + 1.0) ++j;
        if (runs == most) {
            out += ", ...";
            break;
        }
        if (runs) out += ", ";
        out += frameText(times[i]);
        if (j > i) out += "-" + frameText(times[j]);
        ++runs;
        i = j + 1;
    }
    return out;
}

std::string fieldLabel(const std::string& field) {
    if (field == "timeSamples") return "time samples";
    if (field == "primChildren") return "order of children";
    if (field == "properties") return "order of properties";
    if (field.rfind("variant:", 0) == 0) return "variant " + field.substr(8);
    return field;
}

// ---------------------------------------------------------------------------------------------
// JSON.

std::string jsonString(const std::string& text) {
    std::string out = "\"";
    for (const unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
                    out += buffer;
                } else {
                    out += char(c);
                }
        }
    }
    return out + "\"";
}

std::string jsonNumber(double v) {
    if (!std::isfinite(v)) return "null";
    char buffer[32];
    const auto result = std::to_chars(buffer, buffer + sizeof buffer, v);
    return std::string(buffer, result.ptr);
}

constexpr size_t kJsonTimesShown = 1000;

std::string jsonTimes(const std::vector<double>& times) {
    std::string out = "[";
    for (size_t i = 0; i < times.size() && i < kJsonTimesShown; ++i) {
        if (i) out += ",";
        out += jsonNumber(times[i]);
    }
    return out + "]";
}

std::string jsonStrings(const std::vector<std::string>& items) {
    std::string out = "[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) out += ",";
        out += jsonString(items[i]);
    }
    return out + "]";
}

// ---------------------------------------------------------------------------------------------
// Reading prims.

std::string specifierText(SdfSpecifier specifier) {
    switch (specifier) {
        case SdfSpecifierDef: return "def";
        case SdfSpecifierOver: return "over";
        case SdfSpecifierClass: return "class";
        default: return "";
    }
}

std::string boolText(bool v) { return v ? "true" : "false"; }

std::optional<VtValue> authoredMetadata(const UsdObject& object, const TfToken& key) {
    if (!object.HasAuthoredMetadata(key)) return std::nullopt;
    VtValue value;
    if (!object.GetMetadata(key, &value)) return std::nullopt;
    return value;
}

// The prim's composition arcs of each kind: `</path>` for one into the stage's own layers,
// `@layer@</path>` for one into another file.
std::map<std::string, std::set<std::string>> arcs(const UsdPrim& prim) {
    std::map<std::string, std::set<std::string>> out;
    if (!prim || prim.IsPseudoRoot() || prim.IsInstanceProxy()) return out;
    UsdPrimCompositionQuery query(prim);
    const SdfLayerHandle root = prim.GetStage()->GetRootLayer();
    for (const UsdPrimCompositionQueryArc& arc : query.GetCompositionArcs()) {
        if (arc.IsImplicit() || arc.IsAncestral()) continue;
        const char* kind = nullptr;
        switch (arc.GetArcType()) {
            case PcpArcTypeReference: kind = "references"; break;
            case PcpArcTypePayload: kind = "payloads"; break;
            case PcpArcTypeInherit: kind = "inherits"; break;
            case PcpArcTypeSpecialize: kind = "specializes"; break;
            default: continue;
        }
        const PcpNodeRef node = arc.GetTargetNode();
        std::string target = "<" + node.GetPath().GetString() + ">";
        const PcpLayerStackRefPtr layers = node.GetLayerStack();
        const SdfLayerHandle layer = layers ? layers->GetIdentifier().rootLayer : SdfLayerHandle();
        if (layer && layer != root) target = "@" + layer->GetIdentifier() + "@" + target;
        out[kind].insert(target);
    }
    return out;
}

std::vector<std::pair<std::string, UsdPrim>> children(const UsdPrim& prim, bool instances) {
    std::vector<std::pair<std::string, UsdPrim>> out;
    if (!prim) return out;
    const Usd_PrimFlagsPredicate predicate =
        instances ? UsdTraverseInstanceProxies(UsdPrimAllPrimsPredicate) : Usd_PrimFlagsPredicate(UsdPrimAllPrimsPredicate);
    for (const UsdPrim& child : prim.GetFilteredChildren(predicate)) out.emplace_back(child.GetName().GetString(), child);
    std::sort(out.begin(), out.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    return out;
}

size_t countBelow(const UsdPrim& prim, bool instances) {
    const Usd_PrimFlagsPredicate predicate =
        instances ? UsdTraverseInstanceProxies(UsdPrimAllPrimsPredicate) : Usd_PrimFlagsPredicate(UsdPrimAllPrimsPredicate);
    size_t n = 0;
    for (const UsdPrim& descendant : UsdPrimRange(prim, predicate)) {
        if (descendant != prim) ++n;
    }
    return n;
}

std::string propertyType(const UsdProperty& property) {
    if (const UsdAttribute attribute = property.As<UsdAttribute>()) return attribute.GetTypeName().GetAsToken().GetString();
    return "rel";
}

std::vector<std::string> pathStrings(const SdfPathVector& paths) {
    std::vector<std::string> out;
    for (const SdfPath& path : paths) out.push_back("<" + path.GetString() + ">");
    return out;
}

const TfToken& stageFields(size_t i) {
    static const TfToken fields[] = {TfToken("defaultPrim"), TfToken("upAxis"), TfToken("metersPerUnit"),
                                     TfToken("startTimeCode"), TfToken("endTimeCode"), TfToken("timeCodesPerSecond"),
                                     TfToken("framesPerSecond")};
    return fields[i];
}
constexpr size_t kStageFields = 7;

// ---------------------------------------------------------------------------------------------
// Specs, comparing layers.

bool isChildrenField(const TfToken& field) {
    static const std::set<TfToken> fields = {
        SdfChildrenKeys->ConnectionChildren, SdfChildrenKeys->ExpressionChildren, SdfChildrenKeys->MapperArgChildren,
        SdfChildrenKeys->MapperChildren, SdfChildrenKeys->PrimChildren, SdfChildrenKeys->PropertyChildren,
        SdfChildrenKeys->RelationshipTargetChildren, SdfChildrenKeys->VariantChildren, SdfChildrenKeys->VariantSetChildren};
    return fields.count(field) > 0;
}

std::string offsetText(const SdfLayerOffset& offset) {
    if (offset.IsIdentity()) return {};
    std::string out = " (offset = " + shortNumber(offset.GetOffset());
    if (offset.GetScale() != 1.0) out += "; scale = " + shortNumber(offset.GetScale());
    return out + ")";
}

std::string itemText(const SdfReference& r) {
    std::string out = r.GetAssetPath().empty() ? std::string() : "@" + r.GetAssetPath() + "@";
    if (!r.GetPrimPath().IsEmpty()) out += "<" + r.GetPrimPath().GetString() + ">";
    return out + offsetText(r.GetLayerOffset());
}
std::string itemText(const SdfPayload& p) {
    std::string out = p.GetAssetPath().empty() ? std::string() : "@" + p.GetAssetPath() + "@";
    if (!p.GetPrimPath().IsEmpty()) out += "<" + p.GetPrimPath().GetString() + ">";
    return out + offsetText(p.GetLayerOffset());
}
std::string itemText(const SdfPath& path) { return "<" + path.GetString() + ">"; }
std::string itemText(const TfToken& token) { return token.GetString(); }
std::string itemText(const std::string& text) { return quoted(text); }

// A list op as its items, each after what it does: "prepend </A>", "explicit @b.usda@".
template <typename T>
bool listOpItems(const VtValue& value, std::vector<std::string>& out) {
    if (!value.IsHolding<SdfListOp<T>>()) return false;
    const SdfListOp<T>& op = value.UncheckedGet<SdfListOp<T>>();
    auto add = [&out](const char* what, const std::vector<T>& items) {
        for (const T& item : items) out.push_back(std::string(what) + " " + itemText(item));
    };
    if (op.IsExplicit()) {
        add("explicit", op.GetExplicitItems());
    } else {
        add("prepend", op.GetPrependedItems());
        add("append", op.GetAppendedItems());
        add("delete", op.GetDeletedItems());
        add("add", op.GetAddedItems());
        add("reorder", op.GetOrderedItems());
    }
    return true;
}

// The items of a list field (a list op, or the sublayers), in order; nothing for any other.
std::optional<std::vector<std::string>> listItems(const TfToken& field, const VtValue& value) {
    std::vector<std::string> out;
    if (value.IsEmpty()) return out;
    if (listOpItems<SdfReference>(value, out) || listOpItems<SdfPayload>(value, out) || listOpItems<SdfPath>(value, out) ||
        listOpItems<TfToken>(value, out) || listOpItems<std::string>(value, out)) {
        return out;
    }
    if (field == SdfFieldKeys->SubLayers && value.IsHolding<std::vector<std::string>>()) {
        for (const std::string& layer : value.UncheckedGet<std::vector<std::string>>()) out.push_back("@" + layer + "@");
        return out;
    }
    return std::nullopt;
}

// A field's value as USDA writes it, for the Sdf types usdaText() doesn't know.
std::string specValueText(const VtValue& value) {
    if (value.IsHolding<SdfSpecifier>()) return specifierText(value.UncheckedGet<SdfSpecifier>());
    if (value.IsHolding<SdfVariability>()) return value.UncheckedGet<SdfVariability>() == SdfVariabilityUniform ? "uniform" : "varying";
    if (value.IsHolding<TfTokenVector>()) {
        std::vector<std::string> parts;
        for (const TfToken& token : value.UncheckedGet<TfTokenVector>()) parts.push_back(quoted(token.GetString()));
        return "[" + TfStringJoin(parts, ", ") + "]";
    }
    if (value.IsHolding<std::vector<std::string>>()) {
        std::vector<std::string> parts;
        for (const std::string& text : value.UncheckedGet<std::vector<std::string>>()) parts.push_back(quoted(text));
        return "[" + TfStringJoin(parts, ", ") + "]";
    }
    if (value.IsHolding<SdfLayerOffsetVector>()) {
        std::vector<std::string> parts;
        for (const SdfLayerOffset& offset : value.UncheckedGet<SdfLayerOffsetVector>()) {
            parts.push_back("(" + shortNumber(offset.GetOffset()) + ", " + shortNumber(offset.GetScale()) + ")");
        }
        return "[" + TfStringJoin(parts, ", ") + "]";
    }
    return usdaText(value);
}

bool allIdentity(const VtValue& offsets) {
    if (!offsets.IsHolding<SdfLayerOffsetVector>()) return offsets.IsEmpty();
    const SdfLayerOffsetVector& all = offsets.UncheckedGet<SdfLayerOffsetVector>();
    return std::all_of(all.begin(), all.end(), [](const SdfLayerOffset& offset) { return offset.IsIdentity(); });
}

bool isPrimOrVariantSpec(const SdfLayerHandle& layer, const SdfPath& path) {
    const SdfSpecType type = layer->GetSpecType(path);
    return type == SdfSpecTypePrim || type == SdfSpecTypeVariant;
}

// Prim and variant specs below `path`.
size_t countSpecsBelow(const SdfLayerHandle& layer, const SdfPath& path) {
    size_t n = 0;
    layer->Traverse(path, [&](const SdfPath& each) {
        if (each != path && isPrimOrVariantSpec(layer, each)) ++n;
    });
    return n;
}

TfTokenVector tokens(const SdfLayerHandle& layer, const SdfPath& path, const TfToken& field) {
    const VtValue value = layer->GetField(path, field);
    return value.IsHolding<TfTokenVector>() ? value.UncheckedGet<TfTokenVector>() : TfTokenVector();
}

}  // namespace

// -------------------------------------------------------------------------------------------------

const char* kindId(ChangeKind kind) {
    switch (kind) {
        case ChangeKind::Added: return "added";
        case ChangeKind::Removed: return "removed";
        default: return "changed";
    }
}

std::string usdaText(const VtValue& value) {
    if (value.IsEmpty()) return {};
    if (value.IsHolding<bool>()) return boolText(value.UncheckedGet<bool>());
    if (value.IsHolding<TfToken>()) return quoted(value.UncheckedGet<TfToken>().GetString());
    if (value.IsHolding<std::string>()) return quoted(value.UncheckedGet<std::string>());
    if (value.IsHolding<SdfAssetPath>()) return "@" + value.UncheckedGet<SdfAssetPath>().GetAssetPath() + "@";
    std::string out;
    if (arrayText<TfToken>(value, [](const TfToken& t) { return quoted(t.GetString()); }, out) || arrayText<std::string>(value, [](const std::string& s) { return quoted(s); }, out) || arrayText<SdfAssetPath>(value, [](const SdfAssetPath& p) { return "@" + p.GetAssetPath() + "@"; }, out) || arrayText<bool>(value, [](bool b) { return boolText(b); }, out)) {
        return out;
    }
    return TfStringify(value);
}

// -------------------------------------------------------------------------------------------------

StageDiff::StageDiff(UsdStageRefPtr a, UsdStageRefPtr b, Options options, SdfPath root)
    : m_a(std::move(a)), m_b(std::move(b)), m_options(options) {
    if (!m_a || !m_b) return;
    if (root.IsEmpty()) root = SdfPath::AbsoluteRootPath();
    if (m_options.layers) {
        m_layerA = m_a->GetRootLayer();
        m_layerB = m_b->GetRootLayer();
        startLayers(root);
        return;
    }
    const UsdPrim pa = m_a->GetPrimAtPath(root);
    const UsdPrim pb = m_b->GetPrimAtPath(root);
    for (const UsdPrim& prim : {pa, pb}) {
        if (prim) m_estimated = std::max(m_estimated, countBelow(prim, m_options.instances) + 1);
    }
    if (root.IsAbsoluteRootPath()) compareStage();
    if (pa || pb) m_stack.push_back({pa, pb});
}

StageDiff::StageDiff(SdfLayerHandle a, SdfLayerHandle b, Options options, SdfPath root)
    : m_options(options), m_layerA(std::move(a)), m_layerB(std::move(b)) {
    m_options.layers = true;
    if (!m_layerA || !m_layerB) return;
    startLayers(root.IsEmpty() ? SdfPath::AbsoluteRootPath() : root);
}

StageDiff::~StageDiff() = default;

void StageDiff::startLayers(const SdfPath& root) {
    for (const SdfLayerHandle& layer : {m_layerA, m_layerB}) {
        if (layer->HasSpec(root)) m_estimated = std::max(m_estimated, countSpecsBelow(layer, root) + 1);
    }
    if (m_layerA->HasSpec(root) || m_layerB->HasSpec(root)) m_specs.push_back(root);
}

bool StageDiff::isDone() const { return m_stack.empty() && m_specs.empty(); }

void StageDiff::cancel() {
    if (!isDone()) m_summary.cancelled = true;
    m_stack.clear();
    m_specs.clear();
}

bool StageDiff::step(double milliseconds) {
    const auto start = std::chrono::steady_clock::now();
    while (!isDone()) {
        if (!m_specs.empty()) {
            const SdfPath path = m_specs.back();
            m_specs.pop_back();
            compareSpec(path);
        } else {
            const Pair pair = m_stack.back();
            m_stack.pop_back();
            comparePair(pair);
        }
        ++m_compared;
        if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() >= milliseconds) break;
    }
    return !isDone();
}

void StageDiff::runAll() {
    while (step(1000.0)) {
    }
}

void StageDiff::add(Change change) {
    if (m_options.maxChanges && m_changes.size() >= m_options.maxChanges) {
        m_summary.truncated = true;
        m_stack.clear();
        m_specs.clear();
        return;
    }
    const SdfPath& path = change.path;
    if (path.IsAbsoluteRootPath()) {
        ++m_summary.stageChanged;
    } else if (change.field == "prim") {
        ++(change.kind == ChangeKind::Added ? m_summary.primsAdded : m_summary.primsRemoved);
    } else {
        const SdfPath prim = path.GetPrimOrPrimVariantSelectionPath();
        if (path.IsPropertyPath() && path != m_lastProperty) {
            ++m_summary.propertiesChanged;
            m_lastProperty = path;
        }
        if (prim != m_lastPrim) {
            ++m_summary.primsChanged;
            m_lastPrim = prim;
        }
    }
    m_changes.push_back(std::move(change));
}

void StageDiff::compareStage() {
    auto read = [](const UsdStageRefPtr& stage, const TfToken& key) -> std::optional<VtValue> {
        VtValue value;
        if (!stage->HasAuthoredMetadata(key) || !stage->GetMetadata(key, &value)) return std::nullopt;
        return value;
    };
    for (size_t i = 0; i < kStageFields; ++i) {
        const TfToken& key = stageFields(i);
        const std::optional<VtValue> va = read(m_a, key);
        const std::optional<VtValue> vb = read(m_b, key);
        if (!va && !vb) continue;
        if (va && vb && equal(*va, *vb, m_options.tolerance)) continue;
        Change change;
        change.kind = !va ? ChangeKind::Added : !vb ? ChangeKind::Removed
                                                    : ChangeKind::Changed;
        change.path = SdfPath::AbsoluteRootPath();
        change.field = key.GetString();
        const VtValue& any = va ? *va : *vb;
        change.type = any.IsHolding<TfToken>() ? "token" : any.IsHolding<double>() ? "double"
                                                                                   : "";
        if (va) change.oldValue = usdaText(*va);
        if (vb) change.newValue = usdaText(*vb);
        add(std::move(change));
    }
}

void StageDiff::comparePair(const Pair& pair) {
    const UsdPrim& a = pair.a;
    const UsdPrim& b = pair.b;
    if (!a || !b) {
        const UsdPrim& prim = a ? a : b;
        Change change;
        change.kind = a ? ChangeKind::Removed : ChangeKind::Added;
        change.path = prim.GetPath();
        change.field = "prim";
        change.type = prim.GetTypeName().GetString();
        change.below = countBelow(prim, m_options.instances);
        add(std::move(change));
        return;
    }

    const SdfPath path = a.GetPath();
    if (!a.IsPseudoRoot()) {
        auto text = [&](const std::string& field, const std::string& type, const std::string& va, const std::string& vb) {
            if (va == vb) return;
            Change change;
            change.kind = va.empty() ? ChangeKind::Added : vb.empty() ? ChangeKind::Removed
                                                                      : ChangeKind::Changed;
            change.path = path;
            change.field = field;
            change.type = type;
            change.oldValue = va;
            change.newValue = vb;
            add(std::move(change));
        };
        auto list = [&](const std::string& field, const std::set<std::string>& la, const std::set<std::string>& lb) {
            ListSummary summary;
            std::set_difference(lb.begin(), lb.end(), la.begin(), la.end(), std::back_inserter(summary.added));
            std::set_difference(la.begin(), la.end(), lb.begin(), lb.end(), std::back_inserter(summary.removed));
            if (summary.added.empty() && summary.removed.empty()) return;
            Change change;
            change.kind = la.empty() ? ChangeKind::Added : lb.empty() ? ChangeKind::Removed
                                                                      : ChangeKind::Changed;
            change.path = path;
            change.field = field;
            change.list = std::move(summary);
            add(std::move(change));
        };

        // Fields in alphabetical order, so that the output reads the same every time.
        const TfTokenVector& schemasA = a.GetAppliedSchemas();
        const TfTokenVector& schemasB = b.GetAppliedSchemas();
        std::set<std::string> sa, sb;
        for (const TfToken& t : schemasA) sa.insert(t.GetString());
        for (const TfToken& t : schemasB) sb.insert(t.GetString());
        text("active", "bool", boolText(a.IsActive()), boolText(b.IsActive()));
        list("apiSchemas", sa, sb);

        std::map<std::string, std::set<std::string>> arcsA = arcs(a);
        std::map<std::string, std::set<std::string>> arcsB = arcs(b);
        auto metadata = [&](const char* name) {
            const TfToken key(name);
            const std::optional<VtValue> va = authoredMetadata(a, key);
            const std::optional<VtValue> vb = authoredMetadata(b, key);
            if (!va && !vb) return;
            if (va && vb && equal(*va, *vb, m_options.tolerance)) return;
            text(name, "", va ? usdaText(*va) : std::string(), vb ? usdaText(*vb) : std::string());
        };
        metadata("assetInfo");
        metadata("customData");
        metadata("documentation");
        metadata("hidden");
        list("inherits", arcsA["inherits"], arcsB["inherits"]);
        text("instanceable", "bool", boolText(a.IsInstanceable()), boolText(b.IsInstanceable()));
        TfToken kindA, kindB;
        UsdModelAPI(a).GetKind(&kindA);
        UsdModelAPI(b).GetKind(&kindB);
        text("kind", "token", kindA.IsEmpty() ? std::string() : usdaText(VtValue(kindA)),
             kindB.IsEmpty() ? std::string() : usdaText(VtValue(kindB)));
        list("payloads", arcsA["payloads"], arcsB["payloads"]);
        list("references", arcsA["references"], arcsB["references"]);
        list("specializes", arcsA["specializes"], arcsB["specializes"]);
        text("specifier", "", specifierText(a.GetSpecifier()), specifierText(b.GetSpecifier()));
        text("typeName", "token", a.GetTypeName().IsEmpty() ? std::string() : usdaText(VtValue(a.GetTypeName())),
             b.GetTypeName().IsEmpty() ? std::string() : usdaText(VtValue(b.GetTypeName())));

        std::set<std::string> sets;
        for (const std::string& name : a.GetVariantSets().GetNames()) sets.insert(name);
        for (const std::string& name : b.GetVariantSets().GetNames()) sets.insert(name);
        for (const std::string& name : sets) {
            const bool inA = a.GetVariantSets().HasVariantSet(name);
            const bool inB = b.GetVariantSets().HasVariantSet(name);
            const std::string va = inA ? quoted(a.GetVariantSet(name).GetVariantSelection()) : std::string();
            const std::string vb = inB ? quoted(b.GetVariantSet(name).GetVariantSelection()) : std::string();
            if (inA == inB && va == vb) continue;
            Change change;
            change.kind = !inA ? ChangeKind::Added : !inB ? ChangeKind::Removed
                                                          : ChangeKind::Changed;
            change.path = path;
            change.field = "variant:" + name;
            change.oldValue = va;
            change.newValue = vb;
            add(std::move(change));
        }

        compareProperties(a, b);
    }

    // Children, by name; pushed last first so that they're compared in order.
    const auto ca = children(a, m_options.instances);
    const auto cb = children(b, m_options.instances);
    std::vector<Pair> pairs;
    size_t i = 0, j = 0;
    while (i < ca.size() || j < cb.size()) {
        if (j == cb.size() || (i < ca.size() && ca[i].first < cb[j].first)) {
            pairs.push_back({ca[i++].second, UsdPrim()});
        } else if (i == ca.size() || cb[j].first < ca[i].first) {
            pairs.push_back({UsdPrim(), cb[j++].second});
        } else {
            pairs.push_back({ca[i++].second, cb[j++].second});
        }
    }
    if (m_summary.truncated) return;
    for (auto it = pairs.rbegin(); it != pairs.rend(); ++it) m_stack.push_back(*it);
}

void StageDiff::compareProperties(const UsdPrim& a, const UsdPrim& b) {
    std::set<std::string> names;
    for (const TfToken& name : a.GetAuthoredPropertyNames()) names.insert(name.GetString());
    for (const TfToken& name : b.GetAuthoredPropertyNames()) names.insert(name.GetString());

    for (const std::string& name : names) {
        const TfToken token(name);
        const UsdProperty pa = a.GetProperty(token);
        const UsdProperty pb = b.GetProperty(token);
        const SdfPath path = (pa ? pa : pb).GetPath();
        if (!pa || !pb) {
            Change change;
            change.kind = pa ? ChangeKind::Removed : ChangeKind::Added;
            change.path = path;
            change.field = "property";
            change.type = propertyType(pa ? pa : pb);
            add(std::move(change));
            continue;
        }
        const std::string typeA = propertyType(pa);
        const std::string typeB = propertyType(pb);

        auto text = [&](const std::string& field, const std::string& type, const std::string& va, const std::string& vb) {
            if (va == vb) return;
            Change change;
            change.kind = va.empty() ? ChangeKind::Added : vb.empty() ? ChangeKind::Removed
                                                                      : ChangeKind::Changed;
            change.path = path;
            change.field = field;
            change.type = type;
            change.oldValue = va;
            change.newValue = vb;
            add(std::move(change));
        };
        auto list = [&](const std::string& field, const std::vector<std::string>& la, const std::vector<std::string>& lb) {
            const std::set<std::string> sa(la.begin(), la.end()), sb(lb.begin(), lb.end());
            ListSummary summary;
            std::set_difference(sb.begin(), sb.end(), sa.begin(), sa.end(), std::back_inserter(summary.added));
            std::set_difference(sa.begin(), sa.end(), sb.begin(), sb.end(), std::back_inserter(summary.removed));
            if (summary.added.empty() && summary.removed.empty()) return;
            Change change;
            change.kind = la.empty() ? ChangeKind::Added : lb.empty() ? ChangeKind::Removed
                                                                      : ChangeKind::Changed;
            change.path = path;
            change.field = field;
            change.list = std::move(summary);
            add(std::move(change));
        };
        auto metadata = [&](const char* key) {
            const std::optional<VtValue> va = authoredMetadata(pa, TfToken(key));
            const std::optional<VtValue> vb = authoredMetadata(pb, TfToken(key));
            if (!va && !vb) return;
            if (va && vb && equal(*va, *vb, m_options.tolerance)) return;
            text(key, "", va ? usdaText(*va) : std::string(), vb ? usdaText(*vb) : std::string());
        };

        if ((typeA == "rel") != (typeB == "rel")) {
            text("typeName", "", typeA, typeB);
            continue;
        }
        if (typeA == "rel") {
            text("custom", "bool", boolText(pa.IsCustom()), boolText(pb.IsCustom()));
            SdfPathVector ta, tb;
            pa.As<UsdRelationship>().GetTargets(&ta);
            pb.As<UsdRelationship>().GetTargets(&tb);
            list("targets", pathStrings(ta), pathStrings(tb));
            continue;
        }

        const UsdAttribute aa = pa.As<UsdAttribute>();
        const UsdAttribute ab = pb.As<UsdAttribute>();
        metadata("colorSpace");
        SdfPathVector connA, connB;
        aa.GetConnections(&connA);
        ab.GetConnections(&connB);
        list("connections", pathStrings(connA), pathStrings(connB));
        text("custom", "bool", boolText(aa.IsCustom()), boolText(ab.IsCustom()));

        // The default value.
        VtValue va, vb;
        const bool hasA = aa.Get(&va, UsdTimeCode::Default()) && !va.IsEmpty();
        const bool hasB = ab.Get(&vb, UsdTimeCode::Default()) && !vb.IsEmpty();
        if ((hasA || hasB) && !(hasA && hasB && equal(va, vb, m_options.tolerance))) {
            Change change;
            change.kind = !hasA ? ChangeKind::Added : !hasB ? ChangeKind::Removed
                                                            : ChangeKind::Changed;
            change.path = path;
            change.field = "default";
            change.type = typeA == typeB ? typeB : typeA + " -> " + typeB;
            if ((hasA && summarised(va)) || (hasB && summarised(vb))) {
                change.array = summariseArrays(hasA ? va : VtValue(), hasB ? vb : VtValue(), m_options.tolerance);
            } else {
                if (hasA) change.oldValue = usdaText(va);
                if (hasB) change.newValue = usdaText(vb);
            }
            add(std::move(change));
        }

        metadata("elementSize");
        metadata("interpolation");

        // Time samples.
        std::vector<double> timesA, timesB;
        aa.GetTimeSamples(&timesA);
        ab.GetTimeSamples(&timesB);
        if (!timesA.empty() || !timesB.empty()) {
            SamplesSummary samples;
            std::set_difference(timesB.begin(), timesB.end(), timesA.begin(), timesA.end(), std::back_inserter(samples.added));
            std::set_difference(timesA.begin(), timesA.end(), timesB.begin(), timesB.end(), std::back_inserter(samples.removed));
            std::vector<double> both;
            std::set_intersection(timesA.begin(), timesA.end(), timesB.begin(), timesB.end(), std::back_inserter(both));
            for (const double t : both) {
                VtValue x, y;
                aa.Get(&x, t);
                ab.Get(&y, t);
                if (!equal(x, y, m_options.tolerance)) samples.changed.push_back(t);
            }
            if (!samples.added.empty() || !samples.removed.empty() || !samples.changed.empty()) {
                Change change;
                change.kind = timesA.empty() ? ChangeKind::Added : timesB.empty() ? ChangeKind::Removed
                                                                                  : ChangeKind::Changed;
                change.path = path;
                change.field = "timeSamples";
                change.type = typeB;
                change.samples = std::move(samples);
                add(std::move(change));
            }
        }

        text("typeName", "", typeA == typeB ? std::string() : typeA, typeA == typeB ? std::string() : typeB);
        const TfToken variabilityA = aa.GetVariability() == SdfVariabilityUniform ? TfToken("uniform") : TfToken("varying");
        const TfToken variabilityB = ab.GetVariability() == SdfVariabilityUniform ? TfToken("uniform") : TfToken("varying");
        text("variability", "", variabilityA.GetString(), variabilityB.GetString());
    }
}

void StageDiff::compareSpec(const SdfPath& path) {
    const bool inA = m_layerA->HasSpec(path);
    const bool inB = m_layerB->HasSpec(path);
    if (!inA || !inB) {
        const SdfLayerHandle& layer = inA ? m_layerA : m_layerB;
        Change change;
        change.kind = inA ? ChangeKind::Removed : ChangeKind::Added;
        change.path = path;
        change.field = "prim";
        const VtValue type = layer->GetField(path, SdfFieldKeys->TypeName);
        if (type.IsHolding<TfToken>()) change.type = type.UncheckedGet<TfToken>().GetString();
        change.below = countSpecsBelow(layer, path);
        add(std::move(change));
        return;
    }

    compareFields(path, "");
    compareChildOrder(path, SdfChildrenKeys->PrimChildren);
    compareChildOrder(path, SdfChildrenKeys->PropertyChildren);

    // Properties, by name.
    std::set<std::string> names;
    for (const TfToken& name : tokens(m_layerA, path, SdfChildrenKeys->PropertyChildren)) names.insert(name.GetString());
    for (const TfToken& name : tokens(m_layerB, path, SdfChildrenKeys->PropertyChildren)) names.insert(name.GetString());
    for (const std::string& name : names) {
        const SdfPath property = path.AppendProperty(TfToken(name));
        const bool hasA = m_layerA->HasSpec(property);
        const bool hasB = m_layerB->HasSpec(property);
        auto typeOf = [&property](const SdfLayerHandle& layer) -> std::string {
            if (layer->GetSpecType(property) == SdfSpecTypeRelationship) return "rel";
            const VtValue type = layer->GetField(property, SdfFieldKeys->TypeName);
            return type.IsHolding<TfToken>() ? type.UncheckedGet<TfToken>().GetString() : std::string();
        };
        if (!hasA || !hasB) {
            Change change;
            change.kind = hasA ? ChangeKind::Removed : ChangeKind::Added;
            change.path = property;
            change.field = "property";
            change.type = typeOf(hasA ? m_layerA : m_layerB);
            add(std::move(change));
            continue;
        }
        if (m_layerA->GetSpecType(property) != m_layerB->GetSpecType(property)) {
            Change change;
            change.path = property;
            change.field = "typeName";
            change.oldValue = typeOf(m_layerA);
            change.newValue = typeOf(m_layerB);
            add(std::move(change));
            continue;
        }
        compareFields(property, typeOf(m_layerB));
    }

    if (m_summary.truncated) return;
    // Children by name, then variant specs by their path.
    std::set<std::string> children;
    for (const TfToken& name : tokens(m_layerA, path, SdfChildrenKeys->PrimChildren)) children.insert(name.GetString());
    for (const TfToken& name : tokens(m_layerB, path, SdfChildrenKeys->PrimChildren)) children.insert(name.GetString());
    std::vector<SdfPath> next;
    for (const std::string& name : children) next.push_back(path.AppendChild(TfToken(name)));
    if (!path.IsAbsoluteRootPath()) {
        std::set<std::string> sets;
        for (const TfToken& name : tokens(m_layerA, path, SdfChildrenKeys->VariantSetChildren)) sets.insert(name.GetString());
        for (const TfToken& name : tokens(m_layerB, path, SdfChildrenKeys->VariantSetChildren)) sets.insert(name.GetString());
        for (const std::string& set : sets) {
            const SdfPath setPath = path.AppendVariantSelection(set, "");
            std::set<std::string> variants;
            for (const TfToken& name : tokens(m_layerA, setPath, SdfChildrenKeys->VariantChildren)) variants.insert(name.GetString());
            for (const TfToken& name : tokens(m_layerB, setPath, SdfChildrenKeys->VariantChildren)) variants.insert(name.GetString());
            for (const std::string& variant : variants) next.push_back(path.AppendVariantSelection(set, variant));
        }
    }
    for (auto it = next.rbegin(); it != next.rend(); ++it) m_specs.push_back(*it);
}

void StageDiff::compareChildOrder(const SdfPath& path, const TfToken& field) {
    const TfTokenVector a = tokens(m_layerA, path, field);
    const TfTokenVector b = tokens(m_layerB, path, field);
    if (a == b) return;
    if (std::set<TfToken>(a.begin(), a.end()) != std::set<TfToken>(b.begin(), b.end())) return;  // children added or removed
    Change change;
    change.path = path;
    change.field = field.GetString();
    change.oldValue = specValueText(VtValue(a));
    change.newValue = specValueText(VtValue(b));
    add(std::move(change));
}

void StageDiff::compareFields(const SdfPath& path, const std::string& type) {
    std::set<std::string> fields;
    for (const TfToken& field : m_layerA->ListFields(path)) fields.insert(field.GetString());
    for (const TfToken& field : m_layerB->ListFields(path)) fields.insert(field.GetString());

    for (const std::string& name : fields) {
        const TfToken field(name);
        if (isChildrenField(field)) continue;
        const VtValue va = m_layerA->GetField(path, field);
        const VtValue vb = m_layerB->GetField(path, field);
        if (va.IsEmpty() && vb.IsEmpty()) continue;
        if (!va.IsEmpty() && !vb.IsEmpty() && equal(va, vb, m_options.tolerance)) continue;
        // Sublayers' offsets that are all none: nothing to say beside the sublayers.
        if (field == SdfFieldKeys->SubLayerOffsets && allIdentity(va) && allIdentity(vb)) continue;
        const ChangeKind kind = va.IsEmpty() ? ChangeKind::Added : vb.IsEmpty() ? ChangeKind::Removed
                                                                                : ChangeKind::Changed;

        if (field == SdfFieldKeys->VariantSelection) {
            const SdfVariantSelectionMap a = va.IsHolding<SdfVariantSelectionMap>() ? va.UncheckedGet<SdfVariantSelectionMap>() : SdfVariantSelectionMap();
            const SdfVariantSelectionMap b = vb.IsHolding<SdfVariantSelectionMap>() ? vb.UncheckedGet<SdfVariantSelectionMap>() : SdfVariantSelectionMap();
            std::set<std::string> sets;
            for (const auto& [set, selection] : a) sets.insert(set);
            for (const auto& [set, selection] : b) sets.insert(set);
            for (const std::string& set : sets) {
                const auto ia = a.find(set);
                const auto ib = b.find(set);
                const std::string sa = ia == a.end() ? std::string() : quoted(ia->second);
                const std::string sb = ib == b.end() ? std::string() : quoted(ib->second);
                if (sa == sb) continue;
                Change change;
                change.kind = sa.empty() ? ChangeKind::Added : sb.empty() ? ChangeKind::Removed
                                                                          : ChangeKind::Changed;
                change.path = path;
                change.field = "variant:" + set;
                change.oldValue = sa;
                change.newValue = sb;
                add(std::move(change));
            }
            continue;
        }

        Change change;
        change.kind = kind;
        change.path = path;
        change.field = name;

        if (field == SdfFieldKeys->TimeSamples) {
            const SdfTimeSampleMap a = va.IsHolding<SdfTimeSampleMap>() ? va.UncheckedGet<SdfTimeSampleMap>() : SdfTimeSampleMap();
            const SdfTimeSampleMap b = vb.IsHolding<SdfTimeSampleMap>() ? vb.UncheckedGet<SdfTimeSampleMap>() : SdfTimeSampleMap();
            SamplesSummary samples;
            for (const auto& [time, value] : a) {
                const auto it = b.find(time);
                if (it == b.end()) {
                    samples.removed.push_back(time);
                } else if (!equal(value, it->second, m_options.tolerance)) {
                    samples.changed.push_back(time);
                }
            }
            for (const auto& [time, value] : b) {
                if (!a.count(time)) samples.added.push_back(time);
            }
            if (samples.added.empty() && samples.removed.empty() && samples.changed.empty()) continue;
            change.type = type;
            change.samples = std::move(samples);
            add(std::move(change));
            continue;
        }

        if (const auto itemsA = listItems(field, va), itemsB = listItems(field, vb); itemsA && itemsB) {
            const std::set<std::string> sa(itemsA->begin(), itemsA->end()), sb(itemsB->begin(), itemsB->end());
            ListSummary list;
            std::set_difference(sb.begin(), sb.end(), sa.begin(), sa.end(), std::back_inserter(list.added));
            std::set_difference(sa.begin(), sa.end(), sb.begin(), sb.end(), std::back_inserter(list.removed));
            if (list.added.empty() && list.removed.empty()) {
                // The same items in another order.
                change.oldValue = "[" + TfStringJoin(*itemsA, ", ") + "]";
                change.newValue = "[" + TfStringJoin(*itemsB, ", ") + "]";
            } else {
                change.list = std::move(list);
            }
            add(std::move(change));
            continue;
        }

        if (field == SdfFieldKeys->Default) {
            change.type = type;
            if (summarised(va) || summarised(vb)) {
                change.array = summariseArrays(va, vb, m_options.tolerance);
                add(std::move(change));
                continue;
            }
        }
        change.oldValue = va.IsEmpty() ? std::string() : specValueText(va);
        change.newValue = vb.IsEmpty() ? std::string() : specValueText(vb);
        add(std::move(change));
    }
}

// -------------------------------------------------------------------------------------------------

std::string fieldText(const Change& change) {
    if (change.field == "prim" || change.field == "property" || change.field == "default") return {};
    return fieldLabel(change.field);
}

std::string valuesText(const Change& change) {
    if (change.field == "prim" || change.field == "property") {
        std::string detail = change.type;
        if (change.below) {
            const std::string below = "and " + withCommas(change.below) + (change.below == 1 ? " prim below" : " prims below");
            detail = detail.empty() ? below : detail + ", " + below;
        }
        return detail;
    }
    if (change.samples) {
        const SamplesSummary& s = *change.samples;
        std::vector<std::string> parts;
        if (!s.changed.empty()) parts.push_back(withCommas(s.changed.size()) + " changed");
        if (!s.added.empty()) parts.push_back(withCommas(s.added.size()) + " added");
        if (!s.removed.empty()) parts.push_back(withCommas(s.removed.size()) + " removed");
        std::vector<double> all = s.changed;
        all.insert(all.end(), s.added.begin(), s.added.end());
        all.insert(all.end(), s.removed.begin(), s.removed.end());
        return TfStringJoin(parts, ", ") + " (" + (all.size() == 1 ? "frame " : "frames ") + framesText(all) + ")";
    }
    if (change.array) {
        const ArraySummary& s = *change.array;
        if (change.kind == ChangeKind::Added) return withCommas(s.newLength) + " elements";
        if (change.kind == ChangeKind::Removed) return withCommas(s.oldLength) + " elements";
        if (s.oldLength != s.newLength) return withCommas(s.oldLength) + " -> " + withCommas(s.newLength) + " elements";
        std::string values = withCommas(s.changed) + " of " + withCommas(s.newLength) + " elements";
        if (s.maxDelta) values += ", largest difference " + shortNumber(*s.maxDelta);
        if (s.firstIndex) values += ", first at " + std::to_string(*s.firstIndex);
        return values;
    }
    if (change.list) {
        std::vector<std::string> parts;
        for (const std::string& item : change.list->added) parts.push_back("+ " + item);
        for (const std::string& item : change.list->removed) parts.push_back("- " + item);
        return TfStringJoin(parts, ", ");
    }
    if (change.kind == ChangeKind::Added) return change.newValue;
    if (change.kind == ChangeKind::Removed) return change.oldValue;
    return change.oldValue + " -> " + change.newValue;
}

std::string textLine(const Change& change) {
    const char* marker = change.kind == ChangeKind::Added ? "+ " : change.kind == ChangeKind::Removed ? "- "
                                                                                                      : "~ ";
    std::string line = marker + change.path.GetString();
    const std::string values = valuesText(change);
    if (change.field == "prim" || change.field == "property") return values.empty() ? line : line + " (" + values + ")";
    if (change.path.IsPropertyPath() && !change.type.empty()) line += " (" + change.type + ")";
    if (const std::string field = fieldText(change); !field.empty()) line += ": " + field;
    return values.empty() ? line : line + ": " + values;
}

std::string summaryLine(const Summary& summary, const std::string& a, const std::string& b) {
    std::string line;
    if (!summary.different()) {
        line = "no differences";
    } else {
        auto count = [](size_t n, const char* one, const char* many) { return withCommas(n) + " " + (n == 1 ? one : many); };
        line = count(summary.primsAdded, "prim added", "prims added") + ", " + withCommas(summary.primsRemoved) + " removed, " +
               withCommas(summary.primsChanged) + " changed, " +
               count(summary.propertiesChanged, "property changed", "properties changed");
        if (summary.stageChanged) line += ", " + count(summary.stageChanged, "stage setting changed", "stage settings changed");
    }
    if (summary.truncated) line += ", stopped at the limit";
    if (summary.cancelled) line += ", cancelled";
    return line + " (" + a + ", " + b + ")";
}

std::string jsonStart(const std::string& mode, const std::string& a, const std::string& b) {
    return "{\"event\":\"start\",\"format\":" + std::to_string(kJsonFormat) + ",\"mode\":" + jsonString(mode) +
           ",\"a\":" + jsonString(a) + ",\"b\":" + jsonString(b) + "}";
}

std::string jsonLine(const Change& change) {
    std::string out = "{\"event\":\"change\",\"change\":" + jsonString(kindId(change.kind)) +
                      ",\"path\":" + jsonString(change.path.GetString()) + ",\"field\":" + jsonString(change.field);
    if (!change.type.empty()) out += ",\"type\":" + jsonString(change.type);
    if (!change.oldValue.empty()) out += ",\"old\":" + jsonString(change.oldValue);
    if (!change.newValue.empty()) out += ",\"new\":" + jsonString(change.newValue);
    if (change.below) out += ",\"below\":" + std::to_string(change.below);
    if (change.array) {
        const ArraySummary& s = *change.array;
        out += ",\"array\":{\"oldLength\":" + std::to_string(s.oldLength) + ",\"newLength\":" + std::to_string(s.newLength);
        if (s.oldLength == s.newLength) out += ",\"changed\":" + std::to_string(s.changed);
        if (s.maxDelta) out += ",\"maxDelta\":" + jsonNumber(*s.maxDelta);
        if (s.firstIndex) out += ",\"firstIndex\":" + std::to_string(*s.firstIndex);
        out += "}";
    }
    if (change.samples) {
        const SamplesSummary& s = *change.samples;
        out += ",\"samples\":{\"added\":" + jsonTimes(s.added) + ",\"removed\":" + jsonTimes(s.removed) +
               ",\"changed\":" + jsonTimes(s.changed);
        if (s.added.size() > kJsonTimesShown || s.removed.size() > kJsonTimesShown || s.changed.size() > kJsonTimesShown) {
            out += ",\"more\":true";
        }
        out += "}";
    }
    if (change.list) {
        out += ",\"items\":{\"added\":" + jsonStrings(change.list->added) + ",\"removed\":" + jsonStrings(change.list->removed) + "}";
    }
    return out + "}";
}

std::string jsonDone(const Summary& summary) {
    std::string out = "{\"event\":\"done\",\"primsAdded\":" + std::to_string(summary.primsAdded) +
                      ",\"primsRemoved\":" + std::to_string(summary.primsRemoved) +
                      ",\"primsChanged\":" + std::to_string(summary.primsChanged) +
                      ",\"propertiesChanged\":" + std::to_string(summary.propertiesChanged) +
                      ",\"stageChanged\":" + std::to_string(summary.stageChanged) +
                      ",\"different\":" + (summary.different() ? "true" : "false");
    if (summary.truncated) out += ",\"truncated\":true";
    if (summary.cancelled) out += ",\"cancelled\":true";
    return out + "}";
}

}  // namespace usdcc::usd::diff
