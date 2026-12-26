// Files that are cut off or damaged (docs/in-progress/STABILITY.md §4): each either opens or fails
// with an error, and what opened can be read and closed. Never a crash, a hang or an exception.
//
// The damage is made here, from test_data's stages as .usda, .usdc and .usdz: the same bytes
// every run and on every platform (a small generator of its own, not <random>, whose
// distributions differ between standard libraries).
//
// Binary files are only cut off, which is how a copy or a download that stopped leaves them.
// Changed bytes inside one are left to text files, and not for lack of trying: with a .usdz
// that has a few bytes flipped (materials.usda as .usdz, the second and third sets below),
// OpenUSD 26.8 fills memory at several GB a second until the system ends the program. That
// is OpenUSD's to fix, and no test should be able to do it to the machine it runs on
// (docs/in-progress/STABILITY.md §4.3).
#include "test_harness.h"

#include "usdcc/usd/stage.h"
#include "usdcc/usd/stage_manager.h"

#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/zipFile.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/relationship.h>
#include <pxr/usd/usd/stage.h>

#include <QCoreApplication>

#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE

using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;

namespace {

std::string readFile(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::stringstream bytes;
    bytes << in.rdbuf();
    return bytes.str();
}

void writeFile(const std::filesystem::path& file, const std::string& bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), std::streamsize(bytes.size()));
}

// A folder for the damaged files, removed at the end.
struct Scratch {
    std::filesystem::path folder;
    explicit Scratch(const std::string& name)
        : folder(std::filesystem::temp_directory_path() /
                 ("usdcc_damaged_" + name + "_" + std::to_string(QCoreApplication::applicationPid()))) {
        std::filesystem::create_directories(folder);
    }
    ~Scratch() {
        std::error_code error;
        std::filesystem::remove_all(folder, error);
    }
};

// xorshift32: the same numbers everywhere.
struct Numbers {
    std::uint32_t state;
    explicit Numbers(std::uint32_t seed) : state(seed ? seed : 1) {}
    std::uint32_t next() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    std::size_t below(std::size_t limit) { return limit ? next() % limit : 0; }
};

// Each way a file gets damaged, with a name for the messages. Without `changedBytes`, only
// the ways that shorten or lengthen it (see the top of the file).
std::vector<std::pair<std::string, std::string>> damaged(const std::string& original, bool changedBytes) {
    std::vector<std::pair<std::string, std::string>> all;
    const std::size_t size = original.size();
    all.emplace_back("empty", std::string());
    all.emplace_back("one_byte", original.substr(0, 1));
    for (const int percent : {10, 25, 50, 75, 90}) {
        all.emplace_back("cut_at_" + std::to_string(percent), original.substr(0, size * std::size_t(percent) / 100));
    }
    all.emplace_back("last_byte_gone", original.substr(0, size ? size - 1 : 0));
    all.emplace_back("twice", original + original);
    if (!changedBytes) return all;
    for (std::uint32_t seed = 1; seed <= 8; ++seed) {
        // A few bytes changed, as a bad disk or a broken transfer does.
        std::string bytes = original;
        Numbers numbers(seed * 2654435761u);
        for (std::size_t i = 0; i < 1 + size / 200; ++i) {
            if (!size) break;
            bytes[numbers.below(size)] ^= char(1 + numbers.below(255));
        }
        all.emplace_back("flipped_" + std::to_string(seed), std::move(bytes));
    }
    for (std::uint32_t seed = 1; seed <= 3; ++seed) {
        // A stretch of it overwritten: zeros (a file never fully written), then 0xFF.
        for (const char fill : {'\0', '\xFF'}) {
            std::string bytes = original;
            Numbers numbers(seed * 40503u + (fill ? 7 : 0));
            const std::size_t length = size / 10 + 1;
            const std::size_t start = numbers.below(size > length ? size - length : 1);
            for (std::size_t i = start; i < start + length && i < size; ++i) bytes[i] = fill;
            all.emplace_back(std::string(fill ? "ff_block_" : "zero_block_") + std::to_string(seed), std::move(bytes));
        }
    }
    return all;
}

// What the app does with a file: opens it (the loader's half, then the manager's), reads what
// the panels would, and closes it. False when it didn't open. `threw` is set by an exception
// from any of it, which nothing above this in the app would catch at start-up.
bool openReadClose(const std::string& file, bool* threw, std::string* what) {
    try {
        std::vector<std::string> errors;
        const UsdStageRefPtr usd = StageManager::loadUsdStage(file, &errors);
        if (!usd) return false;
        for (const UsdPrim& prim : usd->TraverseAll()) {
            (void)prim.GetTypeName();
            for (const UsdAttribute& attribute : prim.GetAttributes()) {
                VtValue value;
                attribute.Get(&value);
                std::vector<double> times;
                attribute.GetTimeSamples(&times);
                if (!times.empty()) attribute.Get(&value, times.front());
            }
            for (const UsdRelationship& relationship : prim.GetRelationships()) {
                SdfPathVector targets;
                relationship.GetTargets(&targets);
            }
        }
        StageManager manager;
        const StageRefPtr stage = manager.adoptStage(usd);
        if (stage) manager.closeStage(stage);
        return true;
    } catch (const std::exception& error) {
        *threw = true;
        *what = error.what();
    } catch (...) {
        *threw = true;
        *what = "not a std::exception";
    }
    return false;
}

// test_data's `name`.usda as text, as a binary .usdc, and as a .usdz holding that.
std::vector<std::pair<std::string, std::string>> formatsOf(const std::string& name, const Scratch& scratch) {
    const std::string source = std::string(USDCC_TEST_DATA_DIR) + "/" + name + ".usda";
    std::vector<std::pair<std::string, std::string>> formats;
    formats.emplace_back("usda", readFile(source));
    const SdfLayerRefPtr layer = SdfLayer::FindOrOpen(source);
    const std::filesystem::path crate = scratch.folder / (name + "_whole.usdc");
    if (layer && layer->Export(crate.string())) {
        formats.emplace_back("usdc", readFile(crate));
        const std::filesystem::path package = scratch.folder / (name + "_whole.usdz");
        SdfZipFileWriter writer = SdfZipFileWriter::CreateNew(package.string());
        if (writer && !writer.AddFile(crate.string(), name + ".usdc").empty() && writer.Save()) {
            formats.emplace_back("usdz", readFile(package));
        }
    }
    return formats;
}

}  // namespace

USDCC_TEST(damaged_usd_files_open_or_fail_without_a_crash) {
    Scratch scratch("usd");
    int files = 0;
    int opened = 0;
    int refused = 0;
    for (const std::string name : {"cube_and_sphere", "materials", "animated"}) {
        const auto formats = formatsOf(name, scratch);
        CHECK(formats.size() == 3, "%s as .usda, .usdc and .usdz (%zu)", name.c_str(), formats.size());
        for (const auto& [extension, original] : formats) {
            // Whole, it opens: what follows is about the damage, not the file.
            const std::filesystem::path whole = scratch.folder / (name + "_as_is." + extension);
            writeFile(whole, original);
            bool threw = false;
            std::string what;
            CHECK(openReadClose(whole.string(), &threw, &what) && !threw, "%s.%s opens undamaged", name.c_str(), extension.c_str());

            for (const auto& [damage, bytes] : damaged(original, extension == "usda")) {
                // A name of its own each: OpenUSD keeps the layers it has seen by their path.
                const std::filesystem::path file = scratch.folder / (name + "_" + damage + "." + extension);
                writeFile(file, bytes);
                ++files;
                threw = false;
                const bool ok = openReadClose(file.string(), &threw, &what);
                CHECK(!threw, "%s threw: %s", file.filename().string().c_str(), what.c_str());
                ok ? ++opened : ++refused;
                if (damage == "empty" && extension != "usda") {
                    CHECK(!ok, "an empty .%s isn't a stage", extension.c_str());
                }
            }
        }
    }
    std::printf("  %d damaged files: %d opened, %d refused\n", files, opened, refused);
    CHECK(refused > 0, "some of them are refused (%d of %d)", refused, files);
}

// A good stage whose sublayer and reference are damaged: it opens with those left out.
USDCC_TEST(damaged_layers_under_a_good_stage) {
    Scratch scratch("composed");
    const auto formats = formatsOf("cube_and_sphere", scratch);
    int stages = 0;
    for (const auto& [extension, original] : formats) {
        for (const auto& [damage, bytes] : damaged(original, extension == "usda")) {
            if (damage != "cut_at_50" && damage != "cut_at_90" && damage != "one_byte" && damage != "empty") continue;
            const std::string part = "part_" + damage + "." + extension;
            writeFile(scratch.folder / part, bytes);
            const std::filesystem::path root = scratch.folder / ("root_" + damage + "_" + extension + ".usda");
            writeFile(root, "#usda 1.0\n(\n    subLayers = [@./" + part + "@]\n)\n\ndef Xform \"Here\" (\n    references = @./" + part +
                                "@</World>\n)\n{\n}\n\ndef Xform \"Payload\" (\n    payload = @./" + part + "@\n)\n{\n}\n");
            bool threw = false;
            std::string what;
            const bool ok = openReadClose(root.string(), &threw, &what);
            CHECK(!threw, "%s threw: %s", root.filename().string().c_str(), what.c_str());
            CHECK(ok, "%s opens, whatever its layers are", root.filename().string().c_str());
            ++stages;
        }
    }
    CHECK(stages == 12, "four kinds of damage in three formats (%d)", stages);
}

// The formats the USD plugin packs add (docs/in-progress/USD_PLUGINS.md), whose readers aren't
// OpenUSD's. One this install has no plugin for is skipped with a line saying so.
//
// Not .ply: the pack's reader (Adobe's usdPly) crashes on triangle.ply cut off at a quarter
// of its length, and never returns from it cut off at nine tenths
// (docs/in-progress/STABILITY.md §4.3). Until that reader is fixed, a test of it could only fail.
USDCC_TEST(damaged_plugin_format_files_open_or_fail_without_a_crash) {
    Scratch scratch("formats");
    for (const std::string extension : {"gltf", "obj", "stl"}) {
        if (!SdfFileFormat::FindByExtension(extension)) {
            std::printf("  skipped .%s: this OpenUSD install has no file format for it\n", extension.c_str());
            continue;
        }
        const std::string original = readFile(std::string(USDCC_TEST_DATA_DIR) + "/formats/triangle." + extension);
        CHECK(!original.empty(), "triangle.%s is there", extension.c_str());
        int opened = 0;
        int refused = 0;
        for (const auto& [damage, bytes] : damaged(original, false)) {
            const std::filesystem::path file = scratch.folder / ("triangle_" + damage + "." + extension);
            writeFile(file, bytes);
            bool threw = false;
            std::string what;
            const bool ok = openReadClose(file.string(), &threw, &what);
            CHECK(!threw, "%s threw: %s", file.filename().string().c_str(), what.c_str());
            ok ? ++opened : ++refused;
        }
        std::printf("  .%s: %d opened, %d refused\n", extension.c_str(), opened, refused);
    }
}
