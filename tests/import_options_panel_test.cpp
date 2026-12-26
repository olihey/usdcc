// File > Import's options in the asset picker's Options section
// (docs/in-progress/MESH_IMPORT.md §9, docs/in-progress/ASSET_PICKER.md §3.3): they follow the
// files chosen. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/usd/import_options_panel.h"
#include "usdcc/usd/mesh_import.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QRadioButton>
#include <QTemporaryDir>

#include <cstdio>
#include <memory>

namespace mesh_import = usdcc::usd::mesh_import;
using mesh_import::ImportOptionsPanel;
using usdcc::usd::Stage;
using usdcc::usd::StageRefPtr;
PXR_NAMESPACE_USING_DIRECTIVE

USDCC_TEST(import_options_follow_the_files) {
    TestSettings settings;
    QTemporaryDir temp;
    const QString shot = QDir::cleanPath(temp.filePath("shot.usda"));
    const SdfLayerRefPtr root = SdfLayer::CreateNew(shot.toStdString());
    const StageRefPtr stage = std::make_shared<Stage>(UsdStage::Open(root));
    const QString beside = QDir::cleanPath(temp.path());
    const auto folder = [](const ImportOptionsPanel& panel) {
        return QDir::cleanPath(QDir::fromNativeSeparators(panel.folderEdit()->text()));
    };

    ImportOptionsPanel panel(stage, mesh_import::Options{});
    CHECK(panel.key() == "import" && panel.openAtFirst(), "its section starts open: where an import goes is worth seeing");
    CHECK(panel.convertButton()->isChecked() && panel.emissionShown() && panel.folderLabel()->text() == "Save in" &&
              folder(panel) == beside + "/imported",
          "no file yet: the defaults, and the folder imports go in: %s", qPrintable(folder(panel)));
    CHECK(panel.fixUnitsBox()->text().contains("up"), "Fix units names the stage's: %s", qPrintable(panel.fixUnitsBox()->text()));

    // One file: its own folder, and what its format has.
    panel.setFiles({"/models/Helmet.glb"});
    mesh_import::Options options = panel.options();
    CHECK(panel.folderLabel()->text() == "Save to" && folder(panel) == beside + "/imported/Helmet" &&
              options.folder == folder(panel).toStdString() && options.mode == mesh_import::Mode::Convert,
          "a glb is converted, into a folder of its own: %s", qPrintable(folder(panel)));
    CHECK(panel.emissionShown() && panel.problem().isEmpty(), "with Emission, as glTF has it");
    CHECK(panel.summary() == "saved to imported/Helmet", "closed, the section says where: %s", qPrintable(panel.summary()));
    panel.setFiles({"/models/scan.ply"});
    CHECK(!panel.emissionShown() && folder(panel) == beside + "/imported/scan", "a ply has no Emission, and its own folder");

    // What the user typed for a file stays while that file is chosen, and goes with another.
    panel.folderEdit()->setText(temp.filePath("elsewhere"));
    panel.setFiles({"/models/scan.ply"});
    CHECK(folder(panel) == QDir::cleanPath(temp.filePath("elsewhere")), "typed, kept for the same file: %s",
          qPrintable(folder(panel)));
    panel.setFiles({"/other/Chair.obj"});
    CHECK(folder(panel) == beside + "/imported/Chair", "another file, its own again: %s", qPrintable(folder(panel)));

    // Several: the folder each gets one of its own in.
    panel.setFiles({"/models/Helmet.glb", "/models/scan.ply"});
    CHECK(panel.folderLabel()->text() == "Save each in" && folder(panel) == beside + "/imported" && panel.emissionShown(),
          "several: %s", qPrintable(folder(panel)));

    // A folder chosen with the button is where every import goes, whatever is chosen after.
    panel.setBaseFolder(temp.filePath("library"));
    CHECK(folder(panel) == QDir::cleanPath(temp.filePath("library")), "chosen, for several: %s", qPrintable(folder(panel)));
    panel.setFiles({"/models/Helmet.glb"});
    CHECK(folder(panel) == QDir::cleanPath(temp.filePath("library/Helmet")), "and for one, a folder of its own in it: %s",
          qPrintable(folder(panel)));

    // The mode: an Alembic file starts referenced, a USD file is only ever referenced, and
    // what the user picked stands where it can.
    panel.setFiles({"/caches/sim.abc"});
    CHECK(panel.referenceButton()->isChecked() && panel.convertButton()->isEnabled() && !panel.folderEdit()->isEnabled() &&
              !panel.materialsBox()->isEnabled() && panel.options().mode == mesh_import::Mode::Reference,
          "Alembic starts on Reference, which needs no folder");
    CHECK(panel.summary() == "referenced as it is", "and says so: %s", qPrintable(panel.summary()));
    panel.setFiles({"/models/Helmet.glb"});
    CHECK(panel.convertButton()->isChecked(), "back on Import for a glb");
    panel.setFiles({"/assets/chair.usda"});
    CHECK(panel.referenceButton()->isChecked() && !panel.convertButton()->isEnabled(), "a USD file has only Reference");
    panel.setFiles({"/assets/chair.usda", "/models/Helmet.glb"});
    CHECK(panel.convertButton()->isChecked() && panel.convertButton()->isEnabled() && panel.folderEdit()->isEnabled(),
          "among others, they are converted and it is referenced");
    panel.referenceButton()->click();
    panel.setFiles({"/models/scan.ply"});
    CHECK(panel.referenceButton()->isChecked(), "Reference, picked, stays for the next file");
    panel.convertButton()->click();
    panel.setFiles({"/caches/sim.abc"});
    CHECK(panel.convertButton()->isChecked(), "as does Import, even for Alembic");

    // Copy into the stage: the textures still go to the folder, and there's no arc to make a
    // payload.
    panel.setFiles({"/models/Helmet.glb"});
    panel.copyButton()->click();
    CHECK(panel.options().mode == mesh_import::Mode::Copy && panel.folderEdit()->isEnabled() &&
              panel.materialsBox()->isEnabled() && !panel.payloadBox()->isEnabled(),
          "a copy keeps the folder and the materials, and has no payload");
    CHECK(panel.summary() == "copied into the stage, textures saved to library/Helmet", "and says so: %s",
          qPrintable(panel.summary()));
    panel.setFiles({"/assets/chair.usda"});
    CHECK(panel.referenceButton()->isChecked() && !panel.copyButton()->isEnabled(), "a USD file isn't copied either");
    panel.setFiles({"/models/scan.ply"});
    CHECK(panel.copyButton()->isChecked(), "Copy, picked, stays for the next file");
    panel.convertButton()->click();
    CHECK(panel.payloadBox()->isEnabled(), "back on Import, a payload can be asked for");

    panel.materialsBox()->setCurrentIndex(panel.materialsBox()->findData(int(mesh_import::Materials::MaterialX)));
    panel.fixUnitsBox()->setChecked(false);
    panel.payloadBox()->setChecked(true);
    panel.setFiles({"/models/Helmet.glb"});
    panel.emissionPhysicalButton()->setChecked(true);
    options = panel.options();
    CHECK(options.materials == mesh_import::Materials::MaterialX && options.emission == mesh_import::Emission::Physical &&
              !options.fixUnits && options.payload,
          "the rest as set");
    CHECK(panel.summary() == "saved to library/Helmet, MaterialX, physical emission, units and axis as they are, as a payload",
          "all of it in the header: %s", qPrintable(panel.summary()));
    panel.setFiles({"/models/scan.ply"});
    CHECK(panel.options().emission == mesh_import::Emission::AsFile, "Emission is only asked of the formats that have it");
}

// A stage never saved has no folder beside it: a conversion needs one chosen.
USDCC_TEST(import_options_need_a_folder) {
    TestSettings settings;
    const StageRefPtr stage = std::make_shared<Stage>(UsdStage::CreateInMemory());
    mesh_import::Options defaults;
    defaults.mode = mesh_import::Mode::Reference;
    defaults.materials = mesh_import::Materials::PreviewSurface;
    ImportOptionsPanel panel(stage, defaults);
    CHECK(panel.referenceButton()->isChecked() && panel.materialsBox()->currentData().toInt() == int(defaults.materials),
          "it starts on what Settings > Import says");
    panel.setFiles({"/models/Helmet.glb"});
    CHECK(panel.folderEdit()->text().isEmpty() && panel.problem().isEmpty(), "referenced, it needs no folder");
    panel.convertButton()->click();
    CHECK(!panel.problem().isEmpty() && panel.blocker() == panel.problem(), "converted, it does, known at once: %s",
          qPrintable(panel.problem()));
    QTemporaryDir temp;
    panel.setBaseFolder(temp.path());
    CHECK(panel.problem().isEmpty() && panel.options().folder == QDir::cleanPath(temp.filePath("Helmet")).toStdString(),
          "one chosen will do: %s", panel.options().folder.c_str());
    panel.setFiles({"/assets/chair.usda"});
    panel.folderEdit()->clear();
    CHECK(panel.problem().isEmpty(), "a USD file is referenced whatever the mode");
    panel.setFiles({"/models/scan.ply"});
    panel.folderEdit()->clear();
    CHECK(!panel.problem().isEmpty(), "a conversion with no folder is still refused");
    panel.copyButton()->click();
    CHECK(panel.problem().isEmpty() && panel.options().folder.empty() &&
              panel.summary() == "copied into the stage, Preview surface",
          "a copy isn't: it needs one only for textures: %s", qPrintable(panel.summary()));

    // A file with textures is refused while the picker is open, by name; one without isn't.
    if (!SdfFileFormat::FindByExtension("glb") || !SdfFileFormat::FindByExtension("ply")) {
        std::printf("  skipped: this OpenUSD install has no file format for .glb or .ply\n");
        return;
    }
    const QString formats = QStringLiteral(USDCC_TEST_DATA_DIR) + "/formats/";
    panel.setFiles({formats + "triangle.ply"});
    panel.folderEdit()->clear();
    CHECK(panel.problem().isEmpty(), "a PLY has no textures, so a copy needs no folder: %s", qPrintable(panel.problem()));
    panel.setFiles({formats + "triangle.ply", formats + "textured_cube.glb"});
    panel.folderEdit()->clear();
    CHECK(panel.blocker().isEmpty(), "nothing is known of the cube before it's read");
    CHECK(panel.problem().contains("textured_cube.glb") && !panel.problem().contains("triangle.ply"),
          "the cube's textures need one: %s", qPrintable(panel.problem()));
    CHECK(panel.blocker() == panel.problem(), "which is then known at once, for the picker's button");
    panel.setBaseFolder(temp.path());
    CHECK(panel.problem().isEmpty() && panel.blocker().isEmpty(), "and one chosen will do");
}
