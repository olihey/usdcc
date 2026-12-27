// A stage's sounds (docs/in-progress/AUDIO.md §2): which prims sound, and what each playback mode,
// layer offset and animated gain come to. Nothing here plays or opens a sound.
#include "test_harness.h"

#include "usdcc/usd/audio_tracks.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/payloads.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdMedia/spatialAudio.h>
#include <pxr/usd/usdMedia/tokens.h>

#include <QCoreApplication>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <vector>

using namespace PXR_NS;
using namespace usdcc::usd;

namespace {
constexpr TimeRange kPlayed{0.0, 10.0};

SdfLayerRefPtr layerOf(const std::string& text, const std::string& metadata = {}) {
    const SdfLayerRefPtr layer = SdfLayer::CreateAnonymous("audio.usda");
    const std::string header = metadata.empty() ? "#usda 1.0\n" : "#usda 1.0\n(\n" + metadata + "\n)\n";
    if (!layer->ImportFromString(header + text)) return nullptr;
    return layer;
}

UsdStageRefPtr stageOf(const std::string& text, const std::string& metadata = {}) {
    const SdfLayerRefPtr layer = layerOf(text, metadata);
    return layer ? UsdStage::Open(layer) : nullptr;
}

std::string sound(const std::string& name, const std::string& attributes = {}) {
    return "def SpatialAudio \"" + name + "\" {\n    uniform asset filePath = @./a.wav@\n" + attributes + "\n}\n";
}

// The track of `path`, or one that no check takes for right.
AudioTrack trackOf(const UsdStageRefPtr& stage, const char* path, const TimeRange& range = kPlayed) {
    const std::optional<AudioTrack> track = audioTrack(stage->GetPrimAtPath(SdfPath(path)), range);
    CHECK(track.has_value(), "%s has a track", path);
    AudioTrack none;
    none.start = std::numeric_limits<double>::quiet_NaN();
    return track.value_or(none);
}

std::string joined(const std::vector<SdfPath>& paths) {
    std::string all;
    for (const SdfPath& path : paths) all += (all.empty() ? "" : " ") + path.GetString();
    return all;
}

std::string joined(const std::vector<double>& numbers) {
    std::string all;
    for (const double number : numbers) all += (all.empty() ? "" : " ") + TfStringify(number);
    return all;
}

// A mode's track from `startTime` 5 to `endTime` `end`.
AudioTrack trackOfMode(const std::string& mode, const std::string& end, const std::string& metadata) {
    const UsdStageRefPtr stage = stageOf(sound("S",
                                               "    uniform token playbackMode = \"" + mode +
                                                   "\"\n    uniform timecode startTime = 5\n    uniform timecode endTime = " + end),
                                         metadata);
    return trackOf(stage, "/S");
}

bool lasts(const AudioTrack& track, double start, std::optional<double> end, bool loops) {
    return track.start == start && track.end == end && track.loops == loops;
}
}  // namespace

USDCC_TEST(audio_track_modes) {
    const std::string ranged = "startTimeCode = 1\nendTimeCode = 100";
    CHECK(lasts(trackOfMode("onceFromStart", "20", ranged), 5.0, std::nullopt, false), "once, to the file's end");
    CHECK(lasts(trackOfMode("onceFromStartToEnd", "20", ranged), 5.0, 20.0, false), "once, to a written end");
    CHECK(lasts(trackOfMode("loopFromStart", "20", ranged), 5.0, 101.0, true), "a loop plays the stage's last frame too");
    CHECK(lasts(trackOfMode("loopFromStartToEnd", "20", ranged), 5.0, 20.0, true), "a written end is taken as it is");
    CHECK(lasts(trackOfMode("loopFromStage", "20", ranged), 1.0, 101.0, true), "the stage's range, whatever the prim's times");
    CHECK(lasts(trackOfMode("backwards", "20", ranged), 5.0, std::nullopt, false), "a mode nobody knows is the default one");

    // The ends the wrong way round.
    CHECK(lasts(trackOfMode("onceFromStartToEnd", "2", ranged), 2.0, 5.0, false), "once, the ends swapped");
    CHECK(lasts(trackOfMode("loopFromStartToEnd", "2", ranged), 2.0, 5.0, true), "a loop, the ends swapped");
    CHECK(lasts(trackOfMode("loopFromStart", "2", "startTimeCode = 1\nendTimeCode = 3"), 5.0, 5.0, true),
          "a loop that begins after the stage's end lasts no time, and isn't swapped");

    // A stage without a range, or with one end of it: the playback range.
    CHECK(lasts(trackOfMode("loopFromStage", "20", ""), 0.0, 11.0, true), "no range: the playback range");
    CHECK(lasts(trackOfMode("loopFromStart", "20", ""), 5.0, 11.0, true), "no range: the playback range's end");
    CHECK(lasts(trackOfMode("loopFromStage", "20", "endTimeCode = 50"), 0.0, 11.0, true), "half a range is none");
}

USDCC_TEST(audio_track_attributes) {
    const UsdStageRefPtr stage = stageOf(sound("Plain") + sound("Music", R"(
    uniform token auralMode = "nonSpatial"
    uniform double mediaOffset = 1.5
    double gain = 0.25)") + sound("Negative", "    double gain = -2") +
                                         sound("Odd",
                                               "    uniform timecode startTime = inf\n    uniform double mediaOffset = nan\n"
                                               "    double gain = nan") +
                                         "def SpatialAudio \"Empty\" {}\n"
                                         "def SpatialAudio \"Blank\" {\n    uniform asset filePath = @@\n}\n"
                                         "def Xform \"Group\" {}\n");
    const AudioTrack plain = trackOf(stage, "/Plain");
    CHECK(plain.prim == SdfPath("/Plain") && plain.authoredPath == "./a.wav", "the prim and the path as written");
    CHECK(plain.file.empty(), "a file that isn't there resolves to nothing: %s", plain.file.c_str());
    CHECK(lasts(plain, 0.0, std::nullopt, false) && plain.spatial && plain.mediaOffset == 0.0 && joined(plain.gain) == "1",
          "what the schema gives a prim that says only its file");

    const AudioTrack music = trackOf(stage, "/Music");
    CHECK(!music.spatial && music.mediaOffset == 1.5 && joined(music.gain) == "0.25", "what a prim says itself");
    CHECK(joined(trackOf(stage, "/Negative").gain) == "0", "negative gain is silence");
    const AudioTrack odd = trackOf(stage, "/Odd");
    CHECK(odd.start == 0.0 && odd.mediaOffset == 0.0 && joined(odd.gain) == "0", "not a number is never passed on");

    CHECK(!audioTrack(stage->GetPrimAtPath(SdfPath("/Empty")), kPlayed), "no file: no track");
    CHECK(!audioTrack(stage->GetPrimAtPath(SdfPath("/Blank")), kPlayed), "an empty file: no track");
    CHECK(!audioTrack(stage->GetPrimAtPath(SdfPath("/Group")), kPlayed), "not a sound");
    CHECK(!audioTrack(UsdPrim(), kPlayed), "no prim");
}

USDCC_TEST(audio_track_file) {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() /
                                         ("usdcc_audio_tracks_" + std::to_string(QCoreApplication::applicationPid()));
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "a.wav") << "not a sound, which nothing here looks at";
    {
        const SdfLayerRefPtr layer = SdfLayer::CreateNew((folder / "shot.usda").generic_string());
        layer->ImportFromString("#usda 1.0\n(\n    expressionVariables = { string NAME = \"a\" }\n)\n" + sound("S") +
                                "def SpatialAudio \"Variable\" {\n    uniform asset filePath = @`\"./${NAME}.wav\"`@\n}\n");
        const UsdStageRefPtr stage = UsdStage::Open(layer);
        for (const char* path : {"/S", "/Variable"}) {
            const AudioTrack track = trackOf(stage, path);
            std::error_code error;
            CHECK(track.authoredPath == "./a.wav", "%s: the path, its variables filled in: %s", path, track.authoredPath.c_str());
            CHECK(!track.file.empty() && std::filesystem::equivalent(track.file, folder / "a.wav", error),
                  "%s: resolved beside the layer: %s", path, track.file.c_str());
        }
    }
    std::error_code error;
    std::filesystem::remove_all(folder, error);
}

USDCC_TEST(audio_track_layer_offsets) {
    const std::string timed = sound("S", R"(
    uniform token playbackMode = "onceFromStartToEnd"
    uniform timecode startTime = 10
    uniform timecode endTime = 20
    uniform double mediaOffset = 3
    double gain.timeSamples = { 10: 0, 20: 1 })");
    const auto under = [&](const std::string& sublayerMetadata, SdfLayerOffset offset, double rate) {
        const SdfLayerRefPtr sublayer = layerOf(timed, sublayerMetadata);
        const SdfLayerRefPtr root = SdfLayer::CreateAnonymous("root.usda");
        root->SetTimeCodesPerSecond(rate);
        root->InsertSubLayerPath(sublayer->GetIdentifier());
        root->SetSubLayerOffset(offset, 0);
        return trackOf(UsdStage::Open(root), "/S", {0.0, 150.0});
    };
    const AudioTrack moved = under("", SdfLayerOffset(100.0), 24.0);
    CHECK(lasts(moved, 110.0, 120.0, false), "an offset moves both ends (%g to %g)", moved.start, moved.end.value_or(-1.0));
    CHECK(moved.gain.size() == 151 && moved.gain[110] == 0.0 && std::abs(moved.gain[115] - 0.5) < 1e-9 && moved.gain[120] == 1.0,
          "and the keys of gain with them");

    const AudioTrack scaled = under("", SdfLayerOffset(100.0, 2.0), 24.0);
    CHECK(lasts(scaled, 120.0, 140.0, false), "a scale stretches them (%g to %g)", scaled.start, scaled.end.value_or(-1.0));
    CHECK(scaled.mediaOffset == 3.0, "seconds into the file stay seconds");

    const AudioTrack faster = under("timeCodesPerSecond = 24", SdfLayerOffset(), 48.0);
    CHECK(lasts(faster, 20.0, 40.0, false), "24 a second in a stage of 48 (%g to %g)", faster.start, faster.end.value_or(-1.0));
}

USDCC_TEST(audio_track_gain) {
    const std::string keyed = sound("S", "    double gain.timeSamples = { 2: 0, 4: 1 }");
    const UsdStageRefPtr stage = stageOf(keyed + sound("One", "    double gain = 3\n    double gain.timeSamples = { 7: 0.5 }"));
    CHECK(joined(trackOf(stage, "/S", {1.0, 6.0}).gain) == "0 0 0.5 1 1 1", "one per whole frame: %s",
          joined(trackOf(stage, "/S", {1.0, 6.0}).gain).c_str());
    CHECK(joined(trackOf(stage, "/S", {1.5, 4.5}).gain) == "0 0.5 1", "from the first whole frame of the range");
    CHECK(joined(trackOf(stage, "/S", {3.5, 3.6}).gain) == "0.75", "a range without a whole frame: %s",
          joined(trackOf(stage, "/S", {3.5, 3.6}).gain).c_str());
    CHECK(joined(trackOf(stage, "/One").gain) == "0.5", "a single key counts, not the default under it");
    CHECK(trackOf(stage, "/S", {0.0, 1e12}).gain.size() == std::size_t(kMostGainFrames), "a range without end is cut short");

    stage->SetInterpolationType(UsdInterpolationTypeHeld);
    CHECK(joined(trackOf(stage, "/S", {1.0, 6.0}).gain) == "0 0 0 1 1 1", "Held Between Keys");
}

USDCC_TEST(audio_prims) {
    const UsdStageRefPtr stage = stageOf(R"(
def Xform "World" {
    def SpatialAudio "B" {}
    def SpatialAudio "A" {
        def SpatialAudio "Below" {}
    }
    def SpatialAudio "Hidden" {
        token visibility = "invisible"
    }
    def SpatialAudio "Off" ( active = false ) {}
    def Mesh "Mesh" {}
}
class SpatialAudio "Class" {}
over "Over" {
    def SpatialAudio "Inside" {}
}
def Xform "Worldly" {
    def SpatialAudio "S" {}
}
)");
    CHECK(joined(audioPrims(stage)) == "/World/B /World/A /World/A/Below /World/Hidden /Worldly/S",
          "in the stage's order, an invisible one too: %s", joined(audioPrims(stage)).c_str());
    CHECK(joined(audioPrims(stage, SdfPath("/World/A"))) == "/World/A /World/A/Below", "under a prim, itself too");
    CHECK(audioPrims(stage, SdfPath("/World/Mesh")).empty(), "none under a mesh");
    CHECK(audioPrims(stage, SdfPath("/World/Off")).empty(), "asked for an inactive one");
    CHECK(audioPrims(stage, SdfPath("/Class")).empty(), "asked for a class");
    CHECK(audioPrims(stage, SdfPath("/Gone")).empty(), "asked for a prim that is gone");
    CHECK(audioPrims(nullptr).empty(), "no stage");
    CHECK(trackOf(stageOf(sound("S", "    token visibility = \"invisible\"")), "/S").authoredPath == "./a.wav",
          "an invisible prim has a track");
}

USDCC_TEST(audio_prims_payload) {
    const SdfLayerRefPtr shot = layerOf("def Xform \"Shot\" { def SpatialAudio \"S\" {}\n}\n");
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    stage->DefinePrim(SdfPath("/Shot")).GetPayloads().AddPayload(shot->GetIdentifier(), SdfPath("/Shot"));
    CHECK(joined(audioPrims(stage)) == "/Shot/S", "a loaded payload's sound");
    stage->Unload(SdfPath("/Shot"));
    CHECK(audioPrims(stage).empty(), "an unloaded one's is gone");
    stage->Load(SdfPath("/Shot"));
    CHECK(joined(audioPrims(stage)) == "/Shot/S", "and back");
}

USDCC_TEST(audio_prims_instances) {
    const std::string instance = " (\n    instanceable = true\n    references = ";
    const UsdStageRefPtr stage = stageOf(
        "class Xform \"Car\" { def Xform \"Engine\" { " + sound("S", "    uniform timecode startTime = 7") + "}\n}\n" +
        "class Xform \"Tree\" { def Mesh \"Leaves\" {}\n}\n" +
        "class Xform \"Street\" { def Xform \"Car\"" + instance + "</Car>\n) {}\n}\n" +
        "def Xform \"World\" {\n" + "def Xform \"A\"" + instance + "</Car>\n) {}\n" + "def Xform \"Tree\"" + instance +
        "</Tree>\n) {}\n" + "def Xform \"B\"" + instance + "</Car>\n) {}\n" + "def Xform \"C\"" + instance + "</Car>\n) {}\n" +
        "def Xform \"Street\"" + instance + "</Street>\n) {}\n" + "def SpatialAudio \"Last\" {}\n}\n");
    CHECK(!stage->GetPrototypes().empty(), "the stage has instances");
    const std::string all =
        "/World/A/Engine/S /World/B/Engine/S /World/C/Engine/S /World/Street/Car/Engine/S /World/Last";
    CHECK(joined(audioPrims(stage)) == all, "once in each instance, nested ones too: %s", joined(audioPrims(stage)).c_str());
    CHECK(joined(audioPrims(stage, SdfPath("/World/B"))) == "/World/B/Engine/S", "under an instance");
    CHECK(joined(audioPrims(stage, SdfPath("/World/B/Engine"))) == "/World/B/Engine/S", "under a prim inside one");
    CHECK(audioPrims(stage, SdfPath("/World/Tree")).empty(), "under an instance without a sound");
    const AudioTrack track = trackOf(stage, "/World/B/Engine/S");
    CHECK(track.start == 7.0 && track.prim == SdfPath("/World/B/Engine/S"), "a track by its path in the instance");
}
