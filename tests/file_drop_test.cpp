// Dropping files onto a stage (docs/in-progress/FILE_DROP.md): what a drop would do and why not, a
// reference under a row, between rows and at the root, Shift for a payload, the viewport's
// parent and point on a hit, on a miss and at the horizon, several files stepping aside,
// another format converted first, and that it is one undo step. Runs in usdcc_tests: the
// Outliner's and the viewport's own events are in outliner_drag_test.cpp.
#include "test_harness.h"

#include "usdcc/usd/file_drop.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/base/gf/ray.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/payload.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformCommonAPI.h>
#include <pxr/usd/usdGeom/xformable.h>

#include <QMimeData>
#include <QTemporaryDir>
#include <QUndoStack>
#include <QUrl>

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace file_drop = usdcc::usd::file_drop;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
std::string formats(const std::string& file) { return std::string(USDCC_TEST_DATA_DIR) + "/formats/" + file; }

bool hasPlugin(const std::string& extension) {
    if (SdfFileFormat::FindByExtension(extension)) return true;
    std::printf("  skipped: this OpenUSD install has no file format for .%s\n", extension.c_str());
    return false;
}

// Not "near": the Windows headers define that as an empty macro.
bool closeTo(const GfVec3d& a, const GfVec3d& b) { return (a - b).GetLength() < 1e-6; }

// A stage saved in a folder of its own, with /World as its default prim, and files to drop
// beside it.
struct Scene {
    QTemporaryDir temp;
    StageManager manager;
    UndoManager undo;
    StageRefPtr stage;

    Scene() {
        undo.trackSelection(manager);  // as the app does: a drop's selection is in its step
        const SdfLayerRefPtr root = SdfLayer::CreateNew(path("shot.usda"));
        stage = manager.adoptStage(UsdStage::Open(root));
        usd()->DefinePrim(SdfPath("/World"), TfToken("Xform"));
        usd()->SetDefaultPrim(usd()->GetPrimAtPath(SdfPath("/World")));
    }
    UsdStageRefPtr usd() const { return stage->usdStage(); }
    std::string path(const char* name) const { return temp.filePath(QString::fromUtf8(name)).toStdString(); }
    void define(const char* primPath, const char* type = "Xform") { usd()->DefinePrim(SdfPath(primPath), TfToken(type)); }
    bool has(const char* primPath) const { return static_cast<bool>(usd()->GetPrimAtPath(SdfPath(primPath))); }

    // A file with one cube of `size` under its default prim, which is moved by `translate`
    // when that's given.
    std::string cubeFile(const char* name, double size = 2.0, const char* translate = nullptr) const {
        const std::string file = path(name);
        std::ofstream out(file);
        out << "#usda 1.0\n(\n    defaultPrim = \"Asset\"\n    metersPerUnit = 0.01\n    upAxis = \"Y\"\n)\n\n"
            << "def Xform \"Asset\"\n{\n";
        if (translate) {
            out << "    double3 xformOp:translate = " << translate << "\n"
                << "    uniform token[] xformOpOrder = [\"xformOp:translate\"]\n";
        }
        out << "    def Cube \"Geo\"\n    {\n        double size = " << size << "\n"
            << "        float3[] extent = [(" << -size / 2 << ", " << -size / 2 << ", " << -size / 2 << "), (" << size / 2 << ", "
            << size / 2 << ", " << size / 2 << ")]\n    }\n}\n";
        return file;
    }

    std::vector<std::string> childNames(const char* parent) const {
        std::vector<std::string> names;
        for (const UsdPrim& child : usd()->GetPrimAtPath(SdfPath(parent)).GetAllChildren()) names.push_back(child.GetName());
        return names;
    }
};

file_drop::Target onto(const char* parent, int row = -1) {
    file_drop::Target target;
    target.parent = SdfPath(parent);
    target.row = row;
    return target;
}

std::string joined(const std::vector<std::string>& names) {
    std::string text;
    for (const std::string& name : names) text += (text.empty() ? "" : ",") + name;
    return text;
}

GfVec3d worldPosition(const UsdPrim& prim) {
    return UsdGeomXformable(prim).ComputeLocalToWorldTransform(UsdTimeCode::Default()).ExtractTranslation();
}
}  // namespace

USDCC_TEST(file_drop_reads_the_files_of_a_drag) {
    QMimeData data;
    CHECK(file_drop::droppedFiles(&data).empty() && file_drop::droppedFiles(nullptr).empty(), "nothing in an empty drag");
    data.setUrls({QUrl::fromLocalFile(QStringLiteral("/show/props/chair.usd")), QUrl(QStringLiteral("https://example.com/a.usd")),
                  QUrl::fromLocalFile(QStringLiteral("/show/props/table.usd"))});
    const std::vector<std::string> files = file_drop::droppedFiles(&data);
    CHECK(files.size() == 2 && files[0].find("chair.usd") != std::string::npos && files[1].find("table.usd") != std::string::npos,
          "the local files, in their order: %zu", files.size());
}

USDCC_TEST(file_drop_says_what_it_will_do) {
    Scene s;
    s.define("/World/Props");
    s.define("/Off");
    s.usd()->GetPrimAtPath(SdfPath("/Off")).SetActive(false);
    const std::string chair = s.cubeFile("chair.usda");

    const file_drop::Plan plain = file_drop::plan(s.stage, {chair}, onto("/World/Props"), {});
    CHECK(plain.ok() && plain.note == QStringLiteral("Reference \"chair.usda\" → /World/Props"), "%s", qPrintable(plain.note));
    CHECK(plain.files.size() == 1 && plain.files[0].kind == file_drop::File::Kind::Reference && !plain.options.payload,
          "a USD file is referenced");

    const file_drop::Plan shift = file_drop::plan(s.stage, {chair}, onto("/World/Props"), Qt::ShiftModifier);
    CHECK(shift.ok() && shift.options.payload && shift.note == QStringLiteral("Payload \"chair.usda\" → /World/Props"),
          "Shift is a payload: %s", qPrintable(shift.note));

    const file_drop::Plan root = file_drop::plan(s.stage, {chair}, onto("/"), {});
    CHECK(root.ok() && root.note == QStringLiteral("Reference \"chair.usda\" → the root"), "%s", qPrintable(root.note));

    file_drop::Target viewport = onto("/World");
    viewport.point = GfVec3d(1.25, 0.0, -3.5);
    const file_drop::Plan placed = file_drop::plan(s.stage, {chair}, viewport, {});
    CHECK(placed.note == QStringLiteral("Reference \"chair.usda\" → /World  at (1.25, 0, -3.5)"), "%s", qPrintable(placed.note));

    const file_drop::Plan several = file_drop::plan(s.stage, {chair, s.cubeFile("table.usda")}, onto("/World"), {});
    CHECK(several.note == QStringLiteral("Reference 2 files → /World"), "%s", qPrintable(several.note));

    // Where it can't go, and what can't come in.
    const file_drop::Plan inactive = file_drop::plan(s.stage, {chair}, onto("/Off"), {});
    CHECK(!inactive.ok() && inactive.refusal.contains(QStringLiteral("inactive")), "not into an inactive prim: %s",
          qPrintable(inactive.refusal));
    const file_drop::Plan image = file_drop::plan(s.stage, {s.path("wood.png")}, onto("/World"), {});
    CHECK(!image.ok() && image.refusal.contains(QStringLiteral("wood.png")) && image.refusal.contains(QStringLiteral("texture")),
          "an image belongs on a texture's field: %s", qPrintable(image.refusal));
    const file_drop::Plan unknown = file_drop::plan(s.stage, {s.path("notes.xyz")}, onto("/World"), {});
    CHECK(!unknown.ok() && unknown.refusal.contains(QStringLiteral("no plugin reads it")), "%s", qPrintable(unknown.refusal));
    const file_drop::Plan mixed = file_drop::plan(s.stage, {chair, s.path("wood.png")}, onto("/World"), {});
    CHECK(mixed.ok() && mixed.note == QStringLiteral("Reference \"chair.usda\" → /World  (1 file can't be read)"), "%s",
          qPrintable(mixed.note));
    CHECK(!file_drop::plan(s.stage, {}, onto("/World"), {}).ok() && !file_drop::plan(nullptr, {chair}, onto("/World"), {}).ok(),
          "nothing to drop, and nowhere to");

    s.usd()->GetRootLayer()->SetPermissionToEdit(false);
    const file_drop::Plan locked = file_drop::plan(s.stage, {chair}, onto("/World"), {});
    CHECK(!locked.ok() && locked.refusal.contains(QStringLiteral("can't be edited")), "%s", qPrintable(locked.refusal));
    s.usd()->GetRootLayer()->SetPermissionToEdit(true);
}

USDCC_TEST(file_drop_references_under_a_row) {
    Scene s;
    s.define("/World/Props");
    const std::string chair = s.cubeFile("chair.usda");

    const file_drop::Dropped dropped = file_drop::drop(s.manager, s.undo, s.stage, {chair}, onto("/World/Props"), {});
    CHECK(dropped.results.size() == 1 && dropped.results[0].ok(), "%s",
          dropped.results.empty() ? "no result" : qPrintable(dropped.results[0].error));
    CHECK(dropped.prims == std::vector<SdfPath>{SdfPath("/World/Props/chair")}, "named after the file");
    const UsdPrim prim = s.usd()->GetPrimAtPath(SdfPath("/World/Props/chair"));
    CHECK(prim && prim.HasAuthoredReferences() && !prim.HasAuthoredPayloads(), "a reference");
    SdfReferenceListOp references;
    prim.GetMetadata(SdfFieldKeys->References, &references);
    CHECK(references.GetPrependedItems().size() == 1 && references.GetPrependedItems()[0].GetAssetPath() == "./chair.usda",
          "relative to the stage's layer: %s",
          references.GetPrependedItems().empty() ? "none" : references.GetPrependedItems()[0].GetAssetPath().c_str());
    CHECK(s.has("/World/Props/chair/Geo"), "the file's prims compose");
    CHECK(s.manager.selectedPaths(s.stage) == dropped.prims, "the new prim is selected");
    CHECK(s.manager.currentStage() == s.stage, "and its stage is the current one");

    QUndoStack* stack = s.undo.stack(s.stage);
    CHECK(stack->count() == 1 && stack->undoText() == QStringLiteral("Reference chair"), "one step: %s",
          qPrintable(stack->undoText()));
    stack->undo();
    CHECK(!s.has("/World/Props/chair"), "undone");
    CHECK(s.manager.selectedPaths(s.stage).empty(), "with the selection it made");
    stack->redo();
    CHECK(s.has("/World/Props/chair/Geo"), "and redone");

    // Shift: a payload, beside the first.
    const file_drop::Dropped payload = file_drop::drop(s.manager, s.undo, s.stage, {chair}, onto("/World/Props"), Qt::ShiftModifier);
    const UsdPrim second = s.usd()->GetPrimAtPath(SdfPath("/World/Props/chair1"));
    CHECK(payload.prims.size() == 1 && second && second.HasAuthoredPayloads() && !second.HasAuthoredReferences(),
          "Shift makes it a payload");
    CHECK(s.undo.stack(s.stage)->undoText() == QStringLiteral("Payload chair"), "%s", qPrintable(s.undo.stack(s.stage)->undoText()));

    // A target that refuses changes nothing.
    s.define("/Off");
    s.usd()->GetPrimAtPath(SdfPath("/Off")).SetActive(false);
    const int steps = s.undo.stack(s.stage)->count();
    const file_drop::Dropped refused = file_drop::drop(s.manager, s.undo, s.stage, {chair}, onto("/Off"), {});
    CHECK(refused.prims.empty() && refused.results.size() == 1 && !refused.results[0].ok(), "refused");
    CHECK(s.undo.stack(s.stage)->count() == steps, "and no undo step");
}

USDCC_TEST(file_drop_goes_between_rows_and_to_the_root) {
    Scene s;
    for (const char* path : {"/World/A", "/World/B", "/World/C"}) s.define(path);
    const std::string chair = s.cubeFile("chair.usda");
    const std::string table = s.cubeFile("table.usda");

    // Before row 1: between A and B.
    file_drop::drop(s.manager, s.undo, s.stage, {chair}, onto("/World", 1), {});
    CHECK(s.childNames("/World") == (std::vector<std::string>{"A", "chair", "B", "C"}), "%s", joined(s.childNames("/World")).c_str());
    QUndoStack* stack = s.undo.stack(s.stage);
    CHECK(stack->count() == 1, "the position is in the same step: %d", stack->count());
    stack->undo();
    CHECK(s.childNames("/World") == (std::vector<std::string>{"A", "B", "C"}), "undone: %s", joined(s.childNames("/World")).c_str());
    stack->redo();

    // Two files at the top, in the order they were dragged.
    file_drop::drop(s.manager, s.undo, s.stage, {table, chair}, onto("/World", 0), {});
    CHECK(s.childNames("/World") == (std::vector<std::string>{"table", "chair1", "A", "chair", "B", "C"}), "%s",
          joined(s.childNames("/World")).c_str());
    CHECK(stack->undoText() == QStringLiteral("Drop 2 Files"), "%s", qPrintable(stack->undoText()));

    // The empty space: the root, after what's there.
    const file_drop::Dropped atRoot = file_drop::drop(s.manager, s.undo, s.stage, {chair}, onto("/"), {});
    CHECK(atRoot.prims == std::vector<SdfPath>{SdfPath("/chair")}, "a root prim");
    CHECK(s.childNames("/") == (std::vector<std::string>{"World", "chair"}), "%s", joined(s.childNames("/")).c_str());
}

USDCC_TEST(file_drop_viewport_parent_and_point) {
    Scene s;
    CHECK(file_drop::viewportParent(s.stage) == SdfPath("/World"), "the default prim");
    QString problem;
    CHECK(file_drop::viewportParent(nullptr, &problem).IsEmpty() && !problem.isEmpty(), "no stage, no parent");

    // Without a default prim, or with one nothing can be made in: the root.
    s.usd()->GetPrimAtPath(SdfPath("/World")).SetActive(false);
    CHECK(file_drop::viewportParent(s.stage, &problem) == SdfPath::AbsoluteRootPath() && problem.isEmpty(),
          "an inactive default prim: the root (%s)", qPrintable(problem));
    s.usd()->GetPrimAtPath(SdfPath("/World")).SetActive(true);
    s.usd()->ClearDefaultPrim();
    CHECK(file_drop::viewportParent(s.stage) == SdfPath::AbsoluteRootPath(), "no default prim: the root");

    // A hit is the point.
    const GfRay down(GfVec3d(1.0, 5.0, 2.0), GfVec3d(0.0, -1.0, 0.0));
    CHECK(closeTo(file_drop::dropPoint(GfVec3d(3.0, 4.0, 5.0), down, UsdGeomTokens->y), GfVec3d(3.0, 4.0, 5.0)), "the surface hit");
    // A miss: the ground through the origin, for the stage's up axis.
    CHECK(closeTo(file_drop::dropPoint(std::nullopt, down, UsdGeomTokens->y), GfVec3d(1.0, 0.0, 2.0)), "the ground, Y-up");
    const GfRay slanted(GfVec3d(0.0, 4.0, 0.0), GfVec3d(3.0, -4.0, 0.0));
    CHECK(closeTo(file_drop::dropPoint(std::nullopt, slanted, UsdGeomTokens->y), GfVec3d(3.0, 0.0, 0.0)), "along the ray");
    const GfRay downZ(GfVec3d(1.0, 2.0, 5.0), GfVec3d(0.0, 0.0, -1.0));
    CHECK(closeTo(file_drop::dropPoint(std::nullopt, downZ, UsdGeomTokens->z), GfVec3d(1.0, 2.0, 0.0)), "the ground, Z-up");
    // The horizon, and the sky: the origin.
    const GfRay level(GfVec3d(1.0, 5.0, 2.0), GfVec3d(1.0, 0.0, 0.0));
    CHECK(closeTo(file_drop::dropPoint(std::nullopt, level, UsdGeomTokens->y), GfVec3d(0.0)), "looking at the horizon");
    const GfRay up(GfVec3d(1.0, 5.0, 2.0), GfVec3d(0.0, 1.0, 0.0));
    CHECK(closeTo(file_drop::dropPoint(std::nullopt, up, UsdGeomTokens->y), GfVec3d(0.0)), "looking up");

    s.usd()->SetDefaultPrim(s.usd()->GetPrimAtPath(SdfPath("/World")));
    const file_drop::Target target = file_drop::viewportTarget(s.stage, std::nullopt, down, GfVec3d(0.0, 0.0, 1.0));
    CHECK(target.parent == SdfPath("/World") && target.row == -1, "the viewport's target is the default prim");
    CHECK(target.point && closeTo(*target.point, GfVec3d(1.0, 0.0, 2.0)) && closeTo(target.step, GfVec3d(0.0, 0.0, 1.0)),
          "at the ground under the cursor, stepping along the view's right");
}

USDCC_TEST(file_drop_places_at_the_point) {
    Scene s;
    // The parent is moved: the point is where the prim is in the world, not in the parent.
    UsdGeomXformCommonAPI(s.usd()->GetPrimAtPath(SdfPath("/World"))).SetTranslate(GfVec3d(10.0, 0.0, 0.0));
    const std::string chair = s.cubeFile("chair.usda");

    file_drop::Target target = onto("/World");
    target.point = GfVec3d(1.0, 0.0, 2.0);
    const file_drop::Dropped dropped = file_drop::drop(s.manager, s.undo, s.stage, {chair}, target, {});
    CHECK(dropped.prims.size() == 1, "placed");
    const UsdPrim prim = s.usd()->GetPrimAtPath(SdfPath("/World/chair"));
    CHECK(closeTo(worldPosition(prim), GfVec3d(1.0, 0.0, 2.0)), "on the point: %g %g %g", worldPosition(prim)[0],
          worldPosition(prim)[1], worldPosition(prim)[2]);
    bool resets = false;
    const std::vector<UsdGeomXformOp> ops = UsdGeomXformable(prim).GetOrderedXformOps(&resets);
    CHECK(!ops.empty() && ops.front().GetOpName() == TfToken("xformOp:translate"), "a translate op, first in the order");
    GfVec3d local(0.0);
    CHECK(!ops.empty() && ops.front().Get(&local) && closeTo(local, GfVec3d(-9.0, 0.0, 2.0)), "in the parent's space: %g", local[0]);
    QUndoStack* stack = s.undo.stack(s.stage);
    CHECK(stack->count() == 1, "the position is in the same step");
    stack->undo();
    CHECK(!s.has("/World/chair"), "undone");

    // A file whose own prim is moved keeps that, and the drop's translate goes ahead of it.
    const std::string moved = s.cubeFile("moved.usda", 2.0, "(0, 3, 0)");
    file_drop::drop(s.manager, s.undo, s.stage, {moved}, target, {});
    const UsdPrim offset = s.usd()->GetPrimAtPath(SdfPath("/World/moved"));
    const std::vector<UsdGeomXformOp> both = UsdGeomXformable(offset).GetOrderedXformOps(&resets);
    CHECK(both.size() == 2 && both[0].GetOpName() == TfToken("xformOp:translate:drop") &&
              both[1].GetOpName() == TfToken("xformOp:translate"),
          "its own translate stays: %zu ops", both.size());
    CHECK(closeTo(worldPosition(offset), GfVec3d(1.0, 3.0, 2.0)), "the file's offset from the point: %g", worldPosition(offset)[1]);
}

USDCC_TEST(file_drop_steps_several_files_aside) {
    Scene s;
    const std::string small = s.cubeFile("small.usda", 2.0);
    const std::string big = s.cubeFile("big.usda", 6.0);
    file_drop::Target target = onto("/World");
    target.point = GfVec3d(0.0, 0.0, 5.0);
    target.step = GfVec3d(1.0, 0.0, 0.0);
    const file_drop::Dropped dropped = file_drop::drop(s.manager, s.undo, s.stage, {small, big, small}, target, {});
    CHECK(dropped.prims.size() == 3, "three prims: %zu", dropped.prims.size());
    CHECK(closeTo(worldPosition(s.usd()->GetPrimAtPath(SdfPath("/World/small"))), GfVec3d(0.0, 0.0, 5.0)), "the first on the point");
    CHECK(closeTo(worldPosition(s.usd()->GetPrimAtPath(SdfPath("/World/big"))), GfVec3d(2.0, 0.0, 5.0)),
          "the second stepped by the first's extent");
    CHECK(closeTo(worldPosition(s.usd()->GetPrimAtPath(SdfPath("/World/small1"))), GfVec3d(8.0, 0.0, 5.0)),
          "the third by the second's");
    CHECK(s.undo.stack(s.stage)->count() == 1, "all of it one step");
}

USDCC_TEST(file_drop_takes_what_it_can) {
    Scene s;
    const std::string chair = s.cubeFile("chair.usda");
    const file_drop::Dropped dropped =
        file_drop::drop(s.manager, s.undo, s.stage, {s.path("wood.png"), chair, s.path("notes.xyz")}, onto("/World"), {});
    CHECK(dropped.sources.size() == 3 && dropped.results.size() == 3, "a result for each file");
    CHECK(dropped.results.size() == 3 && !dropped.results[0].ok() && dropped.results[1].ok() && !dropped.results[2].ok(),
          "the readable one went in");
    CHECK(dropped.prims == std::vector<SdfPath>{SdfPath("/World/chair")}, "one prim");
    CHECK(s.undo.stack(s.stage)->undoText() == QStringLiteral("Reference chair"), "%s", qPrintable(s.undo.stack(s.stage)->undoText()));

    // A file that isn't there fails by itself, and the step holds the other.
    const file_drop::Dropped missing = file_drop::drop(s.manager, s.undo, s.stage, {s.path("gone.usda"), chair}, onto("/World"), {});
    CHECK(missing.results.size() == 2 && !missing.results[0].ok() && missing.results[1].ok(), "the missing file is a failed result");
    CHECK(missing.prims == std::vector<SdfPath>{SdfPath("/World/chair1")}, "and the other is in");
}

USDCC_TEST(file_drop_converts_another_format) {
    // Whichever of these this build reads: glTF with Adobe's plugins, FBX with usdcc's own.
    struct Format {
        const char* extension;
        const char* file;
        const char* name;
    };
    for (const Format& format : {Format{"glb", "textured_cube.glb", "textured_cube"}, Format{"fbx", "two_materials.fbx", "two_materials"}}) {
        if (!hasPlugin(format.extension)) continue;
        Scene s;
        const std::string source = formats(format.file);
        const QString name = QString::fromUtf8(format.name);

        const file_drop::Plan plan = file_drop::plan(s.stage, {source}, onto("/World"), {});
        CHECK(plan.ok() && plan.files[0].kind == file_drop::File::Kind::Convert && !plan.files[0].folder.empty(),
              "%s is converted beside the stage", format.file);
        CHECK(plan.note == QStringLiteral("Import \"%1\" → /World").arg(QString::fromUtf8(format.file)), "%s", qPrintable(plan.note));

        const file_drop::Dropped dropped = file_drop::drop(s.manager, s.undo, s.stage, {source}, onto("/World"), {});
        CHECK(dropped.results.size() == 1 && dropped.results[0].ok(), "%s",
              dropped.results.empty() ? "no result" : qPrintable(dropped.results[0].error));
        const SdfPath made = SdfPath("/World").AppendChild(TfToken(format.name));
        CHECK(dropped.prims == std::vector<SdfPath>{made}, "the prim is named after the file");
        const std::string expected = std::string("./imported/") + format.name + "/" + format.name + ".usdc";
        CHECK(!dropped.results.empty() && dropped.results[0].assetPath == expected, "%s",
              dropped.results.empty() ? "" : dropped.results[0].assetPath.c_str());
        const UsdPrim prim = s.usd()->GetPrimAtPath(made);
        CHECK(prim && prim.HasAuthoredReferences() && !prim.GetAllChildren().empty(), "the converted file composes under it");
        QUndoStack* stack = s.undo.stack(s.stage);
        CHECK(stack->count() == 1 && stack->undoText() == QStringLiteral("Import %1").arg(name), "%s", qPrintable(stack->undoText()));
        stack->undo();
        CHECK(!s.usd()->GetPrimAtPath(made), "undone");

        // A stage that isn't saved has no folder to convert into: the file is referenced as it is.
        const StageRefPtr unsaved = s.manager.createStage();
        const file_drop::Plan live = file_drop::plan(unsaved, {source}, onto("/"), Qt::ShiftModifier);
        CHECK(live.ok() && live.files[0].kind == file_drop::File::Kind::Live, "live in an unsaved stage");
        CHECK(live.note == QStringLiteral("Payload live \"%1\" → the root").arg(QString::fromUtf8(format.file)), "%s",
              qPrintable(live.note));
        const file_drop::Dropped referenced = file_drop::drop(s.manager, s.undo, unsaved, {source}, onto("/"), {});
        const UsdPrim root = unsaved->usdStage()->GetPrimAtPath(SdfPath::AbsoluteRootPath().AppendChild(TfToken(format.name)));
        CHECK(referenced.prims.size() == 1 && root && root.HasAuthoredReferences(), "a reference to the file itself");
        CHECK(s.manager.currentStage() == unsaved, "the stage dropped on is the current one");
    }

    // Alembic is referenced, as an import of it is: often big, and animated.
    if (!hasPlugin("abc")) return;
    Scene s;
    const file_drop::Plan alembic = file_drop::plan(s.stage, {formats("animated_cube.abc")}, onto("/World"), {});
    CHECK(alembic.ok() && alembic.files[0].kind == file_drop::File::Kind::Live, "an .abc is referenced live");
    CHECK(alembic.note == QStringLiteral("Reference live \"animated_cube.abc\" → /World"), "%s", qPrintable(alembic.note));
    const file_drop::Dropped dropped = file_drop::drop(s.manager, s.undo, s.stage, {formats("animated_cube.abc")}, onto("/World"), {});
    CHECK(dropped.prims == std::vector<SdfPath>{SdfPath("/World/animated_cube")} && s.has("/World/animated_cube"), "the .abc is in");
}
