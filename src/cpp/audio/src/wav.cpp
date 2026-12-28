#include "usdcc/audio/wav.h"

#include "usdcc/audio/sound.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <vector>

namespace usdcc::audio {
namespace {

constexpr std::uint32_t kChannels = 2;
constexpr std::uint32_t kBytesPerFrame = kChannels * 2;
// Mixed at a time: a second.
constexpr std::int64_t kBlock = kSampleRate;

void put(std::vector<std::byte>& bytes, std::string_view text) {
    for (const char letter : text) bytes.push_back(static_cast<std::byte>(letter));
}

// The lowest byte first, whatever the computer has.
void put(std::vector<std::byte>& bytes, std::uint32_t value, int count) {
    for (int i = 0; i < count; ++i) bytes.push_back(static_cast<std::byte>(value >> (8 * i) & 0xffU));
}

// The places at each frame as steps between any two samples of one frame.
class FramePlaces {
public:
    FramePlaces(std::span<const std::vector<Place>> places, double rate) : m_places(places), m_rate(rate) {}

    // `to`, or the end of the frame that `from` is in when that comes first. The last frame's
    // places stay.
    std::int64_t endOfBlock(std::int64_t from, std::int64_t to) {
        while (m_frame + 1 < m_places.size() && begin(m_frame + 1) <= from) ++m_frame;
        return m_frame + 1 < m_places.size() ? std::min(to, begin(m_frame + 1)) : to;
    }
    PlaceStep step(std::int64_t from, std::int64_t to) {
        if (m_places.empty()) return {};
        fill(m_from, from);
        fill(m_to, to);
        return {m_from, m_to};
    }

private:
    std::int64_t begin(std::size_t frame) const { return std::llround(static_cast<double>(frame) * kSampleRate / m_rate); }
    void fill(std::vector<Place>& filled, std::int64_t sample) const {
        filled = m_places[m_frame];
        if (m_frame + 1 >= m_places.size()) return;
        const std::vector<Place>& next = m_places[m_frame + 1];
        const auto part = static_cast<float>(static_cast<double>(sample - begin(m_frame)) / static_cast<double>(begin(m_frame + 1) - begin(m_frame)));
        for (std::size_t i = 0; i < std::min(filled.size(), next.size()); ++i) {
            filled[i].left += (next[i].left - filled[i].left) * part;
            filled[i].right += (next[i].right - filled[i].right) * part;
        }
    }

    std::span<const std::vector<Place>> m_places;
    double m_rate;
    std::size_t m_frame = 0;
    std::vector<Place> m_from;
    std::vector<Place> m_to;
};

}  // namespace

std::int16_t toFile(float level) {
    return static_cast<std::int16_t>(std::clamp(std::lround(level * 32768.0f), -32768L, 32767L));
}

bool writeWav(std::span<const Track> tracks, const Timeline& timeline, std::int64_t samples,
              const std::function<bool(std::span<const std::byte>)>& write, std::span<const std::vector<Place>> places) {
    if (samples < 0 || samples > kMostWavSamples) return false;
    const std::uint32_t size = static_cast<std::uint32_t>(samples) * kBytesPerFrame;
    std::vector<std::byte> bytes;
    put(bytes, "RIFF");
    put(bytes, size + kWavHeader - 8, 4);
    put(bytes, "WAVEfmt ");
    put(bytes, 16, 4);
    put(bytes, 1, 2);  // plain samples
    put(bytes, kChannels, 2);
    put(bytes, kSampleRate, 4);
    put(bytes, kSampleRate * kBytesPerFrame, 4);
    put(bytes, kBytesPerFrame, 2);
    put(bytes, 16, 2);
    put(bytes, "data");
    put(bytes, size, 4);
    if (!write(bytes)) return false;

    std::vector<float> mixed;
    FramePlaces way(places, timeline.timeCodesPerSecond);
    for (std::int64_t from = 0; from < samples;) {
        const std::int64_t to = way.endOfBlock(from, std::min(samples, from + kBlock));
        mixed.resize(static_cast<std::size_t>(to - from) * kChannels);
        mix(tracks, timeline, from, mixed, way.step(from, to));
        from = to;
        bytes.clear();
        for (const float value : mixed) {
            put(bytes, static_cast<std::uint32_t>(std::int32_t{toFile(value)}), 2);
        }
        if (!write(bytes)) return false;
    }
    return true;
}

}  // namespace usdcc::audio
