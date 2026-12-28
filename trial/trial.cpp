// Writes files with a flash and a click at the first frame and the third last.
#include "../src/cpp/video/src/writers.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
using namespace usdcc::video;
int main(int argc, char** argv) {
    const std::filesystem::path folder = argv[1]; const bool ffmpeg = argc > 2 && !std::strcmp(argv[2], "ffmpeg");
    struct Case { const char* name; int w, h; double rate; int frames; bool sound; };
    int bad = 0;
    for (const Case& c : {Case{"a", 1280, 720, 24, 50, true}, Case{"b", 1280, 720, 23.976, 50, true}, Case{"c", 642, 362, 25, 50, true}, Case{"d", 3840, 2160, 60, 60, true},
                          Case{"e", 4096, 2304, 24, 12, true}, Case{"f", 320, 240, 0.5, 6, true}, Case{"g", 1280, 720, 24, 50, false}, Case{"h", 64, 64, 2.4, 12, true}, Case{"i", 5120, 2880, 24, 6, true}, Case{"j", 1280, 720, 24, 2400, true}}) {
        const Format format{c.w, c.h, rateOf(c.rate), c.sound};
        const auto began = std::chrono::steady_clock::now();
        std::string problem;
        const auto file = folder / (std::string(c.name) + ".mp4");
        auto writer = ffmpeg ? makeFfmpegWriter(file, format, problem) : makeSystemWriter(file, format, problem);
        if (!writer) { std::printf("%s none: %s\n", c.name, problem.c_str()); ++bad; continue; }
        std::vector<std::uint8_t> pixels(std::size_t(c.w) * c.h * 4); bool good = true;
        for (int f = 0; f < c.frames && good; ++f) {
            const bool flash = f == 0 || f == c.frames - 3;
            for (int y = 0; y < c.h; ++y) for (int x = 0; x < c.w; ++x) {
                std::uint8_t* p = &pixels[(std::size_t(y) * c.w + x) * 4];
                if (flash) p[0] = p[1] = p[2] = 255; else { p[0] = 40; p[1] = y < c.h / 2 ? 90 : ((x + f * 4) / 32) % 2 ? 90 : 120; p[2] = 180; }
            }
            const auto from = frameTime(format.rate, f, kSampleRate), to = frameTime(format.rate, f + 1, kSampleRate);
            std::vector<std::int16_t> sound(c.sound ? std::size_t(to - from) * 2 : 0);
            if (flash) for (std::size_t i = 0; i < std::min<std::size_t>(f ? 480 : 2000, sound.size() / 2); ++i) { sound[i * 2] = std::int16_t(20000 * std::sin(double(i) * 2 * 3.14159265 * 1000 / 48000)); if (!f) sound[i * 2 + 1] = sound[i * 2]; }
            good = writer->add({pixels.data(), std::ptrdiff_t(c.w) * 4}, sound);
        }
        good = good && writer->finish();
        std::printf("%s %s %s %.0f ms\n", c.name, good ? "ok" : "FAILED", writer->problem().c_str(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
        std::fflush(stdout); bad += !good;
    }
    return bad ? 1 : 0;
}
