// usdcc.usd.diff_stages (docs/in-progress/STAGE_DIFF.md §8): two in-memory stages, a change of each
// kind, layers mode and a root. Runs in usdcc_python_tests.
#include "python_test_app.h"
#include "test_harness.h"

#include "usdcc/scripting/python_runtime.h"

#include <string>

using usdcc::test::pythonTestApp;

namespace {
bool python(const std::string& code) { return pythonTestApp().python.runString(code, "<stage diff test>"); }

// evaluate() has globals of its own: the stages and diff_stages are in the module
// stage_diff_test, which the setup puts in sys.modules.
std::string evaluated(const std::string& expression) {
    const auto value = pythonTestApp().python.evaluate("(lambda t: " + expression + ")(__import__('stage_diff_test'))");
    return value ? *value : "?";
}
}  // namespace

USDCC_TEST(stage_diff_python) {
    CHECK(python(R"(
import sys, types
from pxr import Usd, Sdf
import usdcc.usd
t = types.ModuleType("stage_diff_test")
sys.modules["stage_diff_test"] = t
t.diff = usdcc.usd.diff_stages
t.A = Usd.Stage.CreateInMemory()
t.B = Usd.Stage.CreateInMemory()
for stage in (t.A, t.B):
    stage.DefinePrim("/World", "Xform")
    stage.DefinePrim("/World/Same", "Xform")
t.A.DefinePrim("/World/Gone", "Xform")
t.B.DefinePrim("/World/New", "Xform")
t.A.GetPrimAtPath("/World/Same").CreateAttribute("size", Sdf.ValueTypeNames.Double).Set(1.0)
t.B.GetPrimAtPath("/World/Same").CreateAttribute("size", Sdf.ValueTypeNames.Double).Set(2.0)
del t
)"),
          "stages made");

    CHECK(evaluated("[(c['change'], c['path']) for c in t.diff(t.A, t.B)]") ==
              "[('removed', '/World/Gone'), ('added', '/World/New'), ('changed', '/World/Same.size')]",
          "one change of each kind, in walk order: %s", evaluated("[(c['change'], c['path']) for c in t.diff(t.A, t.B)]").c_str());
    CHECK(evaluated("[(c['old'], c['new']) for c in t.diff(t.A, t.B) if c['change'] == 'changed']") == "[('1', '2')]",
          "values are their USDA text");
    CHECK(evaluated("'event' in t.diff(t.A, t.B)[0]") == "False", "no event key");
    CHECK(evaluated("t.diff(t.A, t.A)") == "[]", "a stage is the same as itself");
    CHECK(evaluated("len(t.diff(t.A, t.B, tolerance=1.5))") == "2", "tolerance");
    CHECK(evaluated("[c['path'] for c in t.diff(t.A, t.B, root='/World/Same')]") == "['/World/Same.size']", "root");
    CHECK(evaluated("len(t.diff(t.A, t.B, layers=True)) >= 3") == "True", "layers mode");
}
