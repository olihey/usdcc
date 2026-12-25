// usdcc.shading's MDL search folders (docs/done/MATERIAL_EDITOR.md §3.5): set from Python,
// their modules' materials are in the catalog at once.
#include "python_test_app.h"
#include "test_harness.h"

#include "usdcc/scripting/python_runtime.h"

#include <string>

using usdcc::test::pythonTestApp;

USDCC_TEST(mdl_python_search_paths) {
    auto& python = pythonTestApp().python;
    CHECK(python.runString(R"(
import usdcc.shading as shading
folder = r")" USDCC_TEST_DATA_DIR R"(/mdl"
shading.set_mdl_search_paths([folder])
assert shading.mdl_search_paths() == [folder], shading.mdl_search_paths()
mdl = [node for node in shading.catalog() if node["shading_system"] == "mdl"]
surface = [node for node in mdl if node["identifier"] == "mdl:usdcc_test_base::usdcc_surface"]
assert surface and surface[0]["label"] == "usdcc Surface" and surface[0]["context"] == "surface", surface
assert all(node["identifier"] != "mdl:usdcc_test_base::hidden_helper" for node in mdl)
)"),
          "the test modules' nodes are in the catalog");
}
