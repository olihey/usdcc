#pragma once

#include <cmath>
#include <format>
#include <string>

namespace usdcc::core {

// A length of time as people say it, in its two largest units: "12.3 s", "4 m 5 s",
// "1 h 12 m". A second unit of zero is left out: "5 m", "2 h".
inline std::string durationText(double seconds) {
    if (!(seconds > 0.0)) seconds = 0.0;
    // Rounded before the unit is chosen: 59.96 s is "1 m", not "60.0 s".
    if (std::round(seconds * 10.0) < 600.0) return std::format("{:.1f} s", seconds);
    const auto pair = [](long long total, const char* large, const char* small) {
        const long long rest = total % 60;
        return rest ? std::format("{} {} {} {}", total / 60, large, rest, small) : std::format("{} {}", total / 60, large);
    };
    const long long whole = std::llround(seconds);
    if (whole < 3600) return pair(whole, "m", "s");
    return pair(std::llround(seconds / 60.0), "h", "m");
}

}  // namespace usdcc::core
