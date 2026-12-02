#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace usdcc::core {

// A path from UTF-8 text, as std::filesystem::u8path made one before C++20 deprecated it.
// On Windows a plain std::filesystem::path(std::string) would read the text in the
// system's code page instead.
inline std::filesystem::path utf8Path(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

}  // namespace usdcc::core
