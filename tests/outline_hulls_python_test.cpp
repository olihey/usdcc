// Tools > Sketchfab > Remove outlines (docs/done/OUTLINE_HULLS.md): the shipped plugin's command on
// the current stage, as the one undo step a menu action is, what it says, and
// usdcc.usd.remove_outlines() on a stage that isn't open. Runs in usdcc_python_tests.
#include "python_test_app.h"
#include "test_harness.h"

#include "usdcc/scripting/python_runtime.h"
#include "usdcc/scripting/script_runner.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <QUndoStack>

#include <string>

using usdcc::test::pythonTestApp;

namespace {
bool python(const std::string& code) { return pythonTestApp().python.runString(code, "<outline hulls test>"); }

// evaluate() has globals of its own: what the checks name is in the module outline_hulls_test,
// which the setup puts in sys.modules.
std::string evaluated(const std::string& expression) {
    const auto value = pythonTestApp().python.evaluate("(lambda t: " + expression + ")(__import__('outline_hulls_test'))");
    return value ? *value : "?";
}
}  // namespace

USDCC_TEST(outline_hulls_python) {
    auto& app = pythonTestApp();
    CHECK(python(R"(
import logging, sys, tempfile, types
from pxr import Usd, UsdGeom
import usdcc.usd
t = types.ModuleType("outline_hulls_test")
sys.modules["outline_hulls_test"] = t
sys.path.insert(0, r')" +
                 std::string(USDCC_SOURCE_DIR) +
                 R"(/src/plugins/sketchfab_fix/python')
try:
    import usdcc_sketchfab_fix
finally:
    del sys.path[0]
t.plugin = usdcc_sketchfab_fix
t.said = []
class Said(logging.Handler):
    def emit(self, record):
        t.said.append((record.levelname, record.getMessage()))
log = logging.Logger("outline_hulls_test")
log.addHandler(Said())
usdcc_sketchfab_fix.PLUGIN = types.SimpleNamespace(log=log)

def box(stage, path, sizes):
    # Boxes around the origin; a negative size is one turned inside out.
    points, counts, indices = [], [], []
    faces = [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)]
    for size in sizes:
        first = len(points)
        half = abs(size) / 2
        points += [(x * half, y * half, z * half) for x in (-1, 1) for y in (-1, 1) for z in (-1, 1)]
        for face in faces:
            counts.append(4)
            indices += [first + i for i in (face if size > 0 else face[::-1])]
    mesh = UsdGeom.Mesh.Define(stage, path)
    mesh.CreatePointsAttr(points)
    mesh.CreateFaceVertexCountsAttr(counts)
    mesh.CreateFaceVertexIndicesAttr(indices)

def scene():
    stage = Usd.Stage.CreateInMemory()
    box(stage, "/Body", [2])
    box(stage, "/Line", [-2.05])
    UsdGeom.XformCommonAPI(UsdGeom.Xform.Define(stage, "/Aside")).SetTranslate((10, 0, 0))
    box(stage, "/Aside/Pair", [2, -2.05])
    return stage

t.loose = scene()
with tempfile.TemporaryDirectory() as folder:
    source = scene()
    source.GetRootLayer().Export(folder + "/toon.usda")
    t.opened = usdcc.usd.open_stage(folder + "/toon.usda")
usdcc.usd.set_current_stage(t.opened)
)"),
          "stages made");

    CHECK(evaluated("__import__('usdcc.usd').usd.remove_outlines(t.loose)") ==
              "{'deactivated': ['/Line'], 'cut': {'/Aside/Pair': 6}, 'skipped': {}, 'instances': 0}",
          "a stage that isn't open");
    CHECK(evaluated("__import__('usdcc.usd').usd.remove_outlines(t.loose)") == "{'deactivated': [], 'cut': {}, 'skipped': {}, 'instances': 0}",
          "and nothing the second time");

    const auto stage = app.stages.currentStage();
    CHECK(stage, "the stage is current");
    if (!stage) return;
    const int before = app.undo.stack(stage)->count();
    app.runner.runAsOneStep(QStringLiteral("Remove outlines"), [] { return python("import sys\nsys.modules['outline_hulls_test'].plugin.remove_outlines()\n"); });
    const std::string shown = "(t.opened.GetPrimAtPath('/Line').IsActive(), len(t.opened.GetPrimAtPath('/Aside/Pair').GetAttribute('faceVertexCounts').Get()))";
    CHECK(evaluated(shown) == "(False, 6)", "the command: %s", evaluated(shown).c_str());
    CHECK(evaluated("t.said[-1]") == "('INFO', 'Deactivated 1 mesh\\nCut 6 faces from 1 mesh')", "what it says: %s", evaluated("t.said[-1]").c_str());
    QUndoStack* const undo = app.undo.stack(stage);
    CHECK(undo->count() == before + 1 && undo->undoText() == "Remove outlines", "one step: %s", qPrintable(undo->undoText()));
    undo->undo();
    CHECK(evaluated(shown) == "(True, 12)", "Undo puts all of it back: %s", evaluated(shown).c_str());
    undo->redo();
    CHECK(evaluated(shown) == "(False, 6)", "and Redo takes it out: %s", evaluated(shown).c_str());

    CHECK(python("import sys\nsys.modules['outline_hulls_test'].plugin.remove_outlines()\n"), "run again");
    CHECK(evaluated("t.said[-1]") == "('INFO', 'No outlines found')", "nothing left: %s", evaluated("t.said[-1]").c_str());
    CHECK(evaluated("t.plugin.describe_removal({'deactivated': [], 'cut': {'/A': 1200, '/B': 1}, 'skipped': {'/C': 'Why.'}, 'instances': 2})") ==
              "['Cut 1,201 faces from 2 meshes', 'Left 1 mesh alone: the Log panel says why', '2 instances not searched']",
          "the other lines");
    CHECK(python(R"(
import sys
import usdcc.usd
t = sys.modules["outline_hulls_test"]
usdcc.usd.close_stage(t.opened)
del t.opened, t.loose, sys.modules["usdcc_sketchfab_fix"]
)"),
          "stage closed");
}
