// usdcc.usd.audio_tracks (docs/in-progress/AUDIO.md §2): the sounds of a stage that is open in
// the app and of one that isn't, as dicts. Runs in usdcc_python_tests.
#include "python_test_app.h"
#include "test_harness.h"

#include "usdcc/scripting/python_runtime.h"

#include <string>

using usdcc::test::pythonTestApp;

namespace {
bool python(const std::string& code) { return pythonTestApp().python.runString(code, "<audio tracks test>"); }

// evaluate() has globals of its own: what the checks name is in the module audio_tracks_test,
// which the setup puts in sys.modules.
std::string evaluated(const std::string& expression) {
    const auto value = pythonTestApp().python.evaluate("(lambda t: " + expression + ")(__import__('audio_tracks_test'))");
    return value ? *value : "?";
}
}  // namespace

USDCC_TEST(audio_tracks_python) {
    CHECK(python(R"(
import sys, types
from pxr import Sdf, Usd, UsdMedia
import usdcc.usd
t = types.ModuleType("audio_tracks_test")
sys.modules["audio_tracks_test"] = t
t.tracks = usdcc.usd.audio_tracks
t.stage = Usd.Stage.CreateInMemory()
music = UsdMedia.SpatialAudio.Define(t.stage, "/World/Music")
music.CreateFilePathAttr("./song.mp3")
music.CreateAuralModeAttr("nonSpatial")
music.CreateStartTimeAttr(Sdf.TimeCode(3))
music.CreateMediaOffsetAttr(1.5)
wind = UsdMedia.SpatialAudio.Define(t.stage, "/World/Wind")
wind.CreateFilePathAttr("./wind.wav")
wind.CreatePlaybackModeAttr("loopFromStage")
wind.CreateGainAttr().Set(0.0, 1)
wind.GetGainAttr().Set(1.0, 3)
UsdMedia.SpatialAudio.Define(t.stage, "/World/Empty")
t.stage.SetStartTimeCode(1)
t.stage.SetEndTimeCode(4)
del t
)"),
          "stage made");
    CHECK(evaluated("t.tracks(t.stage)[0]") ==
              "{'prim': '/World/Music', 'path': './song.mp3', 'file': '', 'start': 3.0, 'end': None, 'loops': False, "
              "'media_offset': 1.5, 'spatial': False, 'gain': [1.0]}",
          "a sound: %s", evaluated("t.tracks(t.stage)[0]").c_str());
    CHECK(evaluated("[(s['prim'], s['start'], s['end'], s['loops'], s['gain']) for s in t.tracks(t.stage)[1:]]") ==
              "[('/World/Wind', 1.0, 5.0, True, [0.0, 0.5, 1.0, 1.0])]",
          "a loop with animated gain, and no track without a file: %s", evaluated("t.tracks(t.stage)[1:]").c_str());
    CHECK(evaluated("t.tracks(__import__('pxr.Usd').Usd.Stage.CreateInMemory())") == "[]", "a stage without sound");

    // Open in the app, gain is read over the playback range.
    CHECK(python(R"(
import sys, tempfile
import usdcc.usd
t = sys.modules["audio_tracks_test"]
with tempfile.TemporaryDirectory() as folder:
    t.stage.GetRootLayer().Export(folder + "/shot.usda")
    t.opened = usdcc.usd.open_stage(folder + "/shot.usda")
usdcc.usd.set_current_stage(t.opened)
usdcc.usd.set_playback_range(2, 3)
)"),
          "stage opened");
    CHECK(evaluated("[s['gain'] for s in t.tracks()]") == "[[1.0], [0.5, 1.0]]", "the current stage, over its playback range: %s",
          evaluated("t.tracks()").c_str());
    CHECK(python(R"(
import sys
import usdcc.usd
t = sys.modules["audio_tracks_test"]
usdcc.usd.close_stage(t.opened)
del t.opened, t.stage
try:
    usdcc.usd.audio_tracks("not a stage")
except (TypeError, ValueError):
    pass
else:
    raise AssertionError("a string isn't a stage")
)"),
          "a string is refused");
}
