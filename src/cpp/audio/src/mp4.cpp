#include "mp4.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <string>
#include <string_view>

namespace usdcc::audio {
namespace {

using Bytes = std::span<const std::byte>;

// The number of `size` bytes at `at`, the highest first. 0 past the end.
std::uint64_t numberAt(Bytes bytes, std::size_t at, std::size_t size) {
    if (at > bytes.size() || size > bytes.size() - at) return 0;
    std::uint64_t number = 0;
    for (const std::byte byte : bytes.subspan(at, size)) number = number << 8 | std::to_integer<std::uint64_t>(byte);
    return number;
}

bool saysAt(Bytes bytes, std::size_t at, std::string_view text) {
    if (at > bytes.size() || text.size() > bytes.size() - at) return false;
    return std::equal(text.begin(), text.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at),
                      [](char c, std::byte byte) { return static_cast<std::byte>(c) == byte; });
}

// Calls `visit(content)` for each box called `name` right inside `parent`, until it gives true.
template <typename Visit>
void forEachBox(Bytes parent, std::string_view name, Visit&& visit) {
    while (parent.size() >= 8) {
        std::uint64_t size = numberAt(parent, 0, 4);
        std::size_t header = 8;
        if (size == 1) {
            size = numberAt(parent, 8, 8);
            header = 16;
        } else if (size == 0) {
            size = parent.size();  // to the end
        }
        if (size < header || size > parent.size()) return;
        const auto whole = static_cast<std::size_t>(size);
        if (saysAt(parent, 4, name) && visit(parent.subspan(header, whole - header))) return;
        parent = parent.subspan(whole);
    }
}

// The first box at the end of `path`. Empty: there is none.
Bytes findBox(Bytes parent, std::initializer_list<std::string_view> path) {
    for (const std::string_view name : path) {
        Bytes found;
        forEachBox(parent, name, [&](Bytes content) {
            found = content;
            return true;
        });
        parent = found;
    }
    return parent;
}

// The units a second and how many of them, of an `mvhd` or `mdhd`.
struct Times {
    double perSecond = 0.0;
    double duration = 0.0;
};
Times timesOf(Bytes header) {
    const bool wide = numberAt(header, 0, 1) == 1;
    return {static_cast<double>(numberAt(header, wide ? 20 : 12, 4)), static_cast<double>(numberAt(header, wide ? 24 : 16, wide ? 8 : 4))};
}

std::optional<HeardPart> fromEditList(Bytes list, const Times& movie, const Times& media) {
    const bool wide = numberAt(list, 0, 1) == 1;
    const std::size_t field = wide ? 8 : 4;
    const std::size_t entry = 2 * field + 4;
    const std::uint64_t entries = std::min<std::uint64_t>(numberAt(list, 4, 4), list.size() / entry);
    std::optional<HeardPart> part;
    for (std::size_t i = 0; i < entries; ++i) {
        const std::size_t at = 8 + i * entry;
        const std::uint64_t start = numberAt(list, at + field, field);
        if (start == (wide ? UINT64_MAX : UINT32_MAX)) continue;  // a pause, no part of the file
        if (part) return std::nullopt;                            // cut together from several
        part = {static_cast<double>(start) / media.perSecond, static_cast<double>(numberAt(list, at, field)) / movie.perSecond};
        // Without a length: all the rest.
        if (part->length <= 0.0) part->length = media.duration / media.perSecond - part->start;
    }
    return part;
}

// " 00000000 00000840 0000037C 000000000000AC44 ...", in hexadecimal: nothing, the samples in
// front, those behind, and the ones between them.
std::optional<HeardPart> fromItunes(Bytes movieBox, const Times& media) {
    constexpr std::string_view kName = "iTunSMPB";
    constexpr std::string_view kData = "data";
    const auto search = [&](Bytes in, std::string_view text) -> Bytes {
        for (std::size_t i = 0; i + text.size() <= in.size(); ++i) {
            if (saysAt(in, i, text)) return in.subspan(i + text.size());
        }
        return {};
    };
    const Bytes tags = findBox(movieBox, {"udta"});
    const Bytes value = search(search(tags, kName), kData);
    if (value.size() < 8) return std::nullopt;
    // Behind the kind and the language.
    std::string text;
    for (const std::byte byte : value.subspan(8, std::min<std::size_t>(value.size() - 8, 64))) text += std::to_integer<char>(byte);

    std::array<std::uint64_t, 4> numbers{};
    const char* at = text.data();
    const char* const end = at + text.size();
    for (std::uint64_t& number : numbers) {
        while (at != end && *at == ' ') ++at;
        const auto [next, error] = std::from_chars(at, end, number, 16);
        if (error != std::errc()) return std::nullopt;
        at = next;
    }
    return HeardPart{static_cast<double>(numbers[1]) / media.perSecond, static_cast<double>(numbers[3]) / media.perSecond};
}

}  // namespace

bool isMp4(Bytes file) { return saysAt(file, 4, "ftyp"); }

std::optional<HeardPart> heardPart(Bytes file) {
    const Bytes movie = findBox(file, {"moov"});
    // The first track that sounds: a cover or chapters are tracks as well.
    Bytes track;
    forEachBox(movie, "trak", [&](Bytes content) {
        if (!saysAt(findBox(content, {"mdia", "hdlr"}), 8, "soun")) return false;
        track = content;
        return true;
    });
    const Times whole = timesOf(findBox(movie, {"mvhd"}));
    const Times media = timesOf(findBox(track, {"mdia", "mdhd"}));
    if (whole.perSecond <= 0.0 || media.perSecond <= 0.0) return std::nullopt;

    std::optional<HeardPart> part;
    if (const Bytes list = findBox(track, {"edts", "elst"}); !list.empty()) {
        part = fromEditList(list, whole, media);
        if (!part) return std::nullopt;
    }
    if (!part || part->start == 0.0) {
        if (const std::optional<HeardPart> tagged = fromItunes(movie, media)) part = tagged;
    }
    if (!part || part->length <= 0.0) return std::nullopt;
    return part;
}

void takePaddingOff(std::vector<std::int16_t>& stereo, std::uint32_t rate, const HeardPart& part) {
    const double first = std::round(part.start * rate);
    const double length = std::round(part.length * rate);
    if (!(first >= 0.0) || !(length > 0.0)) return;
    const std::size_t count = stereo.size() / 2;
    const auto frames = static_cast<double>(count);
    if (frames <= length) return;
    // What is behind is less than a block, and less than what is in front.
    const double skipped = frames >= first + length ? first : 0.0;
    stereo.resize(static_cast<std::size_t>(skipped + length) * 2);
    stereo.erase(stereo.begin(), stereo.begin() + static_cast<std::ptrdiff_t>(skipped) * 2);
}

}  // namespace usdcc::audio
