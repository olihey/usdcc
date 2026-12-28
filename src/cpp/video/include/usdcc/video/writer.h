#pragma once

// An .mp4 with picture and sound, H.264 and AAC (docs/in-progress/VIDEO.md). Written by the
// system: AVFoundation on macOS, Media Foundation on Windows. Elsewhere, and on a Windows without
// media features, by the user's own ffmpeg when there is one.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>

namespace usdcc::video {

// Frames per second, as a fraction.
struct Rate {
    std::int64_t frames = 24;
    std::int64_t seconds = 1;
    bool operator==(const Rate&) const = default;
};
// The fraction for `perSecond`: 24000/1001 for 23.976 and its like.
Rate rateOf(double perSecond);

constexpr int kSampleRate = 48000;
constexpr int kChannels = 2;

struct Format {
    // Both even.
    int width = 0;
    int height = 0;
    Rate rate;
    bool sound = false;
};
// The largest picture every one of the systems' writers takes.
constexpr int kMostWidth = 4096;
constexpr int kMostHeight = 2304;

// 32 bits a pixel: blue, green, red and one that isn't used. The top row first.
struct Picture {
    const std::uint8_t* pixels = nullptr;
    std::ptrdiff_t bytesPerRow = 0;
};

// For a picture without visible blocks, going by the size and the rate.
int bitsPerSecond(const Format& format);

// Used by one thread. Without finish() there is no file.
class Writer {
public:
    virtual ~Writer() = default;
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    // The next frame, and the sound while it shows: left and right in turn, empty without sound.
    // Waits while the encoder is behind.
    virtual bool add(const Picture& picture, std::span<const std::int16_t> sound) = 0;
    virtual bool finish() = 0;
    // Why one of them gave false.
    const std::string& problem() const { return m_problem; }

protected:
    Writer() = default;
    bool fail(std::string why) {
        m_problem = std::move(why);
        return false;
    }

private:
    std::string m_problem;
};

// A file that is there stays until the new one is whole. Nothing, with `problem` set, when it
// can't be written or nothing here writes video.
std::unique_ptr<Writer> makeWriter(const std::filesystem::path& file, const Format& format, std::string& problem);

}  // namespace usdcc::video
