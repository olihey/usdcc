#include "usdcc/usd/value_convert.h"

#include "usdcc/usd/value_type_info.h"
#include "value_type_dispatch.h"

#include <pxr/base/gf/color.h>
#include <pxr/base/gf/colorSpace.h>
#include <pxr/base/gf/rotation.h>
#include <pxr/base/tf/errorMark.h>
#include <pxr/usd/sdf/types.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

#ifdef __APPLE__
#include <xlocale.h>
#endif

namespace usdcc::usd {

using namespace PXR_NS;
using namespace detail;

namespace {

// --- Text --------------------------------------------------------------------------------

constexpr std::string_view kBlanks = " \t\r\n";
// What stands between the numbers of a value: "(1, 2, 3)", "1 2 3", "[1; 2; 3]".
constexpr std::string_view kSeparators = " \t\r\n,;()[]";

template <class T>
constexpr bool kIsText = std::is_same_v<T, std::string> || std::is_same_v<T, TfToken> ||
                         std::is_same_v<T, SdfAssetPath> || std::is_same_v<T, SdfPathExpression>;

std::string_view trimmed(std::string_view text) {
    const size_t first = text.find_first_not_of(kBlanks);
    if (first == std::string_view::npos) return {};
    return text.substr(first, text.find_last_not_of(kBlanks) - first + 1);
}

std::vector<std::string_view> numberTokens(std::string_view text) {
    std::vector<std::string_view> tokens;
    size_t at = 0;
    while (at < text.size()) {
        const size_t start = text.find_first_not_of(kSeparators, at);
        if (start == std::string_view::npos) break;
        size_t end = text.find_first_of(kSeparators, start);
        if (end == std::string_view::npos) end = text.size();
        tokens.push_back(text.substr(start, end - start));
        at = end;
    }
    return tokens;
}

// The shortest text that reads back as the same number.
template <class F>
std::string realText(F value) {
    if (std::isnan(value)) return "nan";
    char buffer[64];
    const std::to_chars_result result = std::to_chars(buffer, buffer + sizeof buffer, value);
    return std::string(buffer, result.ptr);
}

template <class T>
std::string numberText(const T& value) {
    if constexpr (std::is_integral_v<T>) {
        return std::to_string(+value);  // an unsigned char as a number, not a character
    } else if constexpr (std::is_same_v<T, GfHalf>) {
        return realText(static_cast<float>(value));
    } else if constexpr (std::is_floating_point_v<T>) {
        return realText(value);
    } else {
        return realText(value.GetValue());  // a time code or a duration
    }
}

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out += c; break;
        }
    }
    return out + '"';
}

// Reads the quoted text that opens at `at`, and leaves `at` after its closing quote.
bool readQuoted(std::string_view text, size_t& at, std::string& out) {
    ++at;
    while (at < text.size()) {
        const char c = text[at++];
        if (c == '"') return true;
        if (c != '\\' || at == text.size()) {
            out += c;
            continue;
        }
        const char escaped = text[at++];
        out += escaped == 'n' ? '\n' : escaped == 'r' ? '\r'
                                   : escaped == 't'   ? '\t'
                                                      : escaped;
    }
    return false;
}

// One element as text. In an array, text is quoted, so that a comma in it is no separator.
template <class T>
std::string elementText(const T& value, bool inArray) {
    if constexpr (std::is_same_v<T, bool>) {
        return value ? "true" : "false";
    } else if constexpr (kIsNumber<T>) {
        return numberText(value);
    } else if constexpr (GfIsGfVec<T>::value) {
        std::string out = "(";
        for (size_t i = 0; i < T::dimension; ++i) out += (i ? ", " : "") + numberText(value[i]);
        return out + ")";
    } else if constexpr (GfIsGfQuat<T>::value) {
        std::string out = "(" + numberText(value.GetReal());
        for (size_t i = 0; i < 3; ++i) out += ", " + numberText(value.GetImaginary()[i]);
        return out + ")";
    } else if constexpr (GfIsGfMatrix<T>::value) {
        std::string out = "(";
        for (size_t r = 0; r < T::numRows; ++r) {
            out += r ? ", (" : "(";
            for (size_t c = 0; c < T::numColumns; ++c) out += (c ? ", " : "") + numberText(value[r][c]);
            out += ")";
        }
        return out + ")";
    } else if constexpr (std::is_same_v<T, std::string>) {
        return inArray ? quoted(value) : value;
    } else if constexpr (std::is_same_v<T, TfToken>) {
        return inArray ? quoted(value.GetString()) : value.GetString();
    } else if constexpr (std::is_same_v<T, SdfAssetPath>) {
        return inArray ? quoted(value.GetAssetPath()) : value.GetAssetPath();
    } else {
        return inArray ? quoted(value.GetText()) : value.GetText();
    }
}

#ifdef __APPLE__
// Whether `token` is a number as std::from_chars() takes one: no space, no sign but a minus,
// no hexadecimal.
bool isRealText(std::string_view token) {
    if (!token.empty() && token.front() == '-') token.remove_prefix(1);
    std::string lower(token);
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower == "inf" || lower == "infinity" || lower == "nan") return true;
    const auto isDigit = [&](std::size_t at) { return at < lower.size() && lower[at] >= '0' && lower[at] <= '9'; };
    std::size_t at = 0;
    std::size_t digits = 0;
    for (; isDigit(at); ++at) ++digits;
    if (at < lower.size() && lower[at] == '.') {
        for (++at; isDigit(at); ++at) ++digits;
    }
    if (digits == 0) return false;
    if (at < lower.size() && lower[at] == 'e') {
        ++at;
        if (at < lower.size() && (lower[at] == '+' || lower[at] == '-')) ++at;
        if (!isDigit(at)) return false;
        while (isDigit(at)) ++at;
    }
    return at == lower.size();
}

// std::from_chars() for a float or a double, which libc++ has from macOS 26 on: strtod_l()
// in the C locale, whatever the program's locale is.
template <class T>
std::from_chars_result realFromChars(const char* first, const char* last, T& value) {
    if (!isRealText(std::string_view(first, static_cast<std::size_t>(last - first)))) return {first, std::errc::invalid_argument};
    static const locale_t classic = newlocale(LC_ALL_MASK, "C", nullptr);
    const std::string text(first, last);
    char* end = nullptr;
    errno = 0;
    T parsed{};
    if constexpr (std::is_same_v<T, float>) {
        parsed = strtof_l(text.c_str(), &end, classic);
    } else {
        parsed = strtod_l(text.c_str(), &end, classic);
    }
    if (end != text.c_str() + text.size()) return {first, std::errc::invalid_argument};
    if (errno == ERANGE) return {last, std::errc::result_out_of_range};
    value = parsed;
    return {last, std::errc()};
}
#else
template <class T>
std::from_chars_result realFromChars(const char* first, const char* last, T& value) {
    return std::from_chars(first, last, value);
}
#endif

bool parseDouble(std::string_view token, double& out) {
    if (!token.empty() && token.front() == '+') token.remove_prefix(1);
    if (token.empty()) return false;
    const char* end = token.data() + token.size();
    // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage): it stops at `end`, the view's own
    const std::from_chars_result result = realFromChars(token.data(), end, out);
    if (result.ptr != end) return false;
    if (result.ec == std::errc::result_out_of_range) {
        // Too large or too small for a double: infinity, or 0.
        out = std::strtod(std::string(token).c_str(), nullptr);
        return true;
    }
    return result.ec == std::errc();
}

template <class T>
bool parseNumber(std::string_view token, T& out) {
    if constexpr (std::is_integral_v<T>) {
        std::string_view digits = token;
        if (!digits.empty() && digits.front() == '+') digits.remove_prefix(1);
        const char* end = digits.data() + digits.size();
        if constexpr (std::is_signed_v<T>) {
            int64_t whole = 0;
            // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage): it stops at `end`, the view's own
            const std::from_chars_result result = std::from_chars(digits.data(), end, whole);
            if (result.ec == std::errc() && result.ptr == end && !digits.empty()) {
                if (whole < static_cast<int64_t>(std::numeric_limits<T>::lowest()) ||
                    whole > static_cast<int64_t>(std::numeric_limits<T>::max())) {
                    return false;
                }
                out = static_cast<T>(whole);
                return true;
            }
        } else {
            uint64_t whole = 0;
            // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage): it stops at `end`, the view's own
            const std::from_chars_result result = std::from_chars(digits.data(), end, whole);
            if (result.ec == std::errc() && result.ptr == end && !digits.empty()) {
                if (whole > static_cast<uint64_t>(std::numeric_limits<T>::max())) return false;
                out = static_cast<T>(whole);
                return true;
            }
        }
        // "3.0" and "1e3" are whole numbers too.
        double real = 0.0;
        if (!parseDouble(token, real) || std::round(real) != real) return false;
        if (real < static_cast<double>(std::numeric_limits<T>::lowest()) ||
            real >= std::ldexp(1.0, std::numeric_limits<T>::digits)) {
            return false;
        }
        out = static_cast<T>(real);
        return true;
    } else {
        double real = 0.0;
        if (!parseDouble(token, real)) return false;
        if constexpr (std::is_same_v<T, float> || std::is_same_v<T, GfHalf>) {
            // The shortest text of a float names it only when read as a float: read as a
            // double and rounded after, it can be the float next to it.
            std::string_view digits = token;
            if (digits.front() == '+') digits.remove_prefix(1);
            float single = 0.0f;
            const char* end = digits.data() + digits.size();
            // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage): it stops at `end`, the view's own
            const std::from_chars_result result = realFromChars(digits.data(), end, single);
            if (result.ec == std::errc() && result.ptr == end) {
                out = T(single);
                return true;
            }
        }
        if constexpr (std::is_same_v<T, float> || std::is_same_v<T, GfHalf>) {
            // Past the largest float: infinity, as a number past the largest double is.
            const double largest = static_cast<double>(std::numeric_limits<float>::max());
            const float single = std::abs(real) > largest ? std::copysign(std::numeric_limits<float>::infinity(), static_cast<float>(real))
                                                          : static_cast<float>(real);
            out = T(single);
        } else {
            out = fromDouble<T>(real);
        }
        return true;
    }
}

// How many numbers a value of T is made of: none for what isn't numbers.
template <class T>
constexpr size_t numberCountOf() {
    if constexpr (kIsNumber<T>) {
        return 1;
    } else if constexpr (GfIsGfVec<T>::value) {
        return T::dimension;
    } else if constexpr (GfIsGfQuat<T>::value) {
        return 4;
    } else if constexpr (GfIsGfMatrix<T>::value) {
        return T::numRows * T::numColumns;
    } else {
        return 0;
    }
}

// A number, vector, quaternion or matrix from numberCountOf<T>() tokens.
template <class T>
bool parseNumbers(const std::string_view* tokens, T& out) {
    if constexpr (kIsNumber<T>) {
        return parseNumber(tokens[0], out);
    } else if constexpr (GfIsGfVec<T>::value) {
        for (size_t i = 0; i < T::dimension; ++i) {
            typename T::ScalarType component{};
            if (!parseNumber(tokens[i], component)) return false;
            out[i] = component;
        }
        return true;
    } else if constexpr (GfIsGfQuat<T>::value) {
        typename T::ScalarType parts[4] = {};
        for (size_t i = 0; i < 4; ++i) {
            if (!parseNumber(tokens[i], parts[i])) return false;
        }
        out = T(parts[0], parts[1], parts[2], parts[3]);
        return true;
    } else if constexpr (GfIsGfMatrix<T>::value) {
        for (size_t r = 0; r < T::numRows; ++r) {
            for (size_t c = 0; c < T::numColumns; ++c) {
                if (!parseNumber(tokens[r * T::numColumns + c], out[r][c])) return false;
            }
        }
        return true;
    } else {
        return false;
    }
}

// Text as a string, token, asset path or path expression, as it is. False for text OpenUSD
// refuses: a path expression that doesn't parse, an asset path with control characters.
template <class T>
bool assignText(const std::string& text, T& out) {
    if constexpr (std::is_same_v<T, std::string>) {
        out = text;
        return true;
    } else if constexpr (std::is_same_v<T, TfToken>) {
        out = TfToken(text);
        return true;
    } else if constexpr (std::is_same_v<T, SdfAssetPath> || std::is_same_v<T, SdfPathExpression>) {
        TfErrorMark mark;
        T made(text);
        if (!mark.IsClean()) {
            mark.Clear();
            return false;
        }
        if constexpr (std::is_same_v<T, SdfPathExpression>) {
            if (!made.GetParseError().empty()) return false;
        }
        out = std::move(made);
        return true;
    } else {
        return false;
    }
}

bool parseBool(std::string_view text, bool& out) {
    std::string word(trimmed(text));
    std::transform(word.begin(), word.end(), word.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (word == "true" || word == "1") {
        out = true;
    } else if (word == "false" || word == "0") {
        out = false;
    } else {
        return false;
    }
    return true;
}

template <class T>
bool parseElement(std::string_view text, T& out) {
    if constexpr (std::is_same_v<T, bool>) {
        return parseBool(text, out);
    } else if constexpr (std::is_same_v<T, std::string> || std::is_same_v<T, TfToken>) {
        return assignText(std::string(text), out);
    } else if constexpr (std::is_same_v<T, SdfAssetPath>) {
        // As a layer writes it, between @s, or the bare path.
        std::string_view path = trimmed(text);
        if (path.size() >= 2 && path.front() == '@' && path.back() == '@') path = path.substr(1, path.size() - 2);
        return assignText(std::string(path), out);
    } else if constexpr (std::is_same_v<T, SdfPathExpression>) {
        return assignText(std::string(trimmed(text)), out);
    } else {
        const std::vector<std::string_view> tokens = numberTokens(text);
        return tokens.size() == numberCountOf<T>() && parseNumbers(tokens.data(), out);
    }
}

template <class T>
bool parseArray(std::string_view text, VtArray<T>& out) {
    std::string_view body = trimmed(text);
    const bool bracketed = body.size() >= 2 && body.front() == '[' && body.back() == ']';
    if (bracketed) body = body.substr(1, body.size() - 2);
    if constexpr (kIsText<T>) {
        if (bracketed) {
            // Quoted, or bare up to the next comma.
            size_t at = 0;
            while ((at = body.find_first_not_of(" \t\r\n,", at)) != std::string_view::npos) {
                T element{};
                if (body[at] == '"') {
                    std::string item;
                    if (!readQuoted(body, at, item) || !assignText(item, element)) return false;
                } else {
                    size_t end = body.find(',', at);
                    if (end == std::string_view::npos) end = body.size();
                    if (!parseElement(trimmed(body.substr(at, end - at)), element)) return false;
                    at = end;
                }
                out.push_back(element);
            }
        } else {
            // One a line.
            size_t at = 0;
            while (at < body.size()) {
                size_t end = body.find('\n', at);
                if (end == std::string_view::npos) end = body.size();
                const std::string_view line = trimmed(body.substr(at, end - at));
                T element{};
                if (!line.empty()) {
                    if (!parseElement(line, element)) return false;
                    out.push_back(element);
                }
                at = end + 1;
            }
        }
        return true;
    } else if constexpr (std::is_same_v<T, bool>) {
        for (const std::string_view token : numberTokens(body)) {
            bool element = false;
            if (!parseBool(token, element)) return false;
            out.push_back(element);
        }
        return true;
    } else {
        // However they are grouped: every numberCountOf<T>() numbers are an element.
        const std::vector<std::string_view> tokens = numberTokens(body);
        const size_t each = numberCountOf<T>();
        if (tokens.size() % each != 0) return false;
        out.resize(tokens.size() / each);
        T* elements = out.data();
        for (size_t i = 0; i < out.size(); ++i) {
            if (!parseNumbers(tokens.data() + i * each, elements[i])) return false;
        }
        return true;
    }
}

// --- One element, between two types --------------------------------------------------------

constexpr int kMaxNumbers = 16;  // a matrix4d

// An element on its way from the source's type to the target's: numbers, a bool or text,
// whatever C++ type held it.
struct Canon {
    enum class Kind {
        Numbers,
        Bool,
        Text
    };
    enum class Exact {
        No,
        Signed,
        Unsigned
    };
    Kind kind = Kind::Numbers;
    int count = 0;
    double n[kMaxNumbers] = {};  // a quaternion real part first, a matrix row by row
    // A single integer, exactly: a double has no room for every int64 past 2^53.
    Exact exact = Exact::No;
    int64_t si = 0;
    uint64_t ui = 0;
    bool flag = false;
    std::string text;      // an asset's path as written
    std::string resolved;  // an asset's resolved path
};

// What converting went through: whether anything was lost, and why it stopped.
struct Outcome {
    bool lossy = false;
    std::string reason;
};

template <class S>
void readElement(const void* element, Canon& c) {
    const S& value = *static_cast<const S*>(element);
    c.exact = Canon::Exact::No;
    if constexpr (std::is_same_v<S, bool>) {
        c.kind = Canon::Kind::Bool;
        c.flag = value;
    } else if constexpr (kIsNumber<S>) {
        c.kind = Canon::Kind::Numbers;
        c.count = 1;
        c.n[0] = toDouble(value);
        if constexpr (std::is_integral_v<S> && std::is_signed_v<S>) {
            c.exact = Canon::Exact::Signed;
            c.si = value;
        } else if constexpr (std::is_integral_v<S>) {
            c.exact = Canon::Exact::Unsigned;
            c.ui = value;
        }
    } else if constexpr (GfIsGfVec<S>::value) {
        c.kind = Canon::Kind::Numbers;
        c.count = static_cast<int>(S::dimension);
        for (size_t i = 0; i < S::dimension; ++i) c.n[i] = toDouble(value[i]);
    } else if constexpr (GfIsGfQuat<S>::value) {
        c.kind = Canon::Kind::Numbers;
        c.count = 4;
        c.n[0] = toDouble(value.GetReal());
        for (size_t i = 0; i < 3; ++i) c.n[i + 1] = toDouble(value.GetImaginary()[i]);
    } else if constexpr (GfIsGfMatrix<S>::value) {
        c.kind = Canon::Kind::Numbers;
        c.count = static_cast<int>(S::numRows * S::numColumns);
        for (size_t r = 0; r < S::numRows; ++r) {
            for (size_t col = 0; col < S::numColumns; ++col) c.n[r * S::numColumns + col] = value[r][col];
        }
    } else {
        c.kind = Canon::Kind::Text;
        c.resolved.clear();
        if constexpr (std::is_same_v<S, std::string>) {
            c.text = value;
        } else if constexpr (std::is_same_v<S, TfToken>) {
            c.text = value.GetString();
        } else if constexpr (std::is_same_v<S, SdfAssetPath>) {
            c.text = value.GetAssetPath();
            c.resolved = value.GetResolvedPath();
        } else {
            c.text = value.GetText();
        }
    }
}

template <class S>
std::string readText(const void* element) {
    return elementText(*static_cast<const S*>(element), /*inArray=*/false);
}

// Whether the element's double says all of its integer: one past 2^53 may not fit.
bool exactAsReal(const Canon& c) {
    if (c.exact == Canon::Exact::Signed) return c.n[0] >= -0x1p63 && c.n[0] < 0x1p63 && static_cast<int64_t>(c.n[0]) == c.si;
    if (c.exact == Canon::Exact::Unsigned) return c.n[0] < 0x1p64 && static_cast<uint64_t>(c.n[0]) == c.ui;
    return true;
}

// `real` as a T, and whether that changed it.
template <class T>
T castReal(double real, bool& lossy) {
    if constexpr (std::is_integral_v<T>) {
        if (std::isnan(real)) {
            lossy = true;
            return T(0);
        }
        const double whole = std::round(real);
        if (whole != real) lossy = true;
        // The largest T as a double can be one too many (2^63 for an int64), so the upper
        // bound is the power of two above it.
        if (whole < static_cast<double>(std::numeric_limits<T>::lowest())) {
            lossy = true;
            return std::numeric_limits<T>::lowest();
        }
        if (whole >= std::ldexp(1.0, std::numeric_limits<T>::digits)) {
            lossy = true;
            return std::numeric_limits<T>::max();
        }
        return static_cast<T>(whole);
    } else if constexpr (std::is_same_v<T, GfHalf> || std::is_same_v<T, float>) {
        const double largest = std::is_same_v<T, float> ? static_cast<double>(std::numeric_limits<float>::max()) : 65504.0;
        const double fitted = std::isfinite(real) && std::abs(real) > largest ? std::copysign(largest, real) : real;
        const T result(static_cast<float>(fitted));
        if (!std::isnan(real) && static_cast<double>(static_cast<float>(result)) != real) lossy = true;
        return result;
    } else {
        return fromDouble<T>(real);  // a double, a time code or a duration
    }
}

template <class T>
T writeNumber(const Canon& c, bool& lossy) {
    using Limits = std::numeric_limits<T>;
    if constexpr (std::is_integral_v<T>) {
        if (c.exact == Canon::Exact::Signed) {
            if constexpr (std::is_signed_v<T>) {
                if (c.si < static_cast<int64_t>(Limits::lowest()) || c.si > static_cast<int64_t>(Limits::max())) {
                    lossy = true;
                    return c.si < 0 ? Limits::lowest() : Limits::max();
                }
            } else if (c.si < 0 || static_cast<uint64_t>(c.si) > static_cast<uint64_t>(Limits::max())) {
                lossy = true;
                return c.si < 0 ? T(0) : Limits::max();
            }
            return static_cast<T>(c.si);
        }
        if (c.exact == Canon::Exact::Unsigned) {
            if (c.ui > static_cast<uint64_t>(Limits::max())) {
                lossy = true;
                return Limits::max();
            }
            return static_cast<T>(c.ui);
        }
    } else if (!exactAsReal(c)) {
        lossy = true;
    }
    return castReal<T>(c.n[0], lossy);
}

// The element as a T. False, with the reason, when it can't be one.
template <class T>
bool writeElement(const Canon& c, T& out, Outcome& outcome) {
    const auto misfit = [&outcome]() {
        outcome.reason = "The value isn't of the type it says";
        return false;
    };
    if constexpr (std::is_same_v<T, bool>) {
        if (c.kind != Canon::Kind::Bool) return misfit();
        out = c.flag;
    } else if constexpr (kIsText<T>) {
        if (c.kind != Canon::Kind::Text) return misfit();
        if constexpr (std::is_same_v<T, SdfAssetPath>) {
            if (!c.resolved.empty()) {
                out = SdfAssetPath(c.text, c.resolved);
                return true;
            }
        }
        if (!assignText(c.text, out)) {
            outcome.reason = "\"" + c.text + (std::is_same_v<T, SdfPathExpression> ? "\" isn't a path expression" : "\" isn't an asset path");
            return false;
        }
    } else {
        if (c.kind != Canon::Kind::Numbers || c.count != static_cast<int>(numberCountOf<T>())) return misfit();
        if constexpr (kIsNumber<T>) {
            out = writeNumber<T>(c, outcome.lossy);
        } else if constexpr (GfIsGfVec<T>::value) {
            for (size_t i = 0; i < T::dimension; ++i) out[i] = castReal<typename T::ScalarType>(c.n[i], outcome.lossy);
        } else if constexpr (GfIsGfQuat<T>::value) {
            using Scalar = typename T::ScalarType;
            out = T(castReal<Scalar>(c.n[0], outcome.lossy), castReal<Scalar>(c.n[1], outcome.lossy),
                    castReal<Scalar>(c.n[2], outcome.lossy), castReal<Scalar>(c.n[3], outcome.lossy));
        } else {
            for (size_t r = 0; r < T::numRows; ++r) {
                for (size_t col = 0; col < T::numColumns; ++col) out[r][col] = c.n[r * T::numColumns + col];
            }
        }
    }
    return true;
}

// --- The rules (docs/done/VALUE_CLIPBOARD.md §3.1) -------------------------------------------

enum class TypeKind {
    Bool,
    Number,
    Vector,
    Quaternion,
    Matrix,
    Text,
    Asset,
    None  // opaque, group, a type this build doesn't know
};

TypeKind kindOf(const ValueTypeInfo& info) {
    switch (info.scalarKind) {
        case ScalarKind::Bool: return TypeKind::Bool;
        case ScalarKind::String:
        case ScalarKind::Token:
        case ScalarKind::PathExpression: return TypeKind::Text;
        case ScalarKind::Asset: return TypeKind::Asset;
        case ScalarKind::Opaque:
        case ScalarKind::Unknown: return TypeKind::None;
        default: break;
    }
    switch (info.shape) {
        case ValueShape::Scalar: return TypeKind::Number;
        case ValueShape::Vector: return TypeKind::Vector;
        case ValueShape::Quaternion: return TypeKind::Quaternion;
        case ValueShape::Matrix: return TypeKind::Matrix;
    }
    return TypeKind::None;
}

enum class Op {
    Copy,  // as it is, cast to the target's precision when it's written
    Replicate,
    Component,
    Average,
    Length,
    Luminance,
    Pad,
    Truncate,
    BoolToNumber,
    NumberToBool,
    QuatToMatrix,
    MatrixToQuat,
    Matrix3To4,
    Matrix4To3,
    AssetResolved,
    ToText,
    FromText
};

// What is done to every element, chosen once from the two types.
struct Rule {
    Op op = Op::Copy;
    int component = 0;      // Component: which one
    int count = 0;          // how many numbers the target has; Average: how many it is over
    bool alphaOne = false;  // the target is a color4, whose alpha isn't 0 when it has to be made up
    Fidelity fidelity = Fidelity::Lossless;  // when nothing more is lost on the way
    std::string label;
    // A color is taken from one color space to another first: both, or neither.
    std::optional<GfColorSpace> colorFrom;
    std::optional<GfColorSpace> colorTo;
};

Rule makeRule(Op op, Fidelity fidelity, std::string label = {}) {
    Rule rule;
    rule.op = op;
    rule.fidelity = fidelity;
    rule.label = std::move(label);
    return rule;
}

// The ways an element of `source` becomes one of `target`: none, with `reason`, when there
// is no rule. `firstResolved`: the first element is an asset path that resolves.
std::vector<Rule> elementRules(const ValueTypeInfo& source, const ValueTypeInfo& target, bool firstResolved, std::string& reason) {
    const std::string sourceName = source.scalarTypeName.GetAsToken().GetString();
    const std::string targetName = target.scalarTypeName.GetAsToken().GetString();
    const TypeKind from = kindOf(source);
    const TypeKind to = kindOf(target);
    if (from == TypeKind::None || to == TypeKind::None) {
        reason = (from == TypeKind::None ? sourceName : targetName) + " has no value";
        return {};
    }
    if (source.scalarTypeName.GetType() == target.scalarTypeName.GetType()) return {makeRule(Op::Copy, Fidelity::Same)};

    const bool textTarget = target.scalarKind == ScalarKind::String || target.scalarKind == ScalarKind::Token;
    const bool textSource = source.scalarKind == ScalarKind::String || source.scalarKind == ScalarKind::Token;
    const int count = target.numberCount();
    const bool alphaOne = target.role == SdfValueRoleNames->Color && target.components == 4;
    Rule rule;
    rule.count = count;
    rule.alphaOne = alphaOne;

    // As text: a number, vector, quaternion, matrix or bool onto a string.
    if (target.scalarKind == ScalarKind::String && from != TypeKind::Text && from != TypeKind::Asset) {
        return {makeRule(Op::ToText, Fidelity::Lossless)};
    }
    // From text: a string or token onto one of those.
    if (textSource && to != TypeKind::Text && to != TypeKind::Asset) return {makeRule(Op::FromText, Fidelity::Lossless)};

    switch (from) {
        case TypeKind::Bool:
            if (to == TypeKind::Number) return {makeRule(Op::BoolToNumber, Fidelity::Lossless)};
            break;
        case TypeKind::Number:
            if (to == TypeKind::Bool) return {makeRule(Op::NumberToBool, Fidelity::Lossless)};
            if (to == TypeKind::Number) return {makeRule(Op::Copy, Fidelity::Lossless)};
            if (to == TypeKind::Vector) {
                rule.op = Op::Replicate;
                return {rule};
            }
            break;
        case TypeKind::Vector:
            if (to == TypeKind::Number) {
                // Something has to go: which component, or all of them as one number.
                std::vector<Rule> rules;
                const std::vector<std::string> labels = source.componentLabels();
                for (int i = 0; i < source.components; ++i) {
                    Rule one = makeRule(Op::Component, Fidelity::Lossy, labels[static_cast<size_t>(i)]);
                    one.component = i;
                    rules.push_back(one);
                }
                const bool color = source.role == SdfValueRoleNames->Color;
                // A color's alpha is no part of how bright it is.
                Rule average = makeRule(Op::Average, Fidelity::Lossy, "Average");
                average.count = color ? std::min(source.components, 3) : source.components;
                rules.push_back(average);
                if (color && source.components >= 3) {
                    rules.push_back(makeRule(Op::Luminance, Fidelity::Lossy, "Luminance"));
                } else if (!color) {
                    rules.push_back(makeRule(Op::Length, Fidelity::Lossy, "Length"));
                }
                return rules;
            }
            if (to == TypeKind::Vector) {
                if (target.components > source.components) {
                    rule.op = Op::Pad;
                } else if (target.components < source.components) {
                    rule.op = Op::Truncate;
                    rule.fidelity = Fidelity::Lossy;
                }
                return {rule};
            }
            if (to == TypeKind::Quaternion && source.components == 4) {
                reason = "Nothing says which of the four numbers is the quaternion's real part";
                return {};
            }
            break;
        case TypeKind::Quaternion:
            if (to == TypeKind::Quaternion) return {makeRule(Op::Copy, Fidelity::Lossless)};
            if (to == TypeKind::Matrix && target.components >= 3) {
                rule.op = Op::QuatToMatrix;
                return {rule};
            }
            if (to == TypeKind::Vector && target.components == 4) {
                reason = "Nothing says which of the four numbers is the quaternion's real part";
                return {};
            }
            break;
        case TypeKind::Matrix:
            if (to == TypeKind::Quaternion && source.components >= 3) return {makeRule(Op::MatrixToQuat, Fidelity::Lossless)};
            if (to == TypeKind::Matrix && source.components == 3 && target.components == 4) {
                return {makeRule(Op::Matrix3To4, Fidelity::Lossless)};
            }
            if (to == TypeKind::Matrix && source.components == 4 && target.components == 3) {
                return {makeRule(Op::Matrix4To3, Fidelity::Lossless)};
            }
            break;
        case TypeKind::Text:
            // A path expression is text, but no path to a file.
            if (to == TypeKind::Text || (to == TypeKind::Asset && textSource)) return {makeRule(Op::Copy, Fidelity::Lossless)};
            break;
        case TypeKind::Asset:
            if (textTarget) {
                if (!firstResolved) return {makeRule(Op::Copy, Fidelity::Lossless)};
                return {makeRule(Op::Copy, Fidelity::Lossless, "As Written"), makeRule(Op::AssetResolved, Fidelity::Lossless, "Resolved")};
            }
            break;
        case TypeKind::None: break;
    }
    reason = sourceName + " doesn't convert to " + targetName;
    return {};
}

// The OpenUSD color space a name stands for when a color is converted: the working space,
// linear Rec. 709, for none. Nothing for one that isn't a color's (data, raw, identity,
// unknown) or that OpenUSD doesn't know.
std::optional<TfToken> convertibleColorSpace(const TfToken& name) {
    if (name.IsEmpty()) return GfColorSpaceNames->LinearRec709;
    for (const TfToken& none :
         {GfColorSpaceNames->Data, GfColorSpaceNames->Raw, GfColorSpaceNames->Identity, GfColorSpaceNames->Unknown}) {
        if (name == none) return std::nullopt;
    }
    if (!GfColorSpace::IsValid(name)) return std::nullopt;
    return name;
}

// Each rule twice when a color goes from one color space to another: converted, and its
// numbers as they are (docs/done/VALUE_CLIPBOARD.md §5.1).
std::vector<Rule> withColorSpaces(const std::vector<Rule>& rules, const ValueTypeInfo& source, const ValueTypeInfo& target,
                                  const ValueLimits& limits) {
    const bool colors = source.role == SdfValueRoleNames->Color && target.role == SdfValueRoleNames->Color &&
                        source.components >= 3 && target.components >= 3;
    if (!colors) return rules;
    const std::optional<TfToken> from = convertibleColorSpace(limits.sourceColorSpace);
    const std::optional<TfToken> to = convertibleColorSpace(limits.targetColorSpace);
    if (!from || !to || *from == *to) return rules;
    std::vector<Rule> both;
    for (const Rule& rule : rules) {
        const std::string prefix = rule.label.empty() ? std::string() : rule.label + ": ";
        Rule converted = rule;
        converted.colorFrom = GfColorSpace(*from);
        converted.colorTo = GfColorSpace(*to);
        converted.fidelity = std::max(rule.fidelity, Fidelity::Lossless);
        converted.label = prefix + "Converted to " + to->GetString();
        both.push_back(converted);
        Rule asIs = rule;
        asIs.label = prefix + "Numbers as They Are (" + from->GetString() + ")";
        both.push_back(asIs);
    }
    return both;
}

// Whether a 3x3 matrix only rotates: no scale, no shear, no mirror.
bool isRotation(const GfMatrix3d& matrix) {
    if (matrix.GetDeterminant() <= 0.0) return false;
    const GfMatrix3d product = matrix * matrix.GetTranspose();
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            if (std::abs(product[r][c] - (r == c ? 1.0 : 0.0)) > 1e-6) return false;
        }
    }
    return true;
}

// Turns the source's element into what the target is made of. False, with the reason, for
// an element the rule has no answer for.
bool applyRule(const Rule& rule, Canon& c, Outcome& outcome) {
    switch (rule.op) {
        case Op::Copy:
        case Op::ToText:
        case Op::FromText: break;
        case Op::Replicate:
            if (!exactAsReal(c)) outcome.lossy = true;
            for (int i = 1; i < rule.count; ++i) c.n[i] = c.n[0];
            if (rule.alphaOne) c.n[3] = 1.0;
            c.count = rule.count;
            c.exact = Canon::Exact::No;
            break;
        case Op::Component:
            c.n[0] = c.n[rule.component];
            c.count = 1;
            break;
        case Op::Average: {
            double sum = 0.0;
            const int over = rule.count;
            for (int i = 0; i < over; ++i) sum += c.n[i];
            c.n[0] = sum / over;
            c.count = 1;
            break;
        }
        case Op::Length: {
            double sum = 0.0;
            for (int i = 0; i < c.count; ++i) sum += c.n[i] * c.n[i];
            c.n[0] = std::sqrt(sum);
            c.count = 1;
            break;
        }
        case Op::Luminance:
            // Rec. 709's weights, which is what a linear color in USD's default space has.
            c.n[0] = 0.2126 * c.n[0] + 0.7152 * c.n[1] + 0.0722 * c.n[2];
            c.count = 1;
            break;
        case Op::Pad:
            for (int i = c.count; i < rule.count; ++i) c.n[i] = 0.0;
            if (rule.alphaOne) c.n[3] = 1.0;
            c.count = rule.count;
            break;
        case Op::Truncate: c.count = rule.count; break;
        case Op::BoolToNumber:
            c.kind = Canon::Kind::Numbers;
            c.count = 1;
            c.n[0] = c.flag ? 1.0 : 0.0;
            c.exact = Canon::Exact::Unsigned;
            c.ui = c.flag ? 1 : 0;
            break;
        case Op::NumberToBool:
            if (c.n[0] != 0.0 && c.n[0] != 1.0) outcome.lossy = true;
            c.flag = c.exact == Canon::Exact::Signed ? c.si != 0 : c.exact == Canon::Exact::Unsigned ? c.ui != 0
                                                                                                     : c.n[0] != 0.0;
            c.kind = Canon::Kind::Bool;
            break;
        case Op::QuatToMatrix: {
            GfQuatd quat(c.n[0], GfVec3d(c.n[1], c.n[2], c.n[3]));
            const double length = quat.GetLength();
            if (!(length > 1e-12)) {
                outcome.reason = "A quaternion of length 0 is no rotation";
                return false;
            }
            // A unit quaternion in half precision is this far from length 1.
            if (std::abs(length - 1.0) > 1e-3) outcome.lossy = true;
            const GfMatrix3d rotation(quat / length);
            if (rule.count == 9) {
                for (int i = 0; i < 9; ++i) c.n[i] = rotation[i / 3][i % 3];
            } else {
                for (int i = 0; i < 16; ++i) {
                    const int r = i / 4;
                    const int col = i % 4;
                    c.n[i] = r < 3 && col < 3 ? rotation[r][col] : r == col ? 1.0
                                                                            : 0.0;
                }
            }
            c.count = rule.count;
            break;
        }
        case Op::MatrixToQuat: {
            GfMatrix3d rotation(1.0);
            if (c.count == 16) {
                rotation.Set(c.n[0], c.n[1], c.n[2], c.n[4], c.n[5], c.n[6], c.n[8], c.n[9], c.n[10]);
                // What a quaternion has no place for: a translation, a projection.
                if (c.n[3] != 0.0 || c.n[7] != 0.0 || c.n[11] != 0.0 || c.n[12] != 0.0 || c.n[13] != 0.0 || c.n[14] != 0.0 ||
                    c.n[15] != 1.0) {
                    outcome.lossy = true;
                }
            } else {
                rotation.Set(c.n[0], c.n[1], c.n[2], c.n[3], c.n[4], c.n[5], c.n[6], c.n[7], c.n[8]);
            }
            if (std::abs(rotation.GetDeterminant()) < 1e-12) {
                outcome.reason = "The matrix has no rotation";
                return false;
            }
            if (!isRotation(rotation)) outcome.lossy = true;
            const GfQuatd quat = rotation.GetOrthonormalized(/*issueWarning=*/false).ExtractRotation().GetQuat();
            c.n[0] = quat.GetReal();
            for (int i = 0; i < 3; ++i) c.n[i + 1] = quat.GetImaginary()[i];
            c.count = 4;
            break;
        }
        case Op::Matrix3To4: {
            double wide[16];
            for (int i = 0; i < 16; ++i) {
                const int r = i / 4;
                const int col = i % 4;
                wide[i] = r < 3 && col < 3 ? c.n[r * 3 + col] : r == col ? 1.0
                                                                         : 0.0;
            }
            std::copy(wide, wide + 16, c.n);
            c.count = 16;
            break;
        }
        case Op::Matrix4To3: {
            if (c.n[3] != 0.0 || c.n[7] != 0.0 || c.n[11] != 0.0 || c.n[12] != 0.0 || c.n[13] != 0.0 || c.n[14] != 0.0 ||
                c.n[15] != 1.0) {
                outcome.lossy = true;
            }
            for (int i = 0; i < 9; ++i) c.n[i] = c.n[(i / 3) * 4 + i % 3];
            c.count = 9;
            break;
        }
        case Op::AssetResolved:
            if (c.resolved.empty()) {
                outcome.reason = "\"" + c.text + "\" doesn't resolve";
                return false;
            }
            c.text = c.resolved;
            break;
    }
    return true;
}

// The limits that mean something for the target's type.
struct ActiveLimits {
    const std::vector<TfToken>* tokens = nullptr;
    const std::vector<int>* ints = nullptr;
    const std::pair<double, double>* range = nullptr;

    bool any() const { return tokens || ints || range; }
};

ActiveLimits limitsFor(const ValueLimits& limits, const ValueTypeInfo& target) {
    ActiveLimits active;
    const TypeKind kind = kindOf(target);
    if (!limits.allowedTokens.empty() && (target.scalarKind == ScalarKind::Token || target.scalarKind == ScalarKind::String)) {
        active.tokens = &limits.allowedTokens;
    }
    if (!limits.intOptions.empty() && target.scalarKind == ScalarKind::Int && kind == TypeKind::Number) active.ints = &limits.intOptions;
    if (limits.hardRange && limits.hardRange->first <= limits.hardRange->second && (kind == TypeKind::Number || kind == TypeKind::Vector)) {
        active.range = &*limits.hardRange;
    }
    return active;
}

bool applyLimits(const ActiveLimits& limits, Canon& c, Outcome& outcome) {
    if (limits.tokens && c.kind == Canon::Kind::Text) {
        const auto same = [&c](const TfToken& token) { return token.GetString() == c.text; };
        if (std::none_of(limits.tokens->begin(), limits.tokens->end(), same)) {
            outcome.reason = "\"" + c.text + "\" isn't one of the values it takes";
            return false;
        }
    }
    if (limits.range && c.kind == Canon::Kind::Numbers) {
        for (int i = 0; i < c.count; ++i) {
            if (std::isnan(c.n[i])) continue;
            const double clamped = std::clamp(c.n[i], limits.range->first, limits.range->second);
            if (clamped == c.n[i]) continue;
            c.n[i] = clamped;
            c.exact = Canon::Exact::No;
            outcome.lossy = true;
        }
    }
    if (limits.ints && c.kind == Canon::Kind::Numbers && c.count == 1) {
        bool rounded = false;
        const int whole = writeNumber<int>(c, rounded);
        if (std::find(limits.ints->begin(), limits.ints->end(), whole) == limits.ints->end()) {
            outcome.reason = std::to_string(whole) + " isn't one of the values it takes";
            return false;
        }
    }
    return true;
}

// --- A whole value ---------------------------------------------------------------------------

// The source's elements, whatever their type: one for a value that isn't an array.
struct Source {
    const void* data = nullptr;
    size_t stride = 0;
    size_t size = 0;
    void (*read)(const void*, Canon&) = nullptr;
    std::string (*text)(const void*) = nullptr;

    const void* at(size_t index) const { return static_cast<const char*>(data) + index * stride; }
};

// False when `value` doesn't hold what `info` says.
bool makeSource(const VtValue& value, const ValueTypeInfo& info, Source& source) {
    bool held = false;
    visitType(info.scalarTypeName.GetType(), [&]<class S>() {
        if (info.isArray) {
            if (!value.IsHolding<VtArray<S>>()) return;
            const VtArray<S>& array = value.UncheckedGet<VtArray<S>>();
            source.data = array.cdata();
            source.size = array.size();
        } else {
            if (!value.IsHolding<S>()) return;
            source.data = &value.UncheckedGet<S>();
            source.size = 1;
        }
        source.stride = sizeof(S);
        source.read = &readElement<S>;
        source.text = &readText<S>;
        held = true;
    });
    return held;
}

// The first `count` elements of `source` as Ts, by `rule`: an array of them, or the one. An
// empty value, with the outcome's reason, when one of them can't be converted.
template <class T>
VtValue convertTo(const Source& source, size_t count, const Rule& rule, const ActiveLimits& limits, bool asArray,
                  const std::string& targetName, Outcome& outcome) {
    VtArray<T> out(count);
    T* elements = out.data();
    Canon c;
    for (size_t i = 0; i < count; ++i) {
        const void* element = source.at(i);
        if (rule.fidelity == Fidelity::Same && !limits.any()) {
            // The same C++ type, in another shape: the element as it is.
            elements[i] = *static_cast<const T*>(element);
            continue;
        }
        if (rule.op == Op::FromText) {
            source.read(element, c);
            T parsed{};
            if (!parseElement(std::string_view(c.text), parsed)) {
                outcome.reason = "\"" + c.text + "\" isn't a " + targetName;
                return {};
            }
            // Back through the limits, as any other element.
            readElement<T>(&parsed, c);
        } else if (rule.op == Op::ToText) {
            c.kind = Canon::Kind::Text;
            c.text = source.text(element);
            c.resolved.clear();
        } else {
            source.read(element, c);
            if (rule.colorFrom && c.kind == Canon::Kind::Numbers && c.count >= 3) {
                // The alpha, a fourth number, is no part of the color.
                const GfVec3f rgb(static_cast<float>(c.n[0]), static_cast<float>(c.n[1]), static_cast<float>(c.n[2]));
                const GfVec3f moved = GfColor(GfColor(rgb, *rule.colorFrom), *rule.colorTo).GetRGB();
                for (int k = 0; k < 3; ++k) c.n[k] = moved[k];
            }
            if (!applyRule(rule, c, outcome)) return {};
        }
        if (limits.any() && !applyLimits(limits, c, outcome)) return {};
        if (!writeElement(c, elements[i], outcome)) return {};
    }
    if (asArray) return VtValue(out);
    return VtValue(elements[0]);
}

std::vector<Conversion> impossible(std::string reason) {
    Conversion none;
    none.reason = std::move(reason);
    return {none};
}

Fidelity worse(Fidelity a, Fidelity b) { return a > b ? a : b; }

}  // namespace

std::vector<Conversion> conversions(const VtValue& value, const SdfValueTypeName& source, const SdfValueTypeName& target,
                                    const ValueLimits& limits) {
    if (!source || !target) return impossible("The type isn't known");
    if (value.IsEmpty()) return impossible("There is no value");
    const ValueTypeInfo from = ValueTypeInfo::classify(source);
    const ValueTypeInfo to = ValueTypeInfo::classify(target);
    const std::string sourceName = source.GetAsToken().GetString();
    const std::string targetName = to.scalarTypeName.GetAsToken().GetString();

    Source elements;
    if (kindOf(from) != TypeKind::None && !makeSource(value, from, elements)) return impossible("The value isn't a " + sourceName);

    // An array onto a single value keeps one element, a single value onto an array is one.
    size_t count = elements.size;
    Fidelity atBest = Fidelity::Same;
    std::string prefix;
    if (from.isArray && !to.isArray) {
        if (count == 0) return impossible("The array is empty");
        atBest = count == 1 ? Fidelity::Lossless : Fidelity::Lossy;
        if (count > 1) prefix = "First of " + std::to_string(count);
        count = 1;
    } else if (!from.isArray && to.isArray) {
        atBest = Fidelity::Lossless;
    }

    bool firstResolved = false;
    if (kindOf(from) == TypeKind::Asset && count > 0) {
        Canon first;
        elements.read(elements.at(0), first);
        firstResolved = !first.resolved.empty();
    }
    std::string reason;
    const std::vector<Rule> rules = withColorSpaces(elementRules(from, to, firstResolved, reason), from, to, limits);
    if (rules.empty()) return impossible(reason);

    const ActiveLimits active = limitsFor(limits, to);
    std::vector<Conversion> ways;
    for (const Rule& rule : rules) {
        Conversion way;
        way.label = prefix.empty() || rule.label.empty() ? prefix + rule.label : prefix + ": " + rule.label;
        if (rule.fidelity == Fidelity::Same && from.isArray == to.isArray && !active.any()) {
            // Nothing to do, and an array's data stays shared.
            way.value = value;
            way.fidelity = Fidelity::Same;
            ways.push_back(std::move(way));
            continue;
        }
        Outcome outcome;
        visitType(to.scalarTypeName.GetType(), [&]<class T>() {
            way.value = convertTo<T>(elements, count, rule, active, to.isArray, targetName, outcome);
        });
        if (way.value.IsEmpty()) {
            if (reason.empty()) reason = outcome.reason.empty() ? sourceName + " doesn't convert to " + targetName : outcome.reason;
            continue;
        }
        way.fidelity = worse(worse(rule.fidelity, atBest), outcome.lossy ? Fidelity::Lossy : Fidelity::Same);
        ways.push_back(std::move(way));
    }
    if (ways.empty()) return impossible(reason);
    return ways;
}

VtValue valueFromText(const std::string& text, const SdfValueTypeName& target) {
    VtValue result;
    if (!target) return result;
    const bool array = target.IsArray();
    visitType(target.GetScalarType().GetType(), [&]<class T>() {
        if (array) {
            VtArray<T> elements;
            if (parseArray(std::string_view(text), elements)) result = VtValue(elements);
        } else {
            T element{};
            if (parseElement(std::string_view(text), element)) result = VtValue(element);
        }
    });
    return result;
}

std::string valueAsText(const VtValue& value) {
    std::string text;
    if (value.IsArrayValued()) {
        visitArray(value, [&]<class T>() {
            const VtArray<T>& array = value.UncheckedGet<VtArray<T>>();
            text = "[";
            for (size_t i = 0; i < array.size(); ++i) text += (i ? ", " : "") + elementText(array.cdata()[i], /*inArray=*/true);
            text += "]";
        });
    } else {
        visitType(value.GetType(), [&]<class T>() { text = elementText(value.UncheckedGet<T>(), /*inArray=*/false); });
    }
    return text;
}

}  // namespace usdcc::usd
