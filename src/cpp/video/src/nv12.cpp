#include "nv12.h"

namespace usdcc::video {
namespace {
// The matrix in 65536ths, for 0..255 to 16..235 and 16..240. Each row of color adds up to 0.
constexpr int kHalf = 1 << 15;
std::uint8_t brightness(int red, int green, int blue) {
    return static_cast<std::uint8_t>(16 + ((11966 * red + 40254 * green + 4064 * blue + kHalf) >> 16));
}
}  // namespace

void toNv12(const Picture& picture, int width, int height, std::uint8_t* to) {
    std::uint8_t* color = to + static_cast<std::ptrdiff_t>(width) * height;
    for (int y = 0; y < height; y += 2) {
        const std::uint8_t* rows[2] = {picture.pixels + y * picture.bytesPerRow, picture.pixels + (y + 1) * picture.bytesPerRow};
        for (int x = 0; x < width; x += 2) {
            int red = 0;
            int green = 0;
            int blue = 0;
            for (int row = 0; row < 2; ++row) {
                for (int side = 0; side < 2; ++side) {
                    const std::uint8_t* pixel = rows[row] + static_cast<std::ptrdiff_t>(x + side) * 4;
                    to[static_cast<std::ptrdiff_t>(y + row) * width + x + side] = brightness(pixel[2], pixel[1], pixel[0]);
                    red += pixel[2];
                    green += pixel[1];
                    blue += pixel[0];
                }
            }
            // Of four pixels, so two bits more.
            *color++ = static_cast<std::uint8_t>(128 + ((-6596 * red - 22189 * green + 28785 * blue + 4 * kHalf) >> 18));
            *color++ = static_cast<std::uint8_t>(128 + ((28785 * red - 26145 * green - 2640 * blue + 4 * kHalf) >> 18));
        }
    }
}

}  // namespace usdcc::video
