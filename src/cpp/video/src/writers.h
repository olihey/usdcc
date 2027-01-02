#pragma once

// The writers behind makeWriter(). Each writes straight to `file`, which isn't there yet.

#include "usdcc/video/writer.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace usdcc::video {

// The system's own, for H.264. Nothing without a `problem` where it has none.
std::unique_ptr<Writer> makeSystemWriter(const std::filesystem::path& file, const Format& format, std::string& problem);
std::unique_ptr<Writer> makeFfmpegWriter(const std::filesystem::path& file, const Format& format, std::string& problem,
                                         const std::filesystem::path& ffmpegFolder);

// When frame `frame` begins, in parts of a second.
inline std::int64_t frameTime(const Rate& rate, std::int64_t frame, std::int64_t parts) {
    return frame * rate.seconds * parts / rate.frames;
}

}  // namespace usdcc::video
