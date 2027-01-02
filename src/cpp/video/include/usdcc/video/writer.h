#pragma once

// A video file with picture and sound (docs/done/VIDEO.md). H.264 is written by the system:
// AVFoundation on macOS, Media Foundation on Windows. Elsewhere, on a Windows without media
// features, and for every other codec, by the user's own ffmpeg when there is one.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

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

enum class Codec {
    H264,
    X264,
    Hevc,
    Av1,
    ProRes422,
    ProRes4444,
    Dnxhr,
    Ffv1
};
// How much a picture may lose, for a codec that leaves it open (CodecInfo::hasQuality).
enum class Quality {
    Low,
    Medium,
    High
};

struct CodecInfo {
    Codec codec;
    const char* name;       // in scripts and settings: "hevc"
    const char* label;      // for the user: "H.265/HEVC"
    const char* extension;  // of its files: ".mp4"
    bool hasQuality;        // a quality or a bitrate can be asked for
    // The largest picture it is written with.
    int mostWidth;
    int mostHeight;
};
// Every codec, H.264 first. The first one with an extension is that extension's default.
std::span<const CodecInfo> codecs();
const CodecInfo& infoOf(Codec codec);

struct Format {
    // Both even.
    int width = 0;
    int height = 0;
    Rate rate;
    bool sound = false;
    Codec codec = Codec::H264;
    Quality quality = Quality::Medium;
    // Megabits a second in place of the quality, kept to by encoding in two passes. 0: none.
    double megabits = 0.0;
    // ffmpeg's options for the picture in place of ffmpegOptions(), as on a command line.
    std::string options;
};

// 32 bits a pixel: blue, green, red and one that isn't used. The top row first.
struct Picture {
    const std::uint8_t* pixels = nullptr;
    std::ptrdiff_t bytesPerRow = 0;
};

// For a picture without visible blocks, going by the size and the rate.
int bitsPerSecond(const Format& format);

// In place of a pass: the sound is put in, which has no pictures to count.
constexpr int kSoundPass = 3;
// Told now and then while a video is finished: the pass (0 for the only one, or 1 and 2), and the
// pictures it has encoded since the first. Returns false to give up.
using Progress = std::function<bool(int pass, std::int64_t pictures)>;

// Used by one thread. Without finish() there is no file.
class Writer {
public:
    virtual ~Writer() = default;
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    // The next frame, and the sound while it shows: left and right in turn, empty without sound.
    // Waits while the encoder is behind.
    virtual bool add(const Picture& picture, std::span<const std::int16_t> sound) = 0;
    virtual bool finish(const Progress& progress) = 0;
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

// The user's ffmpeg: in `folder`, else on the PATH, else where package managers put it, as an app
// started from the Dock has a PATH without those. Empty: there is none.
std::filesystem::path findFfmpeg(const std::filesystem::path& folder = {});

struct CodecState {
    std::string problem;  // why it can't be written; empty: it can
    int encoder = 0;      // which of its encoders works, for ffmpegOptions()
};
// The state of each of codecs(), in their order, at the size of `format`. ffmpeg lists encoders
// that the machine's hardware or the size rules out, so each is tried with one picture: a second in
// all for 1920 x 1080, several for 7680 x 4320, and not for the user interface's thread. `stopped`
// is asked between them, and ends it.
std::vector<CodecState> codecStates(const Format& format, const std::filesystem::path& ffmpegFolder = {},
                                    const std::function<bool()>& stopped = {});

// ffmpeg's options for the picture that a format is written with, by the first of the codec's
// encoders or a later one. Empty when the system writes it.
std::string ffmpegOptions(const Format& format, int encoder = 0);

// `file` has the extension of the format's codec. A file that is there stays until the new one is
// whole. Nothing, with `problem` set, when it can't be written or nothing here writes it.
std::unique_ptr<Writer> makeWriter(const std::filesystem::path& file, const Format& format, std::string& problem,
                                   const std::filesystem::path& ffmpegFolder = {});

}  // namespace usdcc::video
