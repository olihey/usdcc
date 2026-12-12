// usdcc.usd.diff_stages (docs/STAGE_DIFF.md §8): two in-memory stages, a change of each kind,
// layers mode and a root. Runs in usdcc_python_tests.
#include "python_test_app.h"
#include "test_harness.h"

#include "usdcc/scripting/python_runtime.h"

#include <string>

using usdcc::test::pythonTestApp;

namespace {
bool python(const std::string& code) { return pythonTestApp().python.runString(code, "<stage diff test>"); }

std::string evaluated(const std::string& expression) {
    const auto value = pythonTestApp().python.evaluate(expression);
    return value ? *value : "?";
}
} // namespace

USDCC_TEST(stage_diff_python) {
    pythonTestApp();
    CHECK(python(R"(
from pxr import Usd, Sdf
import usdcc.usd
DIFF_A = Usd.Stage.CreateInMemory()
DIFF_B = Usd.Stage.CreateInMemory()
for stage in (DIFF_A, DIFF_B):
    stage.DefinePrim("/World", "Xform")
    stage.DefinePrim("/World/Same", "Xform")
DIFF_A.DefinePrim("/World/Gone", "Xform")
DIFF_B.DefinePrim("/World/New", "Xform")
DIFF_A.GetPrimAtPath("/World/Same").CreateAttribute("size", Sdf.ValueTypeNames.Double).Set(1.0)
DIFF_B.GetPrimAtPath("/World/Same").CreateAttribute("size", Sdf.ValueTypeNames.Double).Set(2.0)
)"),
          "stages made");

    CHECK(evaluated("[(c['change'], c['path']) for c in usdcc.usd.diff_stages(DIFF_A, DIFF_B)]") ==
              "[('removed', '/World/Gone'), ('added', '/World/New'), ('changed', '/World/Same.size')]",
          "one change of each kind, in walk order");
    CHECK(evaluated("[(c['old'], c['new']) for c in usdcc.usd.diff_stages(DIFF_A, DIFF_B) if c['change'] == 'changed']") ==
              "[('1', '2')]",
          "values are their USDA text");
    CHECK(evaluated("'event' in usdcc.usd.diff_stages(DIFF_A, DIFF_B)[0]") == "False", "no event key");
    CHECK(evaluated("usdcc.usd.diff_stages(DIFF_A, DIFF_A)") == "[]", "a stage is the same as itself");
    CHECK(evaluated("len(usdcc.usd.diff_stages(DIFF_A, DIFF_B, tolerance=1.5))") == "2", "tolerance");
    CHECK(evaluated("[c['path'] for c in usdcc.usd.diff_stages(DIFF_A, DIFF_B, root='/World/Same')]") ==
              "['/World/Same.size']",
          "root");
    CHECK(evaluated("len(usdcc.usd.diff_stages(DIFF_A, DIFF_B, layers=True)) >= 3") == "True", "layers mode");
}
