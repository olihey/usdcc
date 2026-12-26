// usdcc.usd.package_stage() (docs/in-progress/STAGE_PACKAGE.md §6): a stage opened in the app,
// packaged in both layouts and as a .usdz, and a layout or a container it doesn't know refused.
// Runs in usdcc_python_tests.
#include "python_test_app.h"
#include "test_harness.h"

#include "usdcc/scripting/python_runtime.h"

#include <string>

using usdcc::test::pythonTestApp;

namespace {
bool python(const std::string& code) { return pythonTestApp().python.runString(code, "<stage package test>"); }

std::string evaluated(const std::string& expression) {
    const auto value = pythonTestApp().python.evaluate("(lambda t: " + expression + ")(__import__('stage_package_test'))");
    return value ? *value : "?";
}
}  // namespace

USDCC_TEST(stage_package_python) {
    CHECK(python(R"(
import os, sys, tempfile, types
import usdcc.usd
t = types.ModuleType("stage_package_test")
sys.modules["stage_package_test"] = t
t.folder = tempfile.mkdtemp()
project = os.path.join(t.folder, "project")
os.makedirs(os.path.join(project, "shots"))
os.makedirs(os.path.join(project, "assets"))
with open(os.path.join(project, "assets", "box.usda"), "w") as f:
    f.write('#usda 1.0\n(\n    defaultPrim = "Box"\n)\ndef Cube "Box"\n{\n}\n')
with open(os.path.join(project, "shots", "shot.usda"), "w") as f:
    f.write('#usda 1.0\ndef Xform "World" (\n    references = @../assets/box.usda@\n)\n{\n}\n')
t.stage = usdcc.usd.open_stage(os.path.join(project, "shots", "shot.usda"))
t.top = usdcc.usd.package_stage(os.path.join(t.folder, "top"), t.stage)
t.kept = usdcc.usd.package_stage(os.path.join(t.folder, "kept"), t.stage, layout="project", name_it_stage=True)
t.usdz = usdcc.usd.package_stage(os.path.join(t.folder, "shot.usdz"), t.stage)
t.asked = usdcc.usd.package_stage(os.path.join(t.folder, "asked.usdz"), t.stage, container="usdz", layout="project")
try:
    usdcc.usd.package_stage(os.path.join(t.folder, "other"), t.stage, layout="flat")
    t.refused = False
except ValueError:
    t.refused = True
try:
    usdcc.usd.package_stage(os.path.join(t.folder, "other.tar"), t.stage, container="tar")
    t.tar_refused = False
except ValueError:
    t.tar_refused = True
t.zip = usdcc.usd.package_stage(os.path.join(t.folder, "shot.zip"), t.stage)
t.flat = usdcc.usd.package_stage(os.path.join(t.folder, "flat"), t.stage, content="flattened")
try:
    usdcc.usd.package_stage(os.path.join(t.folder, "other"), t.stage, content="baked")
    t.content_refused = False
except ValueError:
    t.content_refused = True
usdcc.usd.close_stage(t.stage)
del t
)"),
          "packaged");
    CHECK(evaluated("(t.top['files'], t.top['problems'], t.top['missing'])") == "(2, [], [])",
          "two files, everything resolving: %s", evaluated("t.top").c_str());
    CHECK(evaluated("__import__('os').path.relpath(t.top['stage'], t.top['folder'])") == "shot.usda", "the stage on top");
    CHECK(evaluated("__import__('os').path.relpath(t.kept['stage'], t.kept['folder']).replace('\\\\', '/')") ==
              "shots/shot.usda",
          "the project's structure kept; stage.usd only names a stage on top: %s",
          evaluated("t.kept['stage']").c_str());
    CHECK(evaluated("t.refused") == "True", "a layout it doesn't know is a ValueError");
    CHECK(evaluated("(t.usdz['files'], t.usdz['problems'], t.usdz['stage'] == t.usdz['folder'])") == "(2, [], True)",
          "a destination ending in .usdz is one file that opens itself: %s", evaluated("t.usdz").c_str());
    CHECK(evaluated("__import__('os').path.isfile(t.usdz['stage']) and __import__('pxr').Usd.Stage.Open(t.usdz['stage']) is not None") ==
              "True",
          "and it opens");
    CHECK(evaluated("(t.asked['problems'], __import__('os').path.isfile(t.asked['folder']))") == "([], True)",
          "asked for by name, with a layout that a .usdz doesn't have: %s", evaluated("t.asked").c_str());
    CHECK(evaluated("t.tar_refused") == "True", "a container it doesn't know is a ValueError");
    CHECK(evaluated("(t.zip['files'], t.zip['problems'], __import__('zipfile').is_zipfile(t.zip['folder']))") == "(2, [], True)",
          "a destination ending in .zip is one .zip file: %s", evaluated("t.zip").c_str());
    CHECK(evaluated("sorted(__import__('zipfile').ZipFile(t.zip['folder']).namelist())") ==
              "['package.json', 'resources/assets/box.usda', 'shot.usda']",
          "which python reads, the folder's files in it: %s",
          evaluated("sorted(__import__('zipfile').ZipFile(t.zip['folder']).namelist())").c_str());
    CHECK(evaluated("(t.flat['files'], t.flat['problems'], __import__('os').path.basename(t.flat['stage']))") == "(1, [], 'shot.usdc')",
          "flattened, the stage is one .usdc: %s", evaluated("t.flat").c_str());
    CHECK(evaluated("t.content_refused") == "True", "a content it doesn't know is a ValueError");
    python("import shutil, sys\nshutil.rmtree(sys.modules['stage_package_test'].folder, ignore_errors=True)");
}
