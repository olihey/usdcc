#include "usdcc/video/writer.h"

#include "writers.h"

#include <algorithm>
#include <cmath>
#include <system_error>
#include <utility>

namespace usdcc::video {
namespace {

// Writes beside the file, and puts it in its place at the end.
class WholeFile : public Writer {
public:
    WholeFile(std::filesystem::path file, std::filesystem::path partial, std::unique_ptr<Writer> writer)
        : m_file(std::move(file)), m_partial(std::move(partial)), m_writer(std::move(writer)) {}
    ~WholeFile() override {
        m_writer.reset();
        std::error_code ignored;
        std::filesystem::remove(m_partial, ignored);
    }

    bool add(const Picture& picture, std::span<const std::int16_t> sound) override {
        return m_writer->add(picture, sound) || fail(m_writer->problem());
    }
    bool finish(const Progress& progress) override {
        if (!m_writer->finish(progress)) return fail(m_writer->problem());
        m_writer.reset();
        std::error_code error;
        std::filesystem::rename(m_partial, m_file, error);
        return !error || fail(error.message());
    }

private:
    std::filesystem::path m_file;
    std::filesystem::path m_partial;
    std::unique_ptr<Writer> m_writer;
};

// 4096 x 2304 is the most every one of the systems' H.264 writers takes.
constexpr CodecInfo kCodecs[] = {
    {Codec::H264, "h264", "H.264", ".mp4", false, 4096, 2304},
    {Codec::X264, "x264", "H.264, x264", ".mp4", true, 7680, 4320},
    {Codec::Hevc, "hevc", "H.265/HEVC", ".mp4", true, 7680, 4320},
    {Codec::Av1, "av1", "AV1", ".mp4", true, 7680, 4320},
    {Codec::ProRes422, "prores422", "ProRes 422 HQ", ".mov", false, 7680, 4320},
    {Codec::ProRes4444, "prores4444", "ProRes 4444", ".mov", false, 7680, 4320},
    {Codec::Dnxhr, "dnxhr", "DNxHR HQ", ".mov", false, 7680, 4320},
    {Codec::Ffv1, "ffv1", "FFV1, lossless", ".mkv", false, 7680, 4320},
};

}  // namespace

std::span<const CodecInfo> codecs() { return kCodecs; }

const CodecInfo& infoOf(Codec codec) {
    return *std::ranges::find(kCodecs, codec, &CodecInfo::codec);
}

Rate rateOf(double perSecond) {
    if (!(perSecond > 0.0) || !std::isfinite(perSecond)) return {};
    // 23.976, 29.97, 59.94: written with two digits or more. Not 24, which is whole.
    const double film = std::ceil(perSecond);
    if (std::abs(perSecond - film * 1000.0 / 1001.0) < 0.005 && film >= 24.0) return {static_cast<std::int64_t>(film) * 1000, 1001};
    for (std::int64_t seconds = 1; seconds < 1000; ++seconds) {
        const double frames = perSecond * static_cast<double>(seconds);
        if (std::round(frames) >= 1.0 && std::abs(frames - std::round(frames)) < 1e-6 * static_cast<double>(seconds)) {
            return {std::llround(frames), seconds};
        }
    }
    return {std::max<std::int64_t>(1, std::llround(perSecond * 1000.0)), 1000};
}

int bitsPerSecond(const Format& format) {
    const double rate = static_cast<double>(format.rate.frames) / static_cast<double>(format.rate.seconds);
    // A slow one has more change from frame to frame.
    const double bits = 0.25 * format.width * format.height * std::max(rate, 12.0);
    return static_cast<int>(std::clamp(bits, 2e6, 100e6));
}

std::unique_ptr<Writer> makeWriter(const std::filesystem::path& file, const Format& format, std::string& problem,
                                   const std::filesystem::path& ffmpegFolder) {
    problem.clear();
    std::filesystem::path partial = file;
    partial.replace_filename(".");
    partial += file.stem();
    partial += std::string(".partial") + infoOf(format.codec).extension;
    std::error_code error;
    std::filesystem::remove(partial, error);
    if (error) {
        problem = error.message();
        return nullptr;
    }
    std::unique_ptr<Writer> writer;
    if (format.codec == Codec::H264) writer = makeSystemWriter(partial, format, problem);
    if (!writer && problem.empty()) writer = makeFfmpegWriter(partial, format, problem, ffmpegFolder);
    if (!writer) return nullptr;
    return std::make_unique<WholeFile>(file, std::move(partial), std::move(writer));
}

}  // namespace usdcc::video
