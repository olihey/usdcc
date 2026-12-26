// usdcc.usd.import_asset() (docs/in-progress/MESH_IMPORT.md §10): a .glb into an open stage,
// converted beside it, as one undo step named after the file, and the errors it raises. Runs in
// usdcc_python_tests. Skipped, with a line saying so, without the glTF plugin.
#include "python_test_app.h"
#include "test_harness.h"

#include "usdcc/scripting/python_runtime.h"
#include "usdcc/scripting/script_runner.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <QCoreApplication>
#include <QUndoStack>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using usdcc::test::pythonTestApp;
using usdcc::usd::StageRefPtr;

USDCC_TEST(python_import_asset) {
    if (!PXR_NS::SdfFileFormat::FindByExtension("glb")) {
        std::printf("  skipped: this OpenUSD install has no file format for .glb\n");
        return;
    }
    auto& app = pythonTestApp();
    namespace fs = std::filesystem;
    const fs::path folder =
        fs::temp_directory_path() / ("usdcc_import_" + std::to_string(QCoreApplication::applicationPid()));
    fs::create_directories(folder);
    const fs::path shot = folder / "shot.usda";
    std::ofstream(shot) << "#usda 1.0\n(\n    defaultPrim = \"World\"\n    upAxis = \"Z\"\n    metersPerUnit = 0.01\n)\n"
                           "def Xform \"World\" {}\n";
    const StageRefPtr stage = app.stages.openStage(shot.string());
    CHECK(stage, "the stage opens");
    if (!stage) return;
    const std::string glb = std::string(USDCC_TEST_DATA_DIR) + "/formats/textured_cube.glb";
    const std::string open =
        "import usdcc.usd\nstage = next(s for s in usdcc.usd.stages() if s.GetRootLayer().realPath"
        ".replace('\\\\', '/').lower() == r'" +
        shot.generic_string() + "'.lower())\n";

    app.python.runString(open + "import builtins\nbuiltins.result = usdcc.usd.import_asset(r'" + glb + "', stage=stage)\n");
    const auto value = [&](const std::string& expression) {
        return app.python.evaluate(expression).value_or("<raised>");
    };
    CHECK(value("result['prim']") == "/World/textured_cube", "under the default prim: %s", value("result['prim']").c_str());
    CHECK(value("result['asset_path']") == "./imported/textured_cube/textured_cube.usdc", "relative to the stage: %s",
          value("result['asset_path']").c_str());
    CHECK(value("len(result['textures'])") == "3", "three textures: %s", value("len(result['textures'])").c_str());
    CHECK(value("result['correction']") == "Y-up, 1 m → Z-up, 1 cm", "corrected: %s", value("result['correction']").c_str());
    CHECK(fs::is_regular_file(folder / "imported/textured_cube/textured_cube.usdc"), "the .usdc is beside the stage");
    CHECK(stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath("/World/textured_cube/TestCube/CubeMesh")),
          "and its mesh is on the stage");
    QUndoStack* undo = app.undo.stack(stage);
    CHECK(undo->undoText() == "Import textured_cube", "one step, named after it: %s", qPrintable(undo->undoText()));
    undo->undo();
    CHECK(!stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath("/World/textured_cube")), "which Undo takes away");

    // A reference to the file itself, and into a prim named.
    app.python.runString(open + "import builtins\nbuiltins.live = usdcc.usd.import_asset(r'" + glb +
                         "', '/World', stage, mode='reference', fix_units=False)\n");
    CHECK(value("live['layer']") == "", "nothing converted");
    CHECK(value("live['asset_path'].endswith('textured_cube.glb')") == "True", "the .glb is referenced: %s",
          value("live['asset_path']").c_str());

    CHECK(value("result['emission_scaled']") == "1", "the cube's emission shown as in the file: %s",
          value("result['emission_scaled']").c_str());
    app.python.runString(open + "import builtins\nbuiltins.physical = usdcc.usd.import_asset(r'" + glb +
                         "', '/World', stage, emission='physical')\n");
    CHECK(value("physical['emission_scaled']") == "0", "kept at 1000 when asked: %s", value("physical['emission_scaled']").c_str());

    // Built in the stage, with no .usdc.
    app.python.runString(open + "import builtins\nbuiltins.copied = usdcc.usd.import_asset(r'" + glb +
                         "', '/World', stage, mode='copy', folder=r'" + (folder / "copied").generic_string() + "')\n");
    CHECK(value("copied['layer']") == "" && value("copied['asset_path']") == "", "a copy has no file to reference");
    CHECK(value("len(copied['textures'])") == "3" && fs::is_directory(folder / "copied/textures") &&
              !fs::exists(folder / "copied/textured_cube.usdc"),
          "only its textures are written: %s", value("len(copied['textures'])").c_str());
    CHECK(stage->usdStage()->GetRootLayer()->GetPrimAtPath(PXR_NS::SdfPath(value("copied['prim']") + "/TestCube/CubeMesh")),
          "and its mesh is in the stage's own layer: %s", value("copied['prim']").c_str());

    // What it refuses.
    CHECK(value("__import__('usdcc.usd').usd.import_asset(r'" + glb + "', mode='bake')") == "<raised>",
          "an unknown mode raises");
    app.python.runString(open +
                         "import builtins\ntry:\n    usdcc.usd.import_asset('/no/such/file.glb', stage=stage)\n"
                         "    builtins.message = ''\nexcept ValueError as error:\n    builtins.message = str(error)\n");
    CHECK(value("'isn' in message") == "True", "a missing file raises ValueError, with why: %s", value("message").c_str());

    app.stages.closeStage(stage);
    std::error_code error;
    fs::remove_all(folder, error);
}
