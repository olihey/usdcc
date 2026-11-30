#include "usdcc/usd/mdl_module.h"

#include <pxr/base/gf/matrix3d.h>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec2i.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/gf/vec3i.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/gf/vec4i.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/types.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

namespace {
// A UTF-8 path, without std::filesystem::u8path, which C++20 deprecates.
std::filesystem::path utf8Path(const std::string& text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); }

// ---- Tokens -----------------------------------------------------------------------------

enum class Kind { Identifier, Number, String, Punct, End };

struct Token {
    Kind kind = Kind::End;
    std::string text;  // a string's without its quotes
};

bool isIdentStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool isIdentChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

std::vector<Token> tokenize(const std::string& s) {
    std::vector<Token> tokens;
    std::size_t i = 0;
    const std::size_t n = s.size();
    while (i < n) {
        const char c = s[i];
        if (std::isspace(static_cast<unsigned char>(c))) {
            ++i;
        } else if (c == '/' && i + 1 < n && s[i + 1] == '/') {
            while (i < n && s[i] != '\n') ++i;
        } else if (c == '/' && i + 1 < n && s[i + 1] == '*') {
            const std::size_t end = s.find("*/", i + 2);
            i = end == std::string::npos ? n : end + 2;
        } else if (c == '"') {
            std::string text;
            ++i;
            while (i < n && s[i] != '"') {
                if (s[i] == '\\' && i + 1 < n) {
                    const char e = s[i + 1];
                    text += e == 'n' ? '\n' : e == 't' ? '\t' : e;
                    i += 2;
                } else {
                    text += s[i++];
                }
            }
            ++i;
            tokens.push_back({Kind::String, text});
        } else if (isIdentStart(c)) {
            std::size_t j = i;
            while (j < n && isIdentChar(s[j])) ++j;
            tokens.push_back({Kind::Identifier, s.substr(i, j - i)});
            i = j;
        } else if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(s[i + 1])))) {
            std::size_t j = i;
            if (c == '0' && j + 1 < n && (s[j + 1] == 'x' || s[j + 1] == 'X')) {
                j += 2;
                while (j < n && std::isxdigit(static_cast<unsigned char>(s[j]))) ++j;
            } else {
                while (j < n && (std::isdigit(static_cast<unsigned char>(s[j])) || s[j] == '.')) ++j;
                if (j < n && (s[j] == 'e' || s[j] == 'E')) {
                    ++j;
                    if (j < n && (s[j] == '+' || s[j] == '-')) ++j;
                    while (j < n && std::isdigit(static_cast<unsigned char>(s[j]))) ++j;
                }
            }
            while (j < n && (s[j] == 'f' || s[j] == 'F' || s[j] == 'd' || s[j] == 'D')) ++j;  // 1.0f
            tokens.push_back({Kind::Number, s.substr(i, j - i)});
            i = j;
        } else {
            static const char* const kTwo[] = {"::", "[[", "]]", "==", "!=", "<=", ">=", "&&", "||", "+=", "-=", "*=", "/=", "++", "--", "<<", ">>"};
            std::string text(1, c);
            for (const char* two : kTwo) {
                if (s.compare(i, 2, two) == 0) {
                    text = two;
                    break;
                }
            }
            // "[[" only opens annotations; "a[b[0]]" closes two brackets, which the parser
            // counts the same, as it treats "[[" and "]]" as two of each.
            tokens.push_back({Kind::Punct, text});
            i += text.size();
        }
    }
    tokens.push_back({Kind::End, std::string()});
    return tokens;
}

int depthChange(const Token& t) {
    if (t.kind != Kind::Punct) return 0;
    if (t.text == "(" || t.text == "{" || t.text == "[") return 1;
    if (t.text == ")" || t.text == "}" || t.text == "]") return -1;
    if (t.text == "[[") return 2;
    if (t.text == "]]") return -2;
    return 0;
}

bool is(const Token& t, const char* text) { return t.kind != Kind::String && t.kind != Kind::End && t.text == text; }

using Span = std::pair<std::size_t, std::size_t>;  // [first, last)

// Splits [first, last) at the commas at its own depth.
std::vector<Span> splitCommas(const std::vector<Token>& t, std::size_t first, std::size_t last) {
    std::vector<Span> parts;
    int depth = 0;
    std::size_t start = first;
    for (std::size_t i = first; i < last; ++i) {
        depth += depthChange(t[i]);
        if (depth == 0 && is(t[i], ",")) {
            parts.emplace_back(start, i);
            start = i + 1;
        }
    }
    if (start < last) parts.emplace_back(start, last);
    return parts;
}

// The index of what closes the bracket at `open`, or `last` if nothing does.
std::size_t matching(const std::vector<Token>& t, std::size_t open, std::size_t last) {
    int depth = 0;
    for (std::size_t i = open; i < last; ++i) {
        depth += depthChange(t[i]);
        if (depth <= 0) return i;
    }
    return last;
}

std::string joined(const std::vector<Token>& t, std::size_t first, std::size_t last) {
    std::string text;
    for (std::size_t i = first; i < last; ++i) text += t[i].text;
    return text;
}

// ---- Types ------------------------------------------------------------------------------

std::string lastSegment(const std::string& name) {
    const std::size_t colon = name.rfind("::");
    return colon == std::string::npos ? name : name.substr(colon + 2);
}

std::string withoutLeadingColons(const std::string& name) { return TfStringStartsWith(name, "::") ? name.substr(2) : name; }

// The standard library's enums, which have no .mdl file to read.
const std::map<std::string, std::vector<std::pair<std::string, int>>>& builtinEnums() {
    static const std::map<std::string, std::vector<std::pair<std::string, int>>> enums = {
        {"tex::wrap_mode", {{"wrap_clamp", 0}, {"wrap_repeat", 1}, {"wrap_mirrored_repeat", 2}, {"wrap_clip", 3}}},
        {"tex::gamma_mode", {{"gamma_default", 0}, {"gamma_linear", 1}, {"gamma_srgb", 2}}},
        {"base::mono_mode", {{"mono_alpha", 0}, {"mono_average", 1}, {"mono_luminance", 2}, {"mono_maximum", 3}}},
        {"df::scatter_mode", {{"scatter_reflect", 0}, {"scatter_transmit", 1}, {"scatter_reflect_transmit", 2}}},
        {"base::texture_coordinate_system", {{"texture_coordinate_object", 0}, {"texture_coordinate_world", 1}, {"texture_coordinate_uvw", 2}}},
    };
    return enums;
}

std::optional<double> numberOf(const std::vector<Token>& t, std::size_t first, std::size_t last) {
    bool negative = false;
    std::size_t i = first;
    if (i < last && (is(t[i], "-") || is(t[i], "+"))) {
        negative = is(t[i], "-");
        ++i;
    }
    if (i + 1 != last || t[i].kind != Kind::Number) return std::nullopt;
    std::string text = t[i].text;
    while (!text.empty() && (text.back() == 'f' || text.back() == 'F' || text.back() == 'd' || text.back() == 'D') &&
           !TfStringStartsWith(text, "0x")) {
        text.pop_back();
    }
    try {
        const double value = TfStringStartsWith(text, "0x") ? double(std::stoll(text, nullptr, 16)) : std::stod(text);
        return negative ? -value : value;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<bool> boolOf(const std::vector<Token>& t, std::size_t first, std::size_t last) {
    if (last != first + 1) return std::nullopt;
    if (is(t[first], "true")) return true;
    if (is(t[first], "false")) return false;
    return std::nullopt;
}

// The numbers of a constructor call: "color(0.5)", "float3(1, 2, 3)". A single one is
// repeated to `size`.
std::optional<std::vector<double>> numbersOf(const std::vector<Token>& t, std::size_t first, std::size_t last, std::size_t size) {
    if (size == 1) {
        if (auto number = numberOf(t, first, last)) return std::vector<double>{*number};
        return std::nullopt;
    }
    // A type name, possibly qualified, then a parenthesis.
    std::size_t open = first;
    while (open < last && !is(t[open], "(")) ++open;
    if (open == last || open == first) return std::nullopt;
    const std::size_t close = matching(t, open, last);
    if (close + 1 != last) return std::nullopt;
    std::vector<double> values;
    for (const Span& part : splitCommas(t, open + 1, close)) {
        const auto number = numberOf(t, part.first, part.second);
        if (!number) return std::nullopt;
        values.push_back(*number);
    }
    if (values.size() == 1) values.resize(size, values.front());
    if (values.size() != size) return std::nullopt;
    return values;
}

VtValue literalOf(const std::vector<Token>& t, std::size_t first, std::size_t last, const SdfValueTypeName& type,
                  const std::vector<std::pair<std::string, int>>& enumOptions) {
    if (first >= last) return VtValue();
    if (!enumOptions.empty()) {
        if (auto number = numberOf(t, first, last)) return VtValue(int(*number));
        const std::string value = lastSegment(joined(t, first, last));
        for (const auto& [name, number] : enumOptions) {
            if (name == value) return VtValue(number);
        }
        return VtValue();
    }
    const SdfValueTypeName scalar = type.GetScalarType();
    if (scalar == SdfValueTypeNames->Bool) {
        if (auto value = boolOf(t, first, last)) return VtValue(*value);
        return VtValue();
    }
    if (scalar == SdfValueTypeNames->Int) {
        if (auto value = numberOf(t, first, last)) return VtValue(int(*value));
        return VtValue();
    }
    if (scalar == SdfValueTypeNames->Float) {
        if (auto value = numberOf(t, first, last)) return VtValue(float(*value));
        return VtValue();
    }
    if (scalar == SdfValueTypeNames->Double) {
        if (auto value = numberOf(t, first, last)) return VtValue(*value);
        return VtValue();
    }
    if (scalar == SdfValueTypeNames->String) {
        if (last == first + 1 && t[first].kind == Kind::String) return VtValue(t[first].text);
        return VtValue();
    }
    if (scalar == SdfValueTypeNames->Asset) {
        // texture_2d("./grid.png", tex::gamma_srgb), or texture_2d(): no texture.
        std::size_t open = first;
        while (open < last && !is(t[open], "(")) ++open;
        if (open < last) {
            const std::size_t close = matching(t, open, last);
            const std::vector<Span> args = splitCommas(t, open + 1, close);
            if (args.empty()) return VtValue(SdfAssetPath());
            if (args.front().second == args.front().first + 1 && t[args.front().first].kind == Kind::String) {
                return VtValue(SdfAssetPath(t[args.front().first].text));
            }
        }
        return VtValue();
    }
    const auto vec = [&](std::size_t size) { return numbersOf(t, first, last, size); };
    if (scalar == SdfValueTypeNames->Color3f || scalar == SdfValueTypeNames->Float3) {
        if (auto v = vec(3)) return VtValue(GfVec3f(float((*v)[0]), float((*v)[1]), float((*v)[2])));
        return VtValue();
    }
    if (scalar == SdfValueTypeNames->Float2) {
        if (auto v = vec(2)) return VtValue(GfVec2f(float((*v)[0]), float((*v)[1])));
        return VtValue();
    }
    if (scalar == SdfValueTypeNames->Float4) {
        if (auto v = vec(4)) return VtValue(GfVec4f(float((*v)[0]), float((*v)[1]), float((*v)[2]), float((*v)[3])));
        return VtValue();
    }
    if (scalar == SdfValueTypeNames->Int2) {
        if (auto v = vec(2)) return VtValue(GfVec2i(int((*v)[0]), int((*v)[1])));
        return VtValue();
    }
    if (scalar == SdfValueTypeNames->Int3) {
        if (auto v = vec(3)) return VtValue(GfVec3i(int((*v)[0]), int((*v)[1]), int((*v)[2])));
        return VtValue();
    }
    if (scalar == SdfValueTypeNames->Int4) {
        if (auto v = vec(4)) return VtValue(GfVec4i(int((*v)[0]), int((*v)[1]), int((*v)[2]), int((*v)[3])));
        return VtValue();
    }
    return VtValue();
}

// ---- Annotations ------------------------------------------------------------------------

struct Annotations {
    std::string label, page, help;
    std::optional<std::pair<double, double>> hardRange, softRange;
    std::optional<int> uiOrder;
    bool hidden = false;
};

// Reads "[[ ... ]]" at `open`; returns past it.
std::size_t readAnnotations(const std::vector<Token>& t, std::size_t open, std::size_t last, Annotations& out) {
    if (open >= last || !is(t[open], "[[")) return open;
    const std::size_t close = matching(t, open, last);
    for (const Span& call : splitCommas(t, open + 1, close)) {
        std::size_t paren = call.first;
        while (paren < call.second && !is(t[paren], "(")) ++paren;
        const std::string name = lastSegment(joined(t, call.first, paren));
        std::vector<Span> args;
        if (paren < call.second) args = splitCommas(t, paren + 1, matching(t, paren, call.second));
        const auto text = [&](std::size_t i) -> std::string {
            if (i >= args.size() || args[i].second != args[i].first + 1 || t[args[i].first].kind != Kind::String) return {};
            return t[args[i].first].text;
        };
        const auto number = [&](std::size_t i) -> std::optional<double> {
            if (i >= args.size()) return std::nullopt;
            return numberOf(t, args[i].first, args[i].second);
        };
        if (name == "display_name") {
            out.label = text(0);
        } else if (name == "description") {
            out.help = text(0);
        } else if (name == "in_group") {
            std::vector<std::string> pages;
            for (std::size_t i = 0; i < args.size(); ++i) {
                if (!text(i).empty()) pages.push_back(text(i));
            }
            out.page = TfStringJoin(pages, ":");
        } else if (name == "hard_range" || name == "soft_range") {
            const auto low = number(0);
            const auto high = number(1);
            if (low && high) (name == "hard_range" ? out.hardRange : out.softRange) = std::make_pair(*low, *high);
        } else if (name == "ui_order") {
            if (const auto order = number(0)) out.uiOrder = int(*order);
        } else if (name == "hidden" || name == "unused") {
            out.hidden = true;
        }
        // anno::enable_if is an MDL expression, not an SdfBooleanExpression: ignored (§3.5).
    }
    return close + 1;
}

// ---- The module -------------------------------------------------------------------------

class Parser {
public:
    Parser(const std::string& source, MdlModule& module, const MdlModuleResolver& resolve)
        : m_t(tokenize(source)), m_module(module), m_resolve(resolve) {}

    void run() {
        std::size_t i = 0;
        const std::size_t end = m_t.size() - 1;
        while (i < end) {
            if (is(m_t[i], "import")) {
                i = readImport(i + 1, end, false);
            } else if (is(m_t[i], "using")) {
                i = readUsing(i + 1, end);
            } else if (is(m_t[i], "export")) {
                i = readExport(i + 1, end);
            } else if (is(m_t[i], "mdl")) {
                i = skipStatement(i, end);
            } else {
                // Not exported: enums and structs still matter to exported signatures.
                if (is(m_t[i], "enum")) {
                    i = readEnum(i + 1, end);
                } else if (is(m_t[i], "struct")) {
                    i = readStruct(i + 1, end);
                } else {
                    i = skipStatement(i, end);
                }
            }
        }
        // Presets need their base, which may come later in the file.
        for (MdlDefinition& definition : m_module.definitions) {
            if (!definition.presetOf.empty() && definition.params.empty()) resolvePreset(definition);
        }
        nameOverloads();
    }

private:
    // Past the statement at `i`: to its ";", or a body's closing brace.
    std::size_t skipStatement(std::size_t i, std::size_t end) const {
        int depth = 0;
        for (; i < end; ++i) {
            const int change = depthChange(m_t[i]);
            depth += change;
            if (depth == 0 && is(m_t[i], ";")) return i + 1;
            if (depth == 0 && change < 0 && is(m_t[i], "}")) {
                if (is(m_t[i + 1], ";")) return i + 2;
                if (!is(m_t[i + 1], "in")) return i + 1;  // a function's body; "let {...} in" goes on
            }
            if (depth < 0) return i + 1;
        }
        return end;
    }

    // "import ::a::b::*;", "import .::c::d;", "import ::a::b::name, ::e::*;"
    std::size_t readImport(std::size_t i, std::size_t end, bool) {
        const std::size_t stop = skipStatement(i, end);
        const std::size_t last = stop > i && is(m_t[stop - 1], ";") ? stop - 1 : stop;
        for (const Span& part : splitCommas(m_t, i, last)) {
            const std::string path = joined(m_t, part.first, part.second);
            const std::size_t colon = path.rfind("::");
            if (colon == std::string::npos) continue;
            m_module.imports.emplace_back(absoluteModule(path.substr(0, colon)), path.substr(colon + 2));
        }
        return stop;
    }

    // "using ::a::b import *;", "using ::a::b import x, y;"
    std::size_t readUsing(std::size_t i, std::size_t end) {
        const std::size_t stop = skipStatement(i, end);
        std::size_t import = i;
        while (import < stop && !is(m_t[import], "import")) ++import;
        if (import == stop) return stop;
        const std::string module = absoluteModule(joined(m_t, i, import));
        const std::size_t last = is(m_t[stop - 1], ";") ? stop - 1 : stop;
        for (const Span& part : splitCommas(m_t, import + 1, last)) m_module.imports.emplace_back(module, joined(m_t, part.first, part.second));
        return stop;
    }

    // A module path as written, made absolute: ".::x" beside this one, "..::x" above.
    std::string absoluteModule(std::string path) const {
        if (TfStringStartsWith(path, "::")) return path;
        std::vector<std::string> package = TfStringSplit(withoutLeadingColons(m_module.qualifiedName), "::");
        if (!package.empty()) package.pop_back();
        bool relative = false;
        while (true) {
            if (TfStringStartsWith(path, ".::")) {
                path = path.substr(3);
                relative = true;
            } else if (TfStringStartsWith(path, "..::")) {
                if (!package.empty()) package.pop_back();
                path = path.substr(4);
                relative = true;
            } else {
                break;
            }
        }
        // Without "./" or "../" it's from the root, as "df::*" is the standard library's.
        if (!relative) return "::" + path;
        std::string prefix;
        for (const std::string& part : package) prefix += "::" + part;
        return prefix + "::" + path;
    }

    std::size_t readExport(std::size_t i, std::size_t end) {
        if (is(m_t[i], "enum")) return readEnum(i + 1, end);
        if (is(m_t[i], "struct")) return readStruct(i + 1, end);
        if (is(m_t[i], "annotation") || is(m_t[i], "const") || is(m_t[i], "using") || is(m_t[i], "typedef")) return skipStatement(i, end);
        return readDeclaration(i, end);
    }

    // "enum name [[...]] { a = 0 [[...]], b, ... };"
    std::size_t readEnum(std::size_t i, std::size_t end) {
        const std::size_t stop = skipStatement(i, end);
        MdlEnum value;
        value.name = m_t[i].text;
        std::size_t open = i + 1;
        while (open < stop && !is(m_t[open], "{")) ++open;
        if (open == stop) return stop;
        const std::size_t close = matching(m_t, open, stop);
        int next = 0;
        for (const Span& part : splitCommas(m_t, open + 1, close)) {
            if (m_t[part.first].kind != Kind::Identifier) continue;
            const std::string name = m_t[part.first].text;
            if (part.first + 1 < part.second && is(m_t[part.first + 1], "=")) {
                std::size_t valueEnd = part.first + 2;
                while (valueEnd < part.second && !is(m_t[valueEnd], "[[")) ++valueEnd;
                if (const auto number = numberOf(m_t, part.first + 2, valueEnd)) {
                    next = int(*number);
                } else {
                    // Another of its values: "b = a".
                    const std::string other = joined(m_t, part.first + 2, valueEnd);
                    for (const auto& [known, number] : value.values) {
                        if (known == other) next = number;
                    }
                }
            }
            value.values.emplace_back(name, next++);
        }
        m_module.enums.push_back(std::move(value));
        return stop;
    }

    std::size_t readStruct(std::size_t i, std::size_t end) {
        m_module.structs.push_back(m_t[i].text);
        return skipStatement(i, end);
    }

    // "[uniform] type name(params) [[...]] = ...;" or "... { body }".
    std::size_t readDeclaration(std::size_t i, std::size_t end) {
        const std::size_t stop = skipStatement(i, end);
        std::size_t open = i;
        while (open < stop && !is(m_t[open], "(")) ++open;
        if (open == stop || open < i + 2 || m_t[open - 1].kind != Kind::Identifier) {
            m_module.errors.push_back("Couldn't read the declaration at \"" + joined(m_t, i, std::min(stop, i + 6)) + "\"");
            return stop;
        }
        MdlDefinition definition;
        definition.name = m_t[open - 1].text;
        std::size_t typeStart = i;
        while (typeStart < open - 1 && (is(m_t[typeStart], "uniform") || is(m_t[typeStart], "varying") || is(m_t[typeStart], "auto"))) ++typeStart;
        definition.returnType = joined(m_t, typeStart, open - 1);
        definition.isMaterial = definition.returnType == "material";
        const std::size_t close = matching(m_t, open, stop);
        const bool preset = close == open + 2 && is(m_t[open + 1], "*");
        std::size_t next = close + 1;
        Annotations annotations;
        next = readAnnotations(m_t, next, stop, annotations);
        definition.label = annotations.label;
        definition.help = annotations.help;
        definition.hidden = annotations.hidden;
        if (preset) {
            // "= Base(a: v, b: w)": the base's parameters, with these defaults.
            if (next < stop && is(m_t[next], "=")) {
                std::size_t baseOpen = next + 1;
                while (baseOpen < stop && !is(m_t[baseOpen], "(")) ++baseOpen;
                definition.presetOf = joined(m_t, next + 1, baseOpen);
                if (baseOpen < stop) m_presetArgs[m_module.definitions.size()] = {baseOpen + 1, matching(m_t, baseOpen, stop)};
            }
        } else {
            for (const Span& part : splitCommas(m_t, open + 1, close)) {
                if (auto param = readParameter(part.first, part.second)) definition.params.push_back(std::move(*param));
            }
            orderParameters(definition.params);
        }
        definition.outputType = usdTypeOfMdl(definition.returnType, isEnum(definition.returnType));
        definition.subIdentifier = definition.name;
        m_module.definitions.push_back(std::move(definition));
        return stop;
    }

    std::optional<MdlParameter> readParameter(std::size_t first, std::size_t last) {
        // The name is the last identifier before "=" or "[[".
        std::size_t stop = first;
        while (stop < last && !is(m_t[stop], "=") && !is(m_t[stop], "[[")) ++stop;
        if (stop <= first || m_t[stop - 1].kind != Kind::Identifier) return std::nullopt;
        MdlParameter param;
        param.name = m_t[stop - 1].text;
        std::size_t typeStart = first;
        while (typeStart < stop - 1 && (is(m_t[typeStart], "uniform") || is(m_t[typeStart], "varying"))) {
            param.uniform = param.uniform || is(m_t[typeStart], "uniform");
            ++typeStart;
        }
        param.mdlType = joined(m_t, typeStart, stop - 1);
        if (param.mdlType.empty()) return std::nullopt;
        param.enumOptions = enumValues(param.mdlType);
        param.usdType = usdTypeOfMdl(param.mdlType, !param.enumOptions.empty() || isEnum(param.mdlType));
        std::size_t next = stop;
        if (next < last && is(m_t[next], "=")) {
            std::size_t valueEnd = next + 1;
            int depth = 0;
            while (valueEnd < last) {
                if (depth == 0 && is(m_t[valueEnd], "[[")) break;
                depth += depthChange(m_t[valueEnd]);
                ++valueEnd;
            }
            param.defaultValue = literalOf(m_t, next + 1, valueEnd, param.usdType, param.enumOptions);
            next = valueEnd;
        }
        Annotations annotations;
        readAnnotations(m_t, next, last, annotations);
        param.label = annotations.label;
        param.page = annotations.page;
        param.help = annotations.help;
        param.hardRange = annotations.hardRange;
        param.softRange = annotations.softRange;
        param.uiOrder = annotations.uiOrder;
        param.hidden = annotations.hidden;
        return param;
    }

    static void orderParameters(std::vector<MdlParameter>& params) {
        // ui_order first, by it; the rest as written.
        std::stable_sort(params.begin(), params.end(), [](const MdlParameter& a, const MdlParameter& b) {
            if (a.uiOrder.has_value() != b.uiOrder.has_value()) return a.uiOrder.has_value();
            return a.uiOrder && b.uiOrder && *a.uiOrder < *b.uiOrder;
        });
    }

    void resolvePreset(MdlDefinition& definition) {
        const std::size_t index = std::size_t(&definition - m_module.definitions.data());
        const MdlDefinition* base = findDefinition(definition.presetOf, &definition);
        if (!base) {
            m_module.errors.push_back(definition.name + " is a preset of " + definition.presetOf + ", which can't be found");
            return;
        }
        const bool local = base >= m_module.definitions.data() && base < m_module.definitions.data() + m_module.definitions.size();
        if (local && base->params.empty() && !base->presetOf.empty() && m_resolving.insert(index).second) {
            // A preset of a preset in this module: its base first (once, against a loop).
            resolvePreset(m_module.definitions[std::size_t(base - m_module.definitions.data())]);
        }
        definition.params = base->params;
        if (definition.label.empty()) definition.label = definition.name;
        const auto args = m_presetArgs.find(index);
        if (args == m_presetArgs.end()) return;
        for (const Span& part : splitCommas(m_t, args->second.first, args->second.second)) {
            // "name: value"
            if (part.second < part.first + 3 || !is(m_t[part.first + 1], ":")) continue;
            const std::string name = m_t[part.first].text;
            for (MdlParameter& param : definition.params) {
                if (param.name != name) continue;
                const VtValue value = literalOf(m_t, part.first + 2, part.second, param.usdType, param.enumOptions);
                if (!value.IsEmpty()) param.defaultValue = value;
            }
        }
    }

    // A material by its name as a preset names it: in this module, or one it imports.
    const MdlDefinition* findDefinition(const std::string& written, const MdlDefinition* self) const {
        const std::string name = lastSegment(written);
        const bool qualified = written.find("::") != std::string::npos;
        if (!qualified || absoluteOf(written) == m_module.qualifiedName) {
            for (const MdlDefinition& definition : m_module.definitions) {
                if (definition.name == name && &definition != self) return &definition;
            }
        }
        if (!m_resolve) return nullptr;
        for (const std::string& module : candidateModules(written)) {
            if (const MdlModule* other = m_resolve(module)) {
                for (const MdlDefinition& definition : other->definitions) {
                    if (definition.name == name) return &definition;
                }
            }
        }
        return nullptr;
    }

    // "::a::b::name" → "::a::b"; "b::name" → whichever import ends in "::b".
    std::string absoluteOf(const std::string& written) const {
        const std::size_t colon = written.rfind("::");
        if (colon == std::string::npos || colon == 0) return std::string();
        return written.substr(0, colon);
    }

    std::vector<std::string> candidateModules(const std::string& written) const {
        std::vector<std::string> modules;
        const std::string name = lastSegment(written);
        const std::string module = absoluteOf(written);
        if (TfStringStartsWith(module, "::")) {
            modules.push_back(module);
        } else if (!module.empty()) {
            for (const auto& [imported, what] : m_module.imports) {
                if (imported == "::" + module || TfStringEndsWith(imported, "::" + module)) modules.push_back(imported);
                // "import ::a::b::*" makes "b::x" readable as well.
                if (TfStringEndsWith(imported + "::" + what, "::" + module) || imported + "::" + what == "::" + module) {
                    modules.push_back(imported + "::" + what);
                }
            }
        } else {
            for (const auto& [imported, what] : m_module.imports) {
                if (what == "*" || what == name) modules.push_back(imported);
            }
        }
        return modules;
    }

    bool isEnum(const std::string& type) const { return !enumValues(type).empty(); }

    std::vector<std::pair<std::string, int>> enumValues(const std::string& written) const {
        const std::string name = lastSegment(written);
        const bool qualified = written.find("::") != std::string::npos;
        if (!qualified || absoluteOf(written) == m_module.qualifiedName) {
            for (const MdlEnum& value : m_module.enums) {
                if (value.name == name) return value.values;
            }
        }
        const std::string bare = withoutLeadingColons(written);
        if (const auto found = builtinEnums().find(bare); found != builtinEnums().end()) return found->second;
        if (!m_resolve) return {};
        for (const std::string& module : candidateModules(written)) {
            if (module == m_module.qualifiedName) continue;
            if (const MdlModule* other = m_resolve(module)) {
                for (const MdlEnum& value : other->enums) {
                    if (value.name == name) return value.values;
                }
            }
        }
        return {};
    }

    // Overloads get their parameter types in their subIdentifier, as MDL's own signatures:
    // "f(float,int)".
    void nameOverloads() {
        std::map<std::string, int> counts;
        for (const MdlDefinition& definition : m_module.definitions) ++counts[definition.name];
        for (MdlDefinition& definition : m_module.definitions) {
            if (counts[definition.name] < 2) continue;
            std::vector<std::string> types;
            for (const MdlParameter& param : definition.params) types.push_back(param.mdlType);
            definition.subIdentifier = definition.name + "(" + TfStringJoin(types, ",") + ")";
        }
    }

    std::vector<Token> m_t;
    MdlModule& m_module;
    const MdlModuleResolver& m_resolve;
    std::map<std::size_t, Span> m_presetArgs;  // definition index → its base call's arguments
    std::set<std::size_t> m_resolving;
};

}  // namespace

const MdlDefinition* MdlModule::definition(const std::string& subIdentifier) const {
    for (const MdlDefinition& definition : definitions) {
        if (definition.subIdentifier == subIdentifier) return &definition;
    }
    // An overload asked for by its bare name: the first.
    for (const MdlDefinition& definition : definitions) {
        if (definition.name == subIdentifier) return &definition;
    }
    return nullptr;
}

SdfValueTypeName usdTypeOfMdl(const std::string& written, bool isEnum) {
    if (isEnum) return SdfValueTypeNames->Int;
    std::string type = withoutLeadingColons(written);
    if (type.find('[') != std::string::npos) return SdfValueTypeNames->Token;  // arrays: connection only
    static const std::map<std::string, SdfValueTypeName> types = {
        {"bool", SdfValueTypeNames->Bool},
        {"int", SdfValueTypeNames->Int},
        {"int2", SdfValueTypeNames->Int2},
        {"int3", SdfValueTypeNames->Int3},
        {"int4", SdfValueTypeNames->Int4},
        {"float", SdfValueTypeNames->Float},
        {"float2", SdfValueTypeNames->Float2},
        {"float3", SdfValueTypeNames->Float3},
        {"float4", SdfValueTypeNames->Float4},
        {"double", SdfValueTypeNames->Double},
        {"double2", SdfValueTypeNames->Double2},
        {"double3", SdfValueTypeNames->Double3},
        {"double4", SdfValueTypeNames->Double4},
        {"color", SdfValueTypeNames->Color3f},
        {"string", SdfValueTypeNames->String},
        {"float3x3", SdfValueTypeNames->Matrix3d},
        {"float4x4", SdfValueTypeNames->Matrix4d},
        {"double3x3", SdfValueTypeNames->Matrix3d},
        {"double4x4", SdfValueTypeNames->Matrix4d},
        {"texture_2d", SdfValueTypeNames->Asset},
        {"texture_3d", SdfValueTypeNames->Asset},
        {"texture_cube", SdfValueTypeNames->Asset},
        {"texture_ptex", SdfValueTypeNames->Asset},
        {"light_profile", SdfValueTypeNames->Asset},
        {"bsdf_measurement", SdfValueTypeNames->Asset},
    };
    if (const auto found = types.find(type); found != types.end()) return found->second;
    // material, bsdf, edf, vdf, hair_bsdf, a struct, or an enum we don't know.
    return SdfValueTypeNames->Token;
}

std::string mdlModuleNameFor(const std::string& file, const std::string& root) {
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path relative = fs::path(file).lexically_normal().lexically_relative(fs::path(root).lexically_normal());
    if (relative.empty() || *relative.begin() == "..") return std::string();
    std::string name;
    for (const fs::path& part : relative.parent_path()) {
        if (part == ".") continue;
        name += "::" + part.generic_string();
    }
    return name + "::" + relative.stem().generic_string();
}

MdlModule parseMdlSource(const std::string& source, const std::string& qualifiedName, const MdlModuleResolver& resolve) {
    MdlModule module;
    module.qualifiedName = qualifiedName;
    module.read = true;
    Parser(source, module, resolve).run();
    return module;
}

MdlModule parseMdlModule(const std::string& file, const std::string& qualifiedName, const MdlModuleResolver& resolve) {
    std::ifstream in(utf8Path(file), std::ios::binary);
    if (!in) {
        MdlModule module;
        module.qualifiedName = qualifiedName;
        module.file = file;
        module.errors.push_back("Can't read " + file);
        return module;
    }
    std::stringstream text;
    text << in.rdbuf();
    MdlModule module = parseMdlSource(text.str(), qualifiedName, resolve);
    module.file = file;
    return module;
}

}  // namespace usdcc::usd
