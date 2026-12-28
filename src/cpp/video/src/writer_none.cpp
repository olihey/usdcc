#include "writers.h"

namespace usdcc::video {

std::unique_ptr<Writer> makeSystemWriter(const std::filesystem::path& /*file*/, const Format& /*format*/, std::string& /*problem*/) {
    return nullptr;
}

}  // namespace usdcc::video
