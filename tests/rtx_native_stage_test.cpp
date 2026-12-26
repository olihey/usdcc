#include <algorithm>
#include <cmath>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/material.h>
#include <pxr/usd/usdShade/shader.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/cube.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/sphere.h>
#include <pxr/usd/usdLux/sphereLight.h>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>
#include <cstring>
#include <thread>

#include "stage_bridge.h"
#include "usdcc/usd/mdl_catalog.h"
#include "usdcc/usd/undo_manager.h"
#include <QUndoStack>
#include "test_harness.h"

USDCC_TEST(rtx_native_generations_and_progressive_budgets) {
    using namespace usdcc::rtx;
    Schedule schedule;
    auto a = std::make_shared<Snapshot>();
    a->size = QSize(320, 180);
    schedule.replace(a, 100);
    schedule.active = true;
    const auto first = schedule.desired;
    schedule.replace(std::make_shared<Snapshot>(), 20);
    CHECK(!schedule.accepts(first.generation, first.revision), "a replaced scene rejects an old frame");
    auto current = schedule.desired;
    ++schedule.desired.revision;
    CHECK(!schedule.accepts(current.generation, current.revision), "a queued camera move rejects an older view");
    current = schedule.desired;
    CHECK(schedule.accepts(current.generation, current.revision), "current view can publish");
    schedule.visible = false;
    CHECK(!schedule.accepts(current.generation, current.revision), "hidden views suppress publication");
    schedule.visible = true;
    schedule.active = false;
    CHECK(!schedule.accepts(current.generation, current.revision), "Stop suppresses publication");
    schedule.active = true;
    schedule.closed = true;
    CHECK(!schedule.accepts(current.generation, current.revision), "closed panels reject late frames");
    const int expected[] = {1, 2, 4, 8, 16, 32, 64, 100};
    for (int i = 0; i < 8; ++i) CHECK(sampleBudget(i, 100) == expected[i], "progressive budget %d is exact", i);
    CHECK(sampleBudget(0, 1) == 1 && sampleBudget(30, 4096) == 4096,
          "budgets include one sample and saturate without overflow");
}

USDCC_TEST(rtx_native_snapshot_and_edits) {
    using namespace PXR_NS;
    using namespace usdcc::rtx;
    QTemporaryDir folder;
    QFile texture(folder.filePath("texture.asset"));
    CHECK(texture.open(QIODevice::WriteOnly), "create relative asset fixture");
    texture.write("asset");
    texture.close();
    auto source = UsdStage::CreateNew(folder.filePath("source.usda").toStdString());
    source->SetMetadata(TfToken("upAxis"), VtValue(TfToken("Z")));
    source->SetMetadata(TfToken("metersPerUnit"), VtValue(0.01));
    source->DefinePrim(SdfPath("/__usdccRtxNative"), TfToken("Scope"));
    auto cube = UsdGeomCube::Define(source, SdfPath("/Cube"));
    cube.GetPrim().CreateAttribute(TfToken("texture"), SdfValueTypeNames->Asset).Set(SdfAssetPath("texture.asset"));
    source->SetEditTarget(source->GetSessionLayer());
    auto sphere = UsdGeomSphere::Define(source, SdfPath("/UnsavedSphere"));
    sphere.AddTranslateOp().Set(GfVec3d(3, 2, 1));
    auto wrapped = std::make_shared<usdcc::usd::Stage>(source);
    usdcc::usd::RenderCamera camera;
    camera.cameraToWorld.SetTranslate(GfVec3d(1, 2, 10));
    camera.orthographic = true;
    camera.orthoWidth = 8;
    camera.aspect = 2;
    std::string rootBefore, sessionBefore;
    source->GetRootLayer()->ExportToString(&rootBefore);
    source->GetSessionLayer()->ExportToString(&sessionBefore);
    auto snapshot = makeSnapshot(wrapped, camera, QSize(320, 160), Mode::PathTracing);
    auto exported = UsdStage::Open(snapshot->file.toStdString());
    CHECK(snapshot->geometryKnown && snapshot->geometry.contains("/Cube") &&
              snapshot->geometry.contains("/UnsavedSphere"),
          "snapshot records which geometry can receive native highlights");
    CHECK(exported && exported->GetPrimAtPath(SdfPath("/UnsavedSphere")), "snapshot includes unsaved session opinions");
    CHECK(snapshot->camera.startsWith("/__usdccRtxNative_1/"), "private prims avoid collisions");
    UsdGeomCamera exportedCamera(exported->GetPrimAtPath(SdfPath(snapshot->camera.toStdString())));
    TfToken projection;
    exportedCamera.GetProjectionAttr().Get(&projection);
    CHECK(projection == UsdGeomTokens->orthographic, "orthographic projection is preserved");
    float aperture = 0;
    exportedCamera.GetHorizontalApertureAttr().Get(&aperture);
    CHECK(aperture == 80, "orthographic aperture uses tenths of scene units");
    CHECK(!snapshot->light.on && !exportedCamera.GetExposureFStopAttr().HasAuthoredValue() &&
              !exportedCamera.GetExposureTimeAttr().HasAuthoredValue() &&
              !exportedCamera.GetExposureIsoAttr().HasAuthoredValue() &&
              !exportedCamera.GetExposureResponsivityAttr().HasAuthoredValue(),
          "without light matching the private camera leaves ovrtx its own exposure");
    const LightMatch light{.on = true, .multiplier = 2.0};
    auto matched = makeSnapshot(wrapped, camera, QSize(320, 160), Mode::RealTime, light);
    auto matchedStage = UsdStage::Open(matched->file.toStdString());
    UsdGeomCamera matchedCamera(matchedStage->GetPrimAtPath(SdfPath(matched->camera.toStdString())));
    float fStop = 0, time = 0, iso = 0, responsivity = 0, ev = 0;
    matchedCamera.GetExposureFStopAttr().Get(&fStop);
    matchedCamera.GetExposureTimeAttr().Get(&time);
    matchedCamera.GetExposureIsoAttr().Get(&iso);
    matchedCamera.GetExposureResponsivityAttr().Get(&responsivity);
    matchedCamera.GetExposureAttr().Get(&ev);
    CHECK(matched->light.on && matched->light.multiplier == 2.0 && fStop == 1 && time == 1 && iso == 100 &&
              responsivity == 2 && ev == 0 && !matchedCamera.GetExposureAttr().HasAuthoredValue(),
          "light matching gives the private camera unit exposure with the multiplier as responsivity");
    CHECK(matchedCamera.ComputeLinearExposureScale() == 2.0f, "the camera's exposure scale is the multiplier");
    SdfAssetPath asset;
    exported->GetPrimAtPath(SdfPath("/Cube")).GetAttribute(TfToken("texture")).Get(&asset);
    CHECK(asset.GetAssetPath().find(folder.path().toStdString()) != std::string::npos,
          "relative assets remain anchored after export");
    TfToken axis;
    double units = 0;
    exported->GetMetadata(TfToken("upAxis"), &axis);
    exported->GetMetadata(TfToken("metersPerUnit"), &units);
    CHECK(axis == TfToken("Z") && units == .01, "units and up axis survive the snapshot");
    std::string rootAfter, sessionAfter;
    source->GetRootLayer()->ExportToString(&rootAfter);
    source->GetSessionLayer()->ExportToString(&sessionAfter);
    CHECK(rootBefore == rootAfter && sessionBefore == sessionAfter, "render setup changes neither source layer");
    usdcc::usd::StageChanges changes;
    changes.changedInfoOnlyPaths = {SdfPath("/UnsavedSphere.xformOp:translate")};
    auto edits = transformEdits(wrapped, changes);
    CHECK(edits && edits->contains("/UnsavedSphere") && edits->at("/UnsavedSphere")[12] == 3,
          "transform writes carry the current local matrix");
    changes.changedInfoOnlyPaths = {SdfPath("/Cube.visibility")};
    CHECK(!transformEdits(wrapped, changes), "unsupported changes require a full snapshot");
    changes.resyncedPaths = {SdfPath("/Cube")};
    changes.changedInfoOnlyPaths.clear();
    CHECK(!transformEdits(wrapped, changes), "add/remove/rename requires a full replacement");
    source->RemovePrim(SdfPath("/UnsavedSphere"));
    auto next = makeSnapshot(wrapped, camera, QSize(640, 320), Mode::Minimal);
    auto replacement = UsdStage::Open(next->file.toStdString());
    CHECK(!replacement->GetPrimAtPath(SdfPath("/UnsavedSphere")), "a fresh snapshot omits deleted prims");
    usdcc::usd::UndoManager undo;
    CHECK(undo.apply(wrapped, "Create", [&] { return bool(UsdGeomCube::Define(source, SdfPath("/UndoCube"))); }),
          "record an app edit");
    undo.stack(wrapped)->undo();
    auto undone = makeSnapshot(wrapped, camera, QSize(320, 160), Mode::RealTime);
    CHECK(!UsdStage::Open(undone->file.toStdString())->GetPrimAtPath(SdfPath("/UndoCube")), "snapshot reflects undo");
    undo.stack(wrapped)->redo();
    auto redone = makeSnapshot(wrapped, camera, QSize(320, 160), Mode::RealTime);
    CHECK(UsdStage::Open(redone->file.toStdString())->GetPrimAtPath(SdfPath("/UndoCube")), "snapshot reflects redo");
}

// Light matching scales the materials' emission by k
// (docs/in-progress/RTX_LIGHT_INTENSITY.md §2.6): only in the snapshot, values, time samples and
// what feeds them alone, and nothing else.
USDCC_TEST(rtx_native_emission_scaling) {
    using namespace PXR_NS;
    using namespace usdcc::rtx;
    auto source = UsdStage::CreateInMemory();
    source->GetRootLayer()->ImportFromString(R"(#usda 1.0
def Material "A" {
    def Shader "Surface" {
        uniform token info:id = "UsdPreviewSurface"
        color3f inputs:emissiveColor = (0.2, 0.2, 0.2)
        color3f inputs:emissiveColor.timeSamples = { 1: (1, 1, 1) }
        color3f inputs:diffuseColor = (0.5, 0.5, 0.5)
    }
}
def Material "B" {
    def Shader "Surface" {
        uniform token info:id = "UsdPreviewSurface"
        color3f inputs:emissiveColor.connect = </B/Glow.outputs:rgb>
    }
    def Shader "Glow" {
        uniform token info:id = "UsdUVTexture"
        float4 inputs:bias = (0.1, 0.1, 0.1, 0.5)
        float3 outputs:rgb
    }
}
def Material "C" {
    def Shader "Surface" {
        uniform token info:id = "UsdPreviewSurface"
        color3f inputs:diffuseColor.connect = </C/Shared.outputs:rgb>
        color3f inputs:emissiveColor.connect = </C/Shared.outputs:rgb>
    }
    def Shader "Shared" {
        uniform token info:id = "UsdUVTexture"
        float3 outputs:rgb
    }
}
def Material "D" {
    color3f inputs:glow = (0.5, 0.5, 0.5)
    def Shader "Surface" {
        uniform token info:id = "UsdPreviewSurface"
        color3f inputs:emissiveColor.connect = </D.inputs:glow>
    }
}
def Material "E" {
    def Shader "Surface" {
        uniform token info:id = "ND_standard_surface_surfaceshader"
        float inputs:emission = 1
    }
}
)");
    auto wrapped = std::make_shared<usdcc::usd::Stage>(source);
    usdcc::usd::RenderCamera camera;
    const double k = kRtxDefaultExposure;
    CHECK(std::abs(1.0 / k - 1133.8) < 0.5, "k is ovrtx's default exposure, about 1/1134: %f", 1.0 / k);

    const auto read = [](const UsdStageRefPtr& stage, const char* path, UsdTimeCode time = UsdTimeCode::Default()) {
        VtValue value;
        stage->GetAttributeAtPath(SdfPath(path)).Get(&value, time);
        return value;
    };
    const auto close = [](double a, double b) { return std::abs(a - b) <= 1e-6 * std::max(1.0, std::abs(b)); };

    auto plain = makeSnapshot(wrapped, camera, QSize(64, 32), Mode::RealTime);
    auto unmatched = UsdStage::Open(plain->file.toStdString());
    CHECK(plain->emission.scaled.empty() && close(read(unmatched, "/A/Surface.inputs:emissiveColor").Get<GfVec3f>()[0], 0.2),
          "without light matching emission stays");

    auto matched = makeSnapshot(wrapped, camera, QSize(64, 32), Mode::RealTime, LightMatch{.on = true, .multiplier = 1.0});
    auto stage = UsdStage::Open(matched->file.toStdString());
    CHECK(close(read(stage, "/A/Surface.inputs:emissiveColor").Get<GfVec3f>()[0], 0.2 * k), "a value is scaled by k");
    CHECK(close(read(stage, "/A/Surface.inputs:emissiveColor", 1.0).Get<GfVec3f>()[1], k), "and its time samples");
    CHECK(close(read(stage, "/A/Surface.inputs:diffuseColor").Get<GfVec3f>()[0], 0.5), "other inputs stay");
    const GfVec4f scale = read(stage, "/B/Glow.inputs:scale").Get<GfVec4f>();
    const GfVec4f bias = read(stage, "/B/Glow.inputs:bias").Get<GfVec4f>();
    CHECK(close(scale[0], k) && close(scale[3], 1.0), "a texture only emission uses gets its scale: %g %g", scale[0], scale[3]);
    CHECK(close(bias[1], 0.1 * k) && close(bias[3], 0.5), "and its bias, alpha left");
    const auto authored = [](const UsdStageRefPtr& on, const char* path) {
        const UsdAttribute attribute = on->GetAttributeAtPath(SdfPath(path));
        return attribute && attribute.HasAuthoredValue();
    };
    CHECK(!authored(stage, "/C/Shared.inputs:scale"),
          "a texture that feeds the diffuse too is left");
    CHECK(std::find(matched->emission.skipped.begin(), matched->emission.skipped.end(),
                    SdfPath("/C/Shared.outputs:rgb")) != matched->emission.skipped.end(),
          "and reported");
    CHECK(close(read(stage, "/D.inputs:glow").Get<GfVec3f>()[2], 0.5 * k), "a material's interface input is followed");
    CHECK(close(read(stage, "/E/Surface.inputs:emission").Get<float>(), 1.0),
          "MaterialX emission stays: ovrtx gives it in Storm's units");
    CHECK(close(read(source, "/A/Surface.inputs:emissiveColor").Get<GfVec3f>()[0], 0.2) &&
              !authored(source, "/B/Glow.inputs:scale"),
          "the app's stage is untouched");
}

// ovrtx has no setting for MDL search folders, so a snapshot names by file the modules usdcc's
// search folders have, and says which it named by a bare path none has
// (docs/done/MATERIAL_EDITOR.md §3.5, milestone B).
USDCC_TEST(rtx_native_snapshot_names_mdl_modules_by_file) {
    using namespace PXR_NS;
    using namespace usdcc::rtx;
    usdcc::usd::MdlCatalog& catalog = usdcc::usd::MdlCatalog::instance();
    const std::vector<std::string> before = catalog.searchPaths();
    const std::string library = std::string(USDCC_TEST_DATA_DIR) + "/mdl";
    catalog.setSearchPaths({library});
    QTemporaryDir folder;
    QFile beside(folder.filePath("beside.mdl"));
    CHECK(beside.open(QIODevice::WriteOnly), "a module beside the stage is written");
    beside.write("mdl 1.6;\nexport material beside() = material();\n");
    beside.close();
    auto source = UsdStage::CreateNew(folder.filePath("source.usda").toStdString());
    const auto mdlShader = [&source](const char* path, const char* asset, const char* sub) {
        UsdShadeShader shader = UsdShadeShader::Define(source, SdfPath(path));
        shader.SetSourceAsset(SdfAssetPath(asset), TfToken("mdl"));
        shader.SetSourceAssetSubIdentifier(TfToken(sub), TfToken("mdl"));
    };
    UsdShadeMaterial::Define(source, SdfPath("/M"));
    mdlShader("/M/Library", "usdcc_test_base.mdl", "usdcc_surface");
    mdlShader("/M/Package", "library/usdcc_test_shared.mdl", "usdcc_shared_material");
    mdlShader("/M/Beside", "./beside.mdl", "beside");
    mdlShader("/M/Missing", "OmniNotHere.mdl", "OmniNotHere");
    mdlShader("/M/MissingAgain", "OmniNotHere.mdl", "OmniNotHere");
    auto snapshot = makeSnapshot(std::make_shared<usdcc::usd::Stage>(source), usdcc::usd::RenderCamera(), QSize(64, 64),
                                 Mode::RealTime);
    auto exported = UsdStage::Open(snapshot->file.toStdString());
    const auto assetOf = [&exported](const char* path) {
        SdfAssetPath asset;
        UsdShadeShader(exported->GetPrimAtPath(SdfPath(path))).GetSourceAsset(&asset, TfToken("mdl"));
        return asset.GetAssetPath();
    };
    CHECK(assetOf("/M/Library") == library + "/usdcc_test_base.mdl", "a search folder's module by its file: %s",
          assetOf("/M/Library").c_str());
    CHECK(assetOf("/M/Package") == library + "/library/usdcc_test_shared.mdl", "in a package too: %s", assetOf("/M/Package").c_str());
    CHECK(TfStringEndsWith(assetOf("/M/Beside"), "/beside.mdl") && !TfStringStartsWith(assetOf("/M/Beside"), "./"),
          "one beside the stage as flattening anchored it: %s", assetOf("/M/Beside").c_str());
    CHECK(assetOf("/M/Missing") == "OmniNotHere.mdl", "a missing one is left to ovrtx's own library");
    CHECK(snapshot->missingMdl == std::vector<std::string>{"OmniNotHere.mdl"}, "and said once: %d",
          int(snapshot->missingMdl.size()));
    catalog.setSearchPaths(before);
}

USDCC_TEST(rtx_native_mdl_user_path) {
    using usdcc::rtx::mdlUserPathFor;
    const QString separator(QDir::listSeparator());
    const QString path = mdlUserPathFor({"/a/mdl", "/b/mdl"}, "/c/mdl" + separator + "/a/mdl");
    CHECK(path == QDir::toNativeSeparators("/a/mdl") + separator + QDir::toNativeSeparators("/b/mdl") + separator +
                      QDir::toNativeSeparators("/c/mdl"),
          "usdcc's folders, then the variable's, each once: %s", qPrintable(path));
    const QString native = mdlUserPathFor({"/a/mdl"}, QDir::toNativeSeparators("/a/mdl"));
    CHECK(native == QDir::toNativeSeparators("/a/mdl"), "one folder however its separators are written: %s",
          qPrintable(native));
    CHECK(mdlUserPathFor({}, QString()).isEmpty(), "nothing for nothing");
}

// The snapshot is flattened where the stage is edited, and finished (emission, MDL, the
// private prims, the file) on another thread, which the stage's edits meanwhile don't reach.
// Its geometry is the stage's, instance proxies included, and not the prototypes Flatten adds.
USDCC_TEST(rtx_native_snapshot_finishes_on_another_thread) {
    using namespace PXR_NS;
    using namespace usdcc::rtx;
    auto source = UsdStage::CreateInMemory();
    UsdGeomCube::Define(source, SdfPath("/Proto/Box"));
    source->GetPrimAtPath(SdfPath("/Proto")).SetSpecifier(SdfSpecifierClass);
    for (const char* name : {"/World/A", "/World/B"}) {
        UsdPrim instance = source->DefinePrim(SdfPath(name));
        instance.GetReferences().AddInternalReference(SdfPath("/Proto"));
        instance.SetInstanceable(true);
    }
    UsdGeomSphere::Define(source, SdfPath("/World/Ball"));
    auto wrapped = std::make_shared<usdcc::usd::Stage>(source);
    const QStringList expected = selectionGeometry(wrapped, {SdfPath::AbsoluteRootPath()});
    SnapshotSource taken = takeSnapshotSource(wrapped, usdcc::usd::RenderCamera(), QSize(64, 32), Mode::RealTime);
    std::shared_ptr<Snapshot> snapshot;
    std::string error;
    std::thread worker([&] {
        try {
            snapshot = finishSnapshot(std::move(taken));
        } catch (const std::exception& failure) {
            error = failure.what();
        }
    });
    // Edits while it is being finished: on the stage, not in the snapshot.
    for (int i = 0; i < 50; ++i) UsdGeomCube::Define(source, SdfPath("/Later/Cube" + std::to_string(i)));
    worker.join();
    CHECK(snapshot && error.empty(), "the snapshot wasn't made: %s", error.c_str());
    if (!snapshot) return;
    const QStringList geometry(snapshot->geometry.begin(), snapshot->geometry.end());
    CHECK(snapshot->geometryKnown && geometry == expected, "the geometry is the stage's: %s, not %s",
          qPrintable(geometry.join(" ")), qPrintable(expected.join(" ")));
    CHECK(geometry.contains("/World/A/Box") && geometry.contains("/World/B/Box") && geometry.contains("/World/Ball"),
          "instance proxies included: %s", qPrintable(geometry.join(" ")));
    auto exported = UsdStage::Open(snapshot->file.toStdString());
    CHECK(exported && exported->GetPrimAtPath(SdfPath("/World/Ball")) && !exported->GetPrimAtPath(SdfPath("/Later")),
          "the file has the stage as it was when it was taken");
    CHECK(exported && exported->GetPrimAtPath(SdfPath(snapshot->camera.toStdString())) &&
              exported->GetPrimAtPath(SdfPath(snapshot->product.toStdString())),
          "and the private camera and product");
}

// What a reload costs the UI thread: the flatten, now. The rest (writing the file ovrtx
// loads) used to be on it too. Printed, not checked: the numbers depend on the machine.
USDCC_TEST(rtx_native_snapshot_ui_thread_share) {
    using namespace PXR_NS;
    using namespace usdcc::rtx;
    auto source = UsdStage::CreateInMemory();
    VtArray<GfVec3f> points(20000);
    for (size_t i = 0; i < points.size(); ++i) points[i] = GfVec3f(float(i % 63), float(i) / 63.0f, float(i % 7));
    VtArray<int> counts(5000, 4), indices(20000);
    for (size_t i = 0; i < indices.size(); ++i) indices[i] = int(i);
    for (int i = 0; i < 1000; ++i) {
        auto mesh = UsdGeomMesh::Define(source, SdfPath("/World/Mesh" + std::to_string(i)));
        mesh.CreatePointsAttr().Set(points);
        mesh.CreateFaceVertexCountsAttr().Set(counts);
        mesh.CreateFaceVertexIndicesAttr().Set(indices);
        mesh.AddTranslateOp().Set(GfVec3d(i, 0, 0));
    }
    auto wrapped = std::make_shared<usdcc::usd::Stage>(source);
    QElapsedTimer clock;
    clock.start();
    SnapshotSource taken = takeSnapshotSource(wrapped, usdcc::usd::RenderCamera(), QSize(64, 32), Mode::RealTime);
    const qint64 flatten = clock.restart();
    const auto snapshot = finishSnapshot(std::move(taken));
    const qint64 finish = clock.elapsed();
    std::printf("  1000 meshes of 20000 points: %lld ms on the UI thread (flatten), %lld ms on the worker (was all on the UI thread)\n",
                qlonglong(flatten), qlonglong(finish));
    CHECK(snapshot && QFile::exists(snapshot->file) && snapshot->geometry.size() == 1000, "the snapshot has the meshes");
}

// Edits the renderer is given as they are: transforms, and a light's inputs whose value alone
// changed. Anything else is a new snapshot.
USDCC_TEST(rtx_native_live_edits) {
    using namespace PXR_NS;
    using namespace usdcc::rtx;
    auto source = UsdStage::CreateInMemory();
    auto light = UsdLuxSphereLight::Define(source, SdfPath("/Light"));
    light.CreateIntensityAttr().Set(10.0f);
    light.CreateColorAttr().Set(GfVec3f(1, 0.5f, 0.25f));
    auto ball = UsdGeomSphere::Define(source, SdfPath("/Ball"));
    ball.AddTranslateOp().Set(GfVec3d(1, 2, 3));
    ball.CreateRadiusAttr().Set(2.0);
    auto wrapped = std::make_shared<usdcc::usd::Stage>(source);

    usdcc::usd::StageChanges changes;
    const SdfPath intensity("/Light.inputs:intensity"), color("/Light.inputs:color");
    changes.changedInfoOnlyPaths = {intensity, color, SdfPath("/Ball.xformOp:translate")};
    changes.changedValueOnlyPaths = {intensity, color, SdfPath("/Ball.xformOp:translate")};
    auto edits = liveEdits(wrapped, changes);
    CHECK(edits && edits->transforms.contains("/Ball") && edits->transforms.at("/Ball")[12] == 1,
          "a transform is one, as before");
    const auto value = [&](const char* attribute) -> const AttributeValue* {
        if (!edits) return nullptr;
        const auto found = edits->values.find({QStringLiteral("/Light"), QString::fromLatin1(attribute)});
        return found == edits->values.end() ? nullptr : &found->second;
    };
    const AttributeValue* power = value("inputs:intensity");
    float written = 0;
    if (power && power->bytes.size() == sizeof(float)) std::memcpy(&written, power->bytes.data(), sizeof(float));
    CHECK(power && power->kind == AttributeValue::Kind::Float && power->bits == 32 &&
              power->shape == std::vector<int64_t>{1} && written == 10.0f,
          "a light's intensity is written as one float");
    const AttributeValue* tint = value("inputs:color");
    CHECK(tint && tint->bits == 32 && tint->shape == (std::vector<int64_t>{1, 3}) && tint->bytes.size() == 12,
          "its color as three");

    changes.changedValueOnlyPaths = {color};  // the intensity's metadata changed, say
    changes.changedInfoOnlyPaths = {intensity, color};
    CHECK(!liveEdits(wrapped, changes), "anything but the value needs a new snapshot");
    changes.changedInfoOnlyPaths = changes.changedValueOnlyPaths = {SdfPath("/Ball.radius")};
    CHECK(!liveEdits(wrapped, changes), "so does geometry's attribute");
    changes.changedInfoOnlyPaths = changes.changedValueOnlyPaths = {intensity};
    changes.resyncedPaths = {SdfPath("/Ball")};
    CHECK(!liveEdits(wrapped, changes), "and a resync");
}
