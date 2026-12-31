// Importing meshes from other formats (docs/done/MESH_IMPORT.md): the registry's file
// filters, converting test_data/formats/textured_cube.glb and textured_triangle.obj with their
// textures written out, the material options, what happens when the files are there
// already, the units/axis correction, the prim an import makes, that it is one undo
// step, and a copy into the stage with no .usdc. Runs in usdcc_tests.
// Without the glTF or OBJ plugin in this OpenUSD install, those parts are skipped with a
// line saying so, as usd_file_formats_test.cpp does.
#include "test_harness.h"

#include "usdcc/usd/mesh_import.h"
#include "usdcc/usd/mesh_import_actions.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/base/gf/vec3d.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/usd/kind/registry.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/layerOffset.h>
#include <pxr/usd/usd/editContext.h>
#include <pxr/usd/usd/modelAPI.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/references.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/variantSets.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/subset.h>
#include <pxr/usd/usdGeom/xform.h>
#include <pxr/usd/usdGeom/xformable.h>
#include <pxr/usd/usdShade/materialBindingAPI.h>
#include <pxr/usd/usdShade/material.h>

#include <QTemporaryDir>
#include <QUndoStack>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <set>
#include <string>

namespace mesh_import = usdcc::usd::mesh_import;
using usdcc::usd::Stage;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
namespace fs = std::filesystem;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
std::string formats(const std::string& file) { return std::string(USDCC_TEST_DATA_DIR) + "/formats/" + file; }

bool hasPlugin(const std::string& extension) {
    if (SdfFileFormat::FindByExtension(extension)) return true;
    std::printf("  skipped: this OpenUSD install has no file format for .%s\n", extension.c_str());
    return false;
}

// Every asset path the layer's attributes hold by default, as written.
std::set<std::string> assetPaths(const SdfLayerHandle& layer) {
    std::set<std::string> paths;
    layer->Traverse(SdfPath::AbsoluteRootPath(), [&](const SdfPath& path) {
        if (!path.IsPropertyPath()) return;
        SdfAttributeSpecHandle attribute = layer->GetAttributeAtPath(path);
        if (attribute && attribute->HasDefaultValue() && attribute->GetDefaultValue().IsHolding<SdfAssetPath>()) {
            paths.insert(attribute->GetDefaultValue().UncheckedGet<SdfAssetPath>().GetAssetPath());
        }
    });
    return paths;
}

bool hasPrimNamed(const SdfLayerHandle& layer, const std::string& name) {
    bool found = false;
    layer->Traverse(SdfPath::AbsoluteRootPath(), [&](const SdfPath& path) {
        if (path.IsPrimPath() && path.GetName() == name) found = true;
    });
    return found;
}

bool hasPropertyNamed(const SdfLayerHandle& layer, const std::string& name) {
    bool found = false;
    layer->Traverse(SdfPath::AbsoluteRootPath(), [&](const SdfPath& path) {
        if (path.IsPropertyPath() && path.GetName() == name) found = true;
    });
    return found;
}

// Not "near": the Windows headers define that as an empty macro.
bool closeTo(const GfVec3d& a, const GfVec3d& b) { return (a - b).GetLength() < 1e-9; }
}  // namespace

USDCC_TEST(mesh_import_filters_come_from_the_registry) {
    const std::vector<std::string> readable = mesh_import::readableExtensions();
    CHECK(std::find(readable.begin(), readable.end(), "usda") != readable.end(), "usda is readable");
    const std::vector<std::string> imports = mesh_import::importExtensions();
    CHECK(std::find(imports.begin(), imports.end(), "usda") == imports.end(), "USD's own aren't imported");

    CHECK(mesh_import::isUsdFile("/a/b/Chair.USDA"), "USDA is USD, whatever its case");
    CHECK(!mesh_import::isUsdFile("/a/b/Helmet.glb"), "a .glb isn't USD");
    CHECK(!mesh_import::canImport("/a/b/Chair.usd"), "a USD file isn't imported, just referenced");
    CHECK(!mesh_import::canImport("/a/b/notes.txt"), "no plugin reads .txt");

    const QStringList usdOnly = mesh_import::fileFilters(true);
    CHECK(usdOnly.size() == 1 && usdOnly.front().contains("*.usdz"), "the USD filter: %s", qPrintable(usdOnly.join(";;")));
    const QStringList filters = mesh_import::fileFilters();
    CHECK(filters.size() >= 2 && filters[0].contains("*.usda") && filters[1].startsWith("USD Files"),
          "everything first, then USD: %s", qPrintable(filters.join(";;")));
    if (!hasPlugin("gltf")) return;
    CHECK(mesh_import::canImport("/a/b/Helmet.GLB"), "a .glb is imported");
    CHECK(filters[0].contains("*.glb"), "the first filter has .glb");
    CHECK(filters.contains("glTF (*.glb *.gltf)"), "glTF's two extensions share a filter: %s", qPrintable(filters.join(";;")));
}

USDCC_TEST(mesh_import_correction) {
    const TfToken y = UsdGeomTokens->y;
    const TfToken z = UsdGeomTokens->z;
    CHECK(GfIsClose(mesh_import::correction(y, 1.0, y, 1.0), GfMatrix4d(1.0), 1e-12), "nothing to correct");
    CHECK(mesh_import::correctionText(y, 1.0, y, 1.0).isEmpty(), "and nothing to say");

    // glTF (Y-up, metres) into a Z-up, centimetre stage: up stays up, a metre is 100 units.
    const GfMatrix4d m = mesh_import::correction(y, 1.0, z, 0.01);
    CHECK(closeTo(m.Transform(GfVec3d(0, 1, 0)), GfVec3d(0, 0, 100)), "Y-up becomes Z-up, scaled: %s",
          TfStringify(m.Transform(GfVec3d(0, 1, 0))).c_str());
    CHECK(closeTo(m.Transform(GfVec3d(1, 0, 0)), GfVec3d(100, 0, 0)), "X stays X");
    CHECK(closeTo(m.Transform(GfVec3d(0, 0, 1)), GfVec3d(0, -100, 0)), "the front (+Z) faces -Y, as a Z-up stage's front");
    const GfMatrix4d back = mesh_import::correction(z, 0.01, y, 1.0);
    CHECK(closeTo(back.Transform(GfVec3d(0, 0, 100)), GfVec3d(0, 1, 0)), "and back again");
    CHECK(mesh_import::correctionText(y, 1.0, z, 0.01) == QStringLiteral("Y-up, 1 m → Z-up, 1 cm"), "%s",
          qPrintable(mesh_import::correctionText(y, 1.0, z, 0.01)));
    CHECK(mesh_import::correctionText(z, 0.001, z, 0.01) == QStringLiteral("Z-up, 1 mm → Z-up, 1 cm"), "STL's mm");
}

USDCC_TEST(mesh_import_converts_a_glb_with_its_textures) {
    if (!hasPlugin("glb")) return;
    QTemporaryDir temp;
    const std::string folder = temp.filePath("imported/textured_cube").toStdString();
    const mesh_import::Conversion done = mesh_import::convert(formats("textured_cube.glb"), folder, {});
    CHECK(done.ok(), "it converts: %s", qPrintable(done.error));
    if (!done.ok()) return;
    CHECK(done.folder == folder, "into the folder asked for: %s", done.folder.c_str());
    CHECK(done.layerPath == folder + "/textured_cube.usdc" && fs::is_regular_file(done.layerPath), "%s",
          done.layerPath.c_str());
    CHECK(done.textures.size() == 3, "three textures, written out: %zu", done.textures.size());
    for (const std::string& texture : done.textures) {
        CHECK(fs::is_regular_file(texture) && fs::file_size(texture) > 8, "%s is a file", texture.c_str());
    }
    CHECK(done.upAxis == UsdGeomTokens->y && done.metersPerUnit == 1.0, "glTF is Y-up, in metres");
    CHECK(done.warnings.empty(), "no warnings: %s", done.warnings.empty() ? "" : qPrintable(done.warnings.front()));

    // Nothing left beside it: the temporary folder was moved into place.
    int entries = 0;
    for ([[maybe_unused]] const auto& entry : fs::directory_iterator(temp.filePath("imported").toStdString())) ++entries;
    CHECK(entries == 1, "only the one folder in imported/: %d", entries);

    const SdfLayerRefPtr layer = SdfLayer::OpenAsAnonymous(done.layerPath);
    CHECK(layer, "the .usdc opens");
    if (!layer) return;
    const std::set<std::string> paths = assetPaths(layer);
    CHECK(!paths.empty(), "it has asset paths");
    for (const std::string& path : paths) {
        CHECK(path.rfind("./textures/", 0) == 0, "%s is relative, into textures/", path.c_str());
    }
    CHECK(layer->GetDefaultPrim() == TfToken("textured_cube"), "defaultPrim: %s", layer->GetDefaultPrim().GetText());
    CHECK(layer->GetPseudoRoot()->GetInfo(UsdGeomTokens->upAxis) == VtValue(UsdGeomTokens->y), "upAxis written");
    const VtValue provenance = layer->GetCustomLayerData()[mesh_import::kProvenanceKey];
    CHECK(provenance.IsHolding<VtDictionary>(), "where it came from is recorded");
    if (provenance.IsHolding<VtDictionary>()) {
        const VtDictionary& p = provenance.UncheckedGet<VtDictionary>();
        CHECK(p.count("source") && VtDictionaryGet<std::string>(p, "source").find("textured_cube.glb") != std::string::npos, "source");
        CHECK(p.count("sha256") && VtDictionaryGet<std::string>(p, "sha256").size() == 64, "a SHA-256");
        CHECK(p.count("size") && VtDictionaryGet<int64_t>(p, "size") == int64_t(fs::file_size(formats("textured_cube.glb"))), "size");
    }
    CHECK(hasPrimNamed(layer, "UsdPreviewSurface") && hasPrimNamed(layer, "OpenPBR"), "both networks by default");

    // The textures resolve through a reference from another stage.
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    UsdPrim prim = stage->DefinePrim(SdfPath("/Cube"));
    prim.GetReferences().AddReference(done.layerPath);
    int resolved = 0;
    for (const UsdPrim& p : stage->Traverse()) {
        for (const UsdAttribute& attribute : p.GetAttributes()) {
            SdfAssetPath asset;
            if (attribute.Get(&asset) && !asset.GetAssetPath().empty()) {
                CHECK(fs::is_regular_file(asset.GetResolvedPath()), "%s resolves to a file",
                      attribute.GetPath().GetText());
                ++resolved;
            }
        }
    }
    CHECK(resolved >= 3, "textures resolved: %d", resolved);

    // Emission as the file has it: Adobe's 1000 nits divided back to 1, so the OpenPBR
    // network, which Storm draws (it asks for glslfx, then mtlx, and only then the universal
    // outputs:surface), shows the emissive texture as it is, not white.
    int luminances = 0;
    for (const UsdPrim& p : stage->Traverse()) {
        for (const char* name : {"inputs:emissionLuminance", "inputs:emission_luminance"}) {
            const UsdAttribute attribute = p.GetAttribute(TfToken(name));
            float luminance = 0;
            if (attribute && attribute.Get(&luminance)) {
                CHECK(luminance == 1.0f, "%s is 1: %g", attribute.GetPath().GetText(), luminance);
                ++luminances;
            }
        }
        if (UsdShadeMaterial material{p}) {
            const UsdShadeShader storm = material.ComputeSurfaceSource({TfToken("glslfx"), TfToken("mtlx")});
            CHECK(storm && storm.GetPrim().GetName() == "OpenPBR", "Storm's network is OpenPBR: %s",
                  storm ? storm.GetPath().GetText() : "none");
        }
    }
    CHECK(luminances >= 1, "the cube's material is emissive: %d", luminances);
    CHECK(done.emissionScaled == luminances, "and counted: %d of %d", done.emissionScaled, luminances);
    CHECK(VtDictionaryGet<std::string>(provenance.UncheckedGet<VtDictionary>(), "emission") == "file", "recorded");
}

USDCC_TEST(mesh_import_emission) {
    CHECK(mesh_import::hasAdobeEmission("/a/b.GLB") && mesh_import::hasAdobeEmission("/a/b.obj"), "glTF and OBJ");
    CHECK(!mesh_import::hasAdobeEmission("/a/b.fbx") && !mesh_import::hasAdobeEmission("/a/b.usd"),
          "not FBX, whose reader can carry the file's own value, nor USD");

    // Only Adobe's exact 1000 is divided; a file's own value stays.
    const SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    CHECK(layer->ImportFromString(R"(#usda 1.0
def Material "A"
{
    float inputs:emissionLuminance = 1000
}
def Material "B"
{
    float inputs:emissionLuminance = 500
}
def Shader "C"
{
    double inputs:emission_luminance = 1000
}
def Shader "D"
{
    float inputs:emission_luminance.connect = </A.inputs:emissionLuminance>
}
)"),
          "the layer parses");
    CHECK(mesh_import::scaleAdobeEmission(layer) == 2, "two values of 1000");
    const auto value = [&](const char* path) { return layer->GetAttributeAtPath(SdfPath(path))->GetDefaultValue(); };
    CHECK(value("/A.inputs:emissionLuminance") == VtValue(1.0f), "1000 becomes 1");
    CHECK(value("/B.inputs:emissionLuminance") == VtValue(500.0f), "500 stays");
    CHECK(value("/C.inputs:emission_luminance") == VtValue(1.0), "a double too");

    if (!hasPlugin("glb")) return;
    QTemporaryDir temp;
    mesh_import::Options physical;
    physical.emission = mesh_import::Emission::Physical;
    const mesh_import::Conversion kept = mesh_import::convert(formats("textured_cube.glb"), temp.filePath("p").toStdString(), physical);
    CHECK(kept.ok() && kept.emissionScaled == 0, "Physical changes nothing: %s", qPrintable(kept.error));
    const SdfLayerRefPtr converted = SdfLayer::OpenAsAnonymous(kept.layerPath);
    bool thousand = false;
    converted->Traverse(SdfPath::AbsoluteRootPath(), [&](const SdfPath& path) {
        if (path.GetName() != "inputs:emissionLuminance") return;
        thousand = converted->GetAttributeAtPath(path)->GetDefaultValue() == VtValue(1000.0f);
    });
    CHECK(thousand, "the reader's 1000 nits stay");
    CHECK(VtDictionaryGet<std::string>(converted->GetCustomLayerData()[mesh_import::kProvenanceKey].Get<VtDictionary>(),
                                       "emission") == "physical",
          "recorded");
    mesh_import::Emission parsed = mesh_import::Emission::AsFile;
    CHECK(mesh_import::parseEmission("physical", &parsed) && parsed == mesh_import::Emission::Physical &&
              !mesh_import::parseEmission("nits", &parsed),
          "the keys");
}

USDCC_TEST(mesh_import_material_options) {
    if (!hasPlugin("glb")) return;
    QTemporaryDir temp;
    mesh_import::Options preview;
    preview.materials = mesh_import::Materials::PreviewSurface;
    const mesh_import::Conversion a = mesh_import::convert(formats("textured_cube.glb"), temp.filePath("a").toStdString(), preview);
    CHECK(a.ok(), "%s", qPrintable(a.error));
    mesh_import::Options mtlx;
    mtlx.materials = mesh_import::Materials::MaterialX;
    const mesh_import::Conversion b = mesh_import::convert(formats("textured_cube.glb"), temp.filePath("b").toStdString(), mtlx);
    CHECK(b.ok(), "%s", qPrintable(b.error));
    if (!a.ok() || !b.ok()) return;

    const SdfLayerRefPtr onlyPreview = SdfLayer::OpenAsAnonymous(a.layerPath);
    CHECK(hasPrimNamed(onlyPreview, "UsdPreviewSurface") && !hasPrimNamed(onlyPreview, "OpenPBR"), "preview only");
    CHECK(hasPropertyNamed(onlyPreview, "outputs:surface") && !hasPropertyNamed(onlyPreview, "outputs:mtlx:surface"),
          "and only its output");
    const SdfLayerRefPtr onlyMtlx = SdfLayer::OpenAsAnonymous(b.layerPath);
    CHECK(!hasPrimNamed(onlyMtlx, "UsdPreviewSurface") && hasPrimNamed(onlyMtlx, "OpenPBR"), "MaterialX only");
    CHECK(!hasPropertyNamed(onlyMtlx, "outputs:surface") && hasPropertyNamed(onlyMtlx, "outputs:mtlx:surface"),
          "and only its output");

    // The material still works for its kind of renderer.
    const UsdStageRefPtr stage = UsdStage::Open(a.layerPath);
    int surfaces = 0;
    for (const UsdPrim& prim : stage->Traverse()) {
        if (UsdShadeMaterial material{prim}) surfaces += material.ComputeSurfaceSource() ? 1 : 0;
    }
    CHECK(surfaces == 1, "the preview material still has its surface: %d", surfaces);
}

USDCC_TEST(mesh_import_when_the_files_are_there) {
    if (!hasPlugin("glb")) return;
    QTemporaryDir temp;
    const std::string folder = temp.filePath("cube").toStdString();
    const mesh_import::Conversion first = mesh_import::convert(formats("textured_cube.glb"), folder, {});
    CHECK(first.ok(), "%s", qPrintable(first.error));

    const mesh_import::Conversion both = mesh_import::convert(formats("textured_cube.glb"), folder, {});
    CHECK(both.ok() && both.folder == folder + "1", "Keep Both writes beside it: %s", both.folder.c_str());

    mesh_import::Options fail;
    fail.existing = mesh_import::Existing::Fail;
    const mesh_import::Conversion refused = mesh_import::convert(formats("textured_cube.glb"), folder, fail);
    CHECK(!refused.ok(), "Fail refuses");

    // Replace: a file only the old copy had is gone afterwards.
    std::FILE* stray = std::fopen((folder + "/old.txt").c_str(), "w");
    if (stray) std::fclose(stray);
    mesh_import::Options replace;
    replace.existing = mesh_import::Existing::Replace;
    const mesh_import::Conversion replaced = mesh_import::convert(formats("textured_cube.glb"), folder, replace);
    CHECK(replaced.ok() && replaced.folder == folder, "Replace writes over it: %s", qPrintable(replaced.error));
    CHECK(!fs::exists(folder + "/old.txt") && fs::exists(folder + "/textured_cube.usdc"), "with the new files only");

    const mesh_import::Conversion missing = mesh_import::convert(formats("no_such_file.glb"), temp.filePath("x").toStdString(), {});
    CHECK(!missing.ok() && !fs::exists(temp.filePath("x").toStdString()), "a missing file writes nothing");
    const mesh_import::Conversion noFolder = mesh_import::convert(formats("textured_cube.glb"), "", {});
    CHECK(!noFolder.ok(), "no folder, no conversion");
}

USDCC_TEST(mesh_import_converts_an_obj_with_its_mtl) {
    if (!hasPlugin("obj")) return;
    QTemporaryDir temp;
    const mesh_import::Conversion done =
        mesh_import::convert(formats("textured_triangle.obj"), temp.filePath("tri").toStdString(), {});
    CHECK(done.ok(), "%s", qPrintable(done.error));
    if (!done.ok()) return;
    CHECK(done.textures.size() == 1 && fs::path(done.textures.front()).filename() == "checker.png",
          "the .mtl's texture, by its own name: %s", done.textures.empty() ? "none" : done.textures.front().c_str());
    CHECK(done.upAxis == UsdGeomTokens->y && done.metersPerUnit == 1.0, "OBJ's convention: Y-up, metres");
}

USDCC_TEST(mesh_import_places_it_on_a_stage) {
    // Asset paths, relative to a saved layer.
    QTemporaryDir temp;
    const std::string shot = temp.filePath("shot.usda").toStdString();
    const SdfLayerRefPtr root = SdfLayer::CreateNew(shot);
    CHECK(mesh_import::assetPathFor(root, temp.filePath("imported/cube/cube.usdc").toStdString()) ==
              "./imported/cube/cube.usdc",
          "relative to the layer: %s", mesh_import::assetPathFor(root, temp.filePath("imported/cube/cube.usdc").toStdString()).c_str());
    // On Windows a path with no drive gets the current one (C:/a/b/c.usdc).
    const std::string absolute = fs::absolute("/a/b/c.usdc").generic_string();
    CHECK(mesh_import::assetPathFor(SdfLayer::CreateAnonymous(), "/a/b/c.usdc") == absolute, "absolute for anonymous: %s",
          mesh_import::assetPathFor(SdfLayer::CreateAnonymous(), "/a/b/c.usdc").c_str());
    CHECK(mesh_import::defaultFolder(root, "/x/My Helmet.glb") == temp.filePath("imported/My_Helmet").toStdString(),
          "the default folder: %s", mesh_import::defaultFolder(root, "/x/My Helmet.glb").c_str());
    CHECK(mesh_import::defaultFolder(SdfLayer::CreateAnonymous(), "/x/a.glb").empty(), "none beside an anonymous layer");

    // The prim: named after the file, unique, a component with the reference and the correction first.
    const UsdStageRefPtr stage = UsdStage::Open(root);
    UsdGeomSetStageUpAxis(stage, UsdGeomTokens->z);
    UsdGeomSetStageMetersPerUnit(stage, 0.01);
    stage->DefinePrim(SdfPath("/World/Helmet"));
    const TfToken name = mesh_import::primName(stage, SdfPath("/World"), "/x/Helmet.glb");
    CHECK(name == TfToken("Helmet1"), "a unique name: %s", name.GetText());
    CHECK(mesh_import::primName(stage, SdfPath("/World"), "/x/2 chairs.obj") == TfToken("_2_chairs"), "a valid one");

    const GfMatrix4d m = mesh_import::correction(UsdGeomTokens->y, 1.0, UsdGeomTokens->z, 0.01);
    const SdfPath path = mesh_import::author(stage, SdfPath("/World"), name, "./imported/cube/cube.usdc", false, m);
    CHECK(path == SdfPath("/World/Helmet1"), "made: %s", path.GetText());
    const UsdPrim prim = stage->GetPrimAtPath(path);
    TfToken kind;
    UsdModelAPI(prim).GetKind(&kind);
    CHECK(kind == KindTokens->component, "a component: %s", kind.GetText());
    const SdfReferenceListOp references = root->GetPrimAtPath(path)->GetInfo(SdfFieldKeys->References).Get<SdfReferenceListOp>();
    CHECK(references.GetPrependedItems().size() == 1 &&
              references.GetPrependedItems().front().GetAssetPath() == "./imported/cube/cube.usdc",
          "one reference to the file");
    bool resets = false;
    const std::vector<UsdGeomXformOp> ops = UsdGeomXformable(prim).GetOrderedXformOps(&resets);
    CHECK(ops.size() == 1 && ops.front().GetName() == TfToken(mesh_import::kCorrectionOp), "the correction op");

    const SdfPath payload = mesh_import::author(stage, SdfPath("/World"), TfToken("Heavy"), "./h.usdc", true, GfMatrix4d(1.0));
    const UsdPrim heavy = stage->GetPrimAtPath(payload);
    CHECK(heavy && heavy.HasAuthoredPayloads(), "a payload when asked");
    CHECK(UsdGeomXformable(heavy).GetOrderedXformOps(&resets).empty(), "no op when nothing needs correcting");
}

USDCC_TEST(mesh_import_is_one_undo_step) {
    if (!hasPlugin("glb")) return;
    QTemporaryDir temp;
    const std::string shot = temp.filePath("shot.usda").toStdString();
    const SdfLayerRefPtr root = SdfLayer::CreateNew(shot);
    const StageRefPtr stage = std::make_shared<Stage>(UsdStage::Open(root));
    const UsdStageRefPtr& usd = stage->usdStage();
    usd->DefinePrim(SdfPath("/World"), TfToken("Xform"));
    usd->SetDefaultPrim(usd->GetPrimAtPath(SdfPath("/World")));
    UndoManager undo;

    // Nothing selected: the default prim.
    const mesh_import::Target target = mesh_import::importTarget(stage, {});
    CHECK(target.parent == SdfPath("/World") && target.problem.isEmpty(), "into the default prim: %s",
          target.parent.GetText());
    CHECK(mesh_import::importTarget(stage, {SdfPath("/World")}).parent == SdfPath("/World"), "or the one selected");

    const mesh_import::Imported imported =
        mesh_import::importAsset(undo, stage, formats("textured_cube.glb"), target.parent, mesh_import::Options{});
    CHECK(imported.ok(), "%s", qPrintable(imported.error));
    CHECK(imported.prim == SdfPath("/World/textured_cube"), "%s", imported.prim.GetText());
    CHECK(imported.assetPath == "./imported/textured_cube/textured_cube.usdc", "%s", imported.assetPath.c_str());
    CHECK(imported.correction == QStringLiteral("Y-up, 1 m → Y-up, 1 cm"),
          "a stage that says nothing is Y-up in centimetres, as USD has it: %s", qPrintable(imported.correction));
    CHECK(usd->GetPrimAtPath(SdfPath("/World/textured_cube/TestCube/CubeMesh")), "the mesh composes");
    QUndoStack* stack = undo.stack(stage);
    CHECK(stack->count() == 1 && stack->undoText() == "Import textured_cube", "one step: %s", qPrintable(stack->undoText()));
    stack->undo();
    CHECK(!usd->GetPrimAtPath(SdfPath("/World/textured_cube")), "undone");
    CHECK(fs::exists(imported.conversion.layerPath), "the files stay");
    stack->redo();
    CHECK(usd->GetPrimAtPath(SdfPath("/World/textured_cube/TestCube/CubeMesh")), "and redone");

    // A USD file is referenced, whatever the mode.
    const mesh_import::Imported usdFile =
        mesh_import::importAsset(undo, stage, imported.conversion.layerPath, SdfPath("/World"), mesh_import::Options{});
    CHECK(usdFile.ok() && usdFile.conversion.layerPath.empty(), "a USD file isn't converted: %s", qPrintable(usdFile.error));
    CHECK(usdFile.prim == SdfPath("/World/textured_cube1"), "beside the first: %s", usdFile.prim.GetText());

    // Where it can't go.
    usd->GetPrimAtPath(SdfPath("/World")).SetActive(false);
    const mesh_import::Imported refused =
        mesh_import::importAsset(undo, stage, formats("textured_cube.glb"), SdfPath("/World"), mesh_import::Options{});
    CHECK(!refused.ok(), "not into an inactive prim");
}

// Mode::Copy (§3): the file's meshes and materials are in the stage's own layer, and only
// its textures are files.
USDCC_TEST(mesh_import_copies_into_the_stage) {
    if (!hasPlugin("glb")) return;
    QTemporaryDir temp;
    const SdfLayerRefPtr root = SdfLayer::CreateNew(temp.filePath("shot.usda").toStdString());
    const StageRefPtr stage = std::make_shared<Stage>(UsdStage::Open(root));
    const UsdStageRefPtr& usd = stage->usdStage();
    UsdGeomSetStageUpAxis(usd, UsdGeomTokens->z);
    UsdGeomSetStageMetersPerUnit(usd, 0.01);
    usd->DefinePrim(SdfPath("/World"), TfToken("Xform"));
    UndoManager undo;
    mesh_import::Options copy;
    copy.mode = mesh_import::Mode::Copy;

    const mesh_import::Imported imported = mesh_import::importAsset(undo, stage, formats("textured_cube.glb"), SdfPath("/World"), copy);
    CHECK(imported.ok(), "%s", qPrintable(imported.error));
    if (!imported.ok()) return;
    CHECK(imported.prim == SdfPath("/World/textured_cube"), "%s", imported.prim.GetText());
    CHECK(imported.assetPath.empty() && imported.conversion.layerPath.empty() && imported.conversion.layer,
          "no file to reference: the layer is in memory");
    const std::string folder = temp.filePath("imported/textured_cube").toStdString();
    CHECK(imported.conversion.folder == folder && imported.conversion.textures.size() == 3, "its textures beside the stage: %s, %zu",
          imported.conversion.folder.c_str(), imported.conversion.textures.size());
    int entries = 0;
    for ([[maybe_unused]] const auto& entry : fs::directory_iterator(folder)) ++entries;
    CHECK(entries == 1 && fs::is_directory(folder + "/textures"), "textures/ and nothing else, so no .usdc: %d", entries);
    entries = 0;
    for ([[maybe_unused]] const auto& entry : fs::directory_iterator(temp.filePath("imported").toStdString())) ++entries;
    CHECK(entries == 1, "and no temporary folder left: %d", entries);

    // The prim is the stage's own: a component with no arc, the correction first, its mesh
    // a spec of the root layer.
    const UsdPrim prim = usd->GetPrimAtPath(imported.prim);
    TfToken kind;
    UsdModelAPI(prim).GetKind(&kind);
    CHECK(prim.IsA<UsdGeomXformable>() && kind == KindTokens->component, "a component: %s", kind.GetText());
    CHECK(!prim.HasAuthoredReferences() && !prim.HasAuthoredPayloads(), "with no reference");
    bool resets = false;
    const std::vector<UsdGeomXformOp> ops = UsdGeomXformable(prim).GetOrderedXformOps(&resets);
    CHECK(!ops.empty() && ops.front().GetName() == TfToken(mesh_import::kCorrectionOp), "the correction first");
    CHECK(imported.correction == QStringLiteral("Y-up, 1 m → Z-up, 1 cm"), "%s", qPrintable(imported.correction));
    const SdfPath meshPath("/World/textured_cube/TestCube/CubeMesh");
    CHECK(root->GetPrimAtPath(meshPath) && root->GetAttributeAtPath(meshPath.AppendProperty(UsdGeomTokens->points)),
          "the mesh and its points are in the stage's layer");

    // Its textures are named from the stage's layer, and are files.
    int textures = 0;
    for (const std::string& path : assetPaths(root)) {
        CHECK(path.rfind("./imported/textured_cube/textures/", 0) == 0, "%s is relative to the stage", path.c_str());
        ++textures;
    }
    CHECK(textures == 3, "three of them: %d", textures);
    for (const UsdPrim& p : usd->Traverse()) {
        for (const UsdAttribute& attribute : p.GetAttributes()) {
            SdfAssetPath asset;
            if (attribute.Get(&asset) && !asset.GetAssetPath().empty()) {
                CHECK(fs::is_regular_file(asset.GetResolvedPath()), "%s resolves to a file", attribute.GetPath().GetText());
            }
        }
    }
    // Paths inside the copy follow it: the mesh is bound to the copy's material.
    const UsdShadeMaterial bound = UsdShadeMaterialBindingAPI(usd->GetPrimAtPath(meshPath)).ComputeBoundMaterial();
    CHECK(bound && bound.GetPath().HasPrefix(imported.prim), "bound to a material of the copy: %s",
          bound ? bound.GetPath().GetText() : "none");
    CHECK(bound && bound.ComputeSurfaceSource(), "whose network came along");
    CHECK(mesh_import::summary(formats("textured_cube.glb"), imported).contains("copied into the stage, 3 textures"), "%s",
          qPrintable(mesh_import::summary(formats("textured_cube.glb"), imported)));

    // One undo step, which leaves the textures.
    QUndoStack* stack = undo.stack(stage);
    CHECK(stack->count() == 1 && stack->undoText() == "Import textured_cube", "one step: %s", qPrintable(stack->undoText()));
    stack->undo();
    CHECK(!usd->GetPrimAtPath(imported.prim) && !root->GetPrimAtPath(meshPath), "undone");
    CHECK(fs::is_regular_file(imported.conversion.textures.front()), "the textures stay");
    stack->redo();
    CHECK(usd->GetPrimAtPath(meshPath), "and redone");

    // Again: Keep Both gives the second its own textures; Replace writes over the first's
    // and leaves what else is in the folder.
    const mesh_import::Imported second = mesh_import::importAsset(undo, stage, formats("textured_cube.glb"), SdfPath("/World"), copy);
    CHECK(second.ok() && second.prim == SdfPath("/World/textured_cube1") && second.conversion.folder == folder + "1",
          "a second copy beside the first: %s, %s", second.prim.GetText(), second.conversion.folder.c_str());
    std::FILE* other = std::fopen((folder + "/notes.txt").c_str(), "w");
    if (other) std::fclose(other);
    std::FILE* stray = std::fopen((folder + "/textures/old.png").c_str(), "w");
    if (stray) std::fclose(stray);
    copy.existing = mesh_import::Existing::Replace;
    const mesh_import::Conversion replaced = mesh_import::convert(formats("textured_cube.glb"), folder, copy);
    CHECK(replaced.ok() && replaced.folder == folder, "Replace: %s", qPrintable(replaced.error));
    CHECK(!fs::exists(folder + "/textures/old.png") && fs::exists(folder + "/notes.txt"),
          "only textures/ is replaced, not the folder");
    copy.existing = mesh_import::Existing::Fail;
    CHECK(!mesh_import::convert(formats("textured_cube.glb"), folder, copy).ok(), "Fail refuses");
}

// A stage never saved has no folder: a copy of a file without textures needs none, one with
// textures does, and names them by absolute paths.
USDCC_TEST(mesh_import_copies_into_an_unsaved_stage) {
    if (!hasPlugin("glb") || !hasPlugin("ply")) return;
    const StageRefPtr stage = std::make_shared<Stage>(UsdStage::CreateInMemory());
    const UsdStageRefPtr& usd = stage->usdStage();
    usd->DefinePrim(SdfPath("/World"), TfToken("Xform"));
    UndoManager undo;
    mesh_import::Options copy;
    copy.mode = mesh_import::Mode::Copy;

    const mesh_import::Imported triangle = mesh_import::importAsset(undo, stage, formats("triangle.ply"), SdfPath("/World"), copy);
    CHECK(triangle.ok() && triangle.conversion.folder.empty() && triangle.conversion.textures.empty(),
          "a PLY has no textures, so nothing is written: %s", qPrintable(triangle.error));
    int meshes = 0;
    for (const UsdPrim& p : UsdPrimRange(usd->GetPrimAtPath(triangle.prim))) meshes += p.GetTypeName() == "Mesh" ? 1 : 0;
    CHECK(meshes == 1 && !usd->GetPrimAtPath(triangle.prim).HasAuthoredReferences(), "its mesh is in the stage: %d", meshes);
    CHECK(mesh_import::summary(formats("triangle.ply"), triangle).contains("copied into the stage"), "%s",
          qPrintable(mesh_import::summary(formats("triangle.ply"), triangle)));

    // What the dialog asks before it closes, and the conversion finds out anyway.
    CHECK(mesh_import::hasTexturesToWrite(formats("textured_cube.glb")) && !mesh_import::hasTexturesToWrite(formats("triangle.ply")) &&
              !mesh_import::hasTexturesToWrite(formats("no_such_file.glb")) && !mesh_import::hasTexturesToWrite(formats("../cube_and_sphere.usda")),
          "the cube has textures to write; the PLY, a missing file and a USD file don't");
    const mesh_import::Imported refused = mesh_import::importAsset(undo, stage, formats("textured_cube.glb"), SdfPath("/World"), copy);
    CHECK(!refused.ok() && refused.error.contains("folder"), "textures need a folder: %s", qPrintable(refused.error));
    CHECK(!usd->GetPrimAtPath(SdfPath("/World/textured_cube")), "and nothing is made without one");

    QTemporaryDir temp;
    copy.folder = temp.filePath("cube").toStdString();
    const mesh_import::Imported cube = mesh_import::importAsset(undo, stage, formats("textured_cube.glb"), SdfPath("/World"), copy);
    CHECK(cube.ok() && cube.conversion.textures.size() == 3, "with one, it copies: %s", qPrintable(cube.error));
    const std::set<std::string> paths = assetPaths(usd->GetRootLayer());
    CHECK(paths.size() == 3, "three textures: %zu", paths.size());
    for (const std::string& path : paths) {
        CHECK(fs::path(path).is_absolute() && fs::is_regular_file(path), "%s is absolute, and a file", path.c_str());
    }
}

// A glTF's times are seconds, one time code each. Copied into a stage at another frame rate, or
// into a sublayer with an offset, the animation is where a reference to the same file has it.
USDCC_TEST(mesh_import_copy_keeps_the_speed) {
    const SdfLayerRefPtr file = SdfLayer::CreateAnonymous(".usda");
    file->SetTimeCodesPerSecond(1.0);
    file->SetDefaultPrim(TfToken("Fish"));
    const UsdStageRefPtr source = UsdStage::Open(file);
    const UsdGeomXformOp move = UsdGeomXform::Define(source, SdfPath("/Fish/Body")).AddTranslateOp();
    move.Set(GfVec3d(0, 0, 0), 0.0);
    move.Set(GfVec3d(3, 0, 0), 0.5);
    move.Set(GfVec3d(0, 7, 0), 10.0);

    const UsdStageRefPtr usd = UsdStage::CreateInMemory();
    usd->SetTimeCodesPerSecond(24.0);
    usd->DefinePrim(SdfPath("/World"), TfToken("Xform"));
    const SdfLayerRefPtr sublayer = SdfLayer::CreateAnonymous(".usda");
    sublayer->SetTimeCodesPerSecond(24.0);
    usd->GetRootLayer()->InsertSubLayerPath(sublayer->GetIdentifier());
    usd->GetRootLayer()->SetSubLayerOffset(SdfLayerOffset(5.0, 2.0), 0);

    const SdfPath world("/World");
    const auto body = [&](const SdfPath& prim) {
        return UsdGeomXformable(usd->GetPrimAtPath(prim.AppendChild(TfToken("Body"))));
    };
    const auto matches = [&](const SdfPath& copied, const SdfPath& referenced, const char* where) {
        CHECK(body(copied) && body(referenced), "both are there: %s", where);
        if (!body(copied) || !body(referenced)) return;
        for (double time : {0.0, 5.0, 6.0, 12.0, 17.0, 29.0, 120.0, 240.0, 485.0}) {
            const GfVec3d is = body(copied).ComputeLocalToWorldTransform(time).ExtractTranslation();
            const GfVec3d wanted = body(referenced).ComputeLocalToWorldTransform(time).ExtractTranslation();
            CHECK(closeTo(is, wanted), "%s, frame %g: %s, not %s", where, time, TfStringify(is).c_str(),
                  TfStringify(wanted).c_str());
        }
    };
    const SdfPath copied = mesh_import::authorCopy(usd, world, TfToken("Copied"), file, {}, GfMatrix4d(1.0));
    const SdfPath referenced =
        mesh_import::author(usd, world, TfToken("Referenced"), file->GetIdentifier(), false, GfMatrix4d(1.0));
    matches(copied, referenced, "in the root layer");
    std::vector<double> times;
    body(copied).GetTimeSamples(&times);
    CHECK(times == std::vector<double>({0.0, 12.0, 240.0}), "ten seconds are 240 frames: %zu keys to %g", times.size(),
          times.empty() ? 0.0 : times.back());

    const UsdEditContext context(usd, usd->GetEditTargetForLocalLayer(sublayer));
    const SdfPath copiedBelow = mesh_import::authorCopy(usd, world, TfToken("CopiedBelow"), file, {}, GfMatrix4d(1.0));
    CHECK(sublayer->GetPrimAtPath(copiedBelow), "it is in the sublayer");
    matches(copiedBelow, referenced, "in a sublayer with an offset");
}

// A stage with no range of its own gets the frames the file plays on, as part of the import's
// step, wherever the prim itself goes.
USDCC_TEST(mesh_import_gives_the_stage_a_range) {
    const auto fileWith = [](double first, double last) {
        const SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
        layer->SetTimeCodesPerSecond(1.0);
        layer->SetDefaultPrim(TfToken("Fish"));
        const UsdStageRefPtr source = UsdStage::Open(layer);
        const UsdGeomXformOp move = UsdGeomXform::Define(source, SdfPath("/Fish")).AddTranslateOp();
        move.Set(GfVec3d(0, 0, 0), first);
        move.Set(GfVec3d(1, 0, 0), last);
        return layer;
    };
    const auto copyOf = [](const SdfLayerRefPtr& layer) {
        mesh_import::Conversion conversion;
        conversion.layer = layer;
        conversion.upAxis = UsdGeomTokens->y;
        conversion.frames = mesh_import::animatedRange(layer);
        conversion.timeCodesPerSecond = layer->GetTimeCodesPerSecond();
        return conversion;
    };
    const auto newStage = []() {
        const StageRefPtr stage = std::make_shared<Stage>(UsdStage::CreateInMemory());
        stage->usdStage()->DefinePrim(SdfPath("/World"), TfToken("Xform"));
        return stage;
    };
    const auto plays = [](const StageRefPtr& stage, double start, double end) {
        const UsdStageRefPtr& usd = stage->usdStage();
        return usd->HasAuthoredTimeCodeRange() && usd->GetStartTimeCode() == start && usd->GetEndTimeCode() == end;
    };
    const SdfPath world("/World");
    mesh_import::Options copy;
    copy.mode = mesh_import::Mode::Copy;

    // The float a glTF has for 3.0333 seconds is frame 72.8: the range ends on the frame after.
    const mesh_import::Conversion ten = copyOf(fileWith(0.0, 10.0));
    const mesh_import::Conversion three = copyOf(fileWith(0.0, 3.0333333015441895));
    CHECK(ten.frames && ten.frames->end == 10.0, "ten seconds in the file");
    {
        const StageRefPtr stage = newStage();
        UndoManager undo;
        const mesh_import::Imported imported = mesh_import::place(undo, stage, "fish.glb", world, copy, &ten);
        CHECK(imported.ok() && plays(stage, 0, 240), "ten seconds are 240 frames: %s", qPrintable(imported.error));
        CHECK(mesh_import::summary("fish.glb", imported).contains("frames 0 to 240"), "%s",
              qPrintable(mesh_import::summary("fish.glb", imported)));
        QUndoStack* stack = undo.stack(stage);
        CHECK(stack->count() == 1, "one step: %d", stack->count());
        stack->undo();
        CHECK(!stage->usdStage()->HasAuthoredTimeCodeRange() && !stage->usdStage()->GetPrimAtPath(imported.prim), "undone");
        stack->redo();
        CHECK(plays(stage, 0, 240), "and redone");
        // The stage has a range now, and a second import leaves it.
        mesh_import::place(undo, stage, "fish.glb", world, copy, &three);
        CHECK(plays(stage, 0, 240), "a range that is there stays");
    }
    {
        const StageRefPtr stage = newStage();
        stage->usdStage()->GetRootLayer()->SetStartTimeCode(7);
        UndoManager undo;
        const mesh_import::Imported imported = mesh_import::place(undo, stage, "fish.glb", world, copy, &ten);
        CHECK(imported.ok() && !imported.stageRange && !stage->usdStage()->GetRootLayer()->HasEndTimeCode(),
              "a stage that says where it starts is left alone");
    }
    {
        const StageRefPtr stage = newStage();
        UndoManager undo;
        const mesh_import::Conversion still = copyOf(fileWith(4.0, 4.0));
        const mesh_import::Imported imported = mesh_import::place(undo, stage, "fish.glb", world, copy, &still);
        CHECK(imported.ok() && !stage->usdStage()->HasAuthoredTimeCodeRange(), "a file that doesn't move sets none");
    }
    {
        const StageRefPtr stage = newStage();
        UndoManager undo;
        const mesh_import::Conversion late = copyOf(fileWith(2.0, 5.0));
        const std::vector<mesh_import::Imported> all =
            mesh_import::placeAll(undo, stage, {"a.glb", "b.glb"}, world, copy, {&late, &three});
        CHECK(all.size() == 2 && plays(stage, 0, 120), "several files: the range that holds them all, 0 to %g",
              stage->usdStage()->GetEndTimeCode());
        CHECK(all[1].stageRange && all[1].stageRange->end == 120, "and each says so");
        CHECK(undo.stack(stage)->count() == 1, "in one step");
    }
    {
        // Into a sublayer at an offset: the range goes to the root layer, and both undo as one. A
        // reference there moves with the sublayer, and so does the range.
        QTemporaryDir temp;
        const std::string file = temp.filePath("fish.usda").toStdString();
        fileWith(0.0, 10.0)->Export(file);
        const StageRefPtr stage = newStage();
        const UsdStageRefPtr& usd = stage->usdStage();
        const SdfLayerRefPtr sublayer = SdfLayer::CreateAnonymous(".usda");
        sublayer->SetTimeCodesPerSecond(24.0);
        usd->GetRootLayer()->SetTimeCodesPerSecond(24.0);
        usd->GetRootLayer()->InsertSubLayerPath(sublayer->GetIdentifier());
        usd->GetRootLayer()->SetSubLayerOffset(SdfLayerOffset(5.0), 0);
        const UsdEditContext context(usd, usd->GetEditTargetForLocalLayer(sublayer));
        UndoManager undo;
        const mesh_import::Imported imported = mesh_import::place(undo, stage, file, world, {}, nullptr);
        CHECK(imported.ok() && sublayer->GetPrimAtPath(imported.prim), "in the sublayer: %s", qPrintable(imported.error));
        CHECK(plays(stage, 5, 245) && usd->GetRootLayer()->HasEndTimeCode(), "%g to %g, in the root layer",
              usd->GetStartTimeCode(), usd->GetEndTimeCode());
        CHECK(undo.stack(stage)->count() == 1, "one step: %d", undo.stack(stage)->count());
        undo.stack(stage)->undo();
        CHECK(!usd->HasAuthoredTimeCodeRange() && !sublayer->GetPrimAtPath(imported.prim), "undone in both layers");
    }
    {
        const StageRefPtr stage = newStage();
        const UsdStageRefPtr& usd = stage->usdStage();
        const UsdEditContext context(usd, UsdEditTarget(usd->GetSessionLayer()));
        UndoManager undo;
        const mesh_import::Imported imported = mesh_import::place(undo, stage, "fish.glb", world, copy, &ten);
        CHECK(imported.ok() && plays(stage, 0, 240) && !usd->GetRootLayer()->HasEndTimeCode(),
              "an import into the session layer leaves the root layer alone");
    }
}

USDCC_TEST(mesh_import_fbx) {
    // usdcc's own FBX file format with ufbx (docs/done/MESH_IMPORT.md §8.1), registered by
    // test_main.
    if (!hasPlugin("fbx")) return;
    CHECK(mesh_import::canImport("/a/b/Chair.FBX"), "an .fbx is imported");
    CHECK(!mesh_import::hasAdobeEmission("/a/b/Chair.fbx"), "and keeps its own emission");

    const UsdStageRefPtr read = UsdStage::Open(formats("two_materials.fbx"));
    CHECK(read, "the .fbx opens");
    if (!read) return;
    const SdfLayerHandle layer = read->GetRootLayer();
    CHECK(layer->GetDefaultPrim() == TfToken("two_materials"), "defaultPrim: %s", layer->GetDefaultPrim().GetText());
    CHECK(UsdGeomGetStageUpAxis(read) == UsdGeomTokens->y, "Y-up, whatever the file's axes");
    CHECK(UsdGeomGetStageMetersPerUnit(read) == 0.01, "the file's centimetres: %g", UsdGeomGetStageMetersPerUnit(read));
    const UsdPrim mesh = read->GetPrimAtPath(SdfPath("/two_materials/Cube/CubeMesh"));
    CHECK(mesh && mesh.IsA<UsdGeomMesh>(), "the node's mesh");
    if (!mesh) return;
    VtVec3fArray points;
    UsdGeomMesh(mesh).GetPointsAttr().Get(&points);
    CHECK(points.size() == 8, "its 8 points: %zu", points.size());
    // The file is Z-up and moves the cube 50 cm up: up is now +Y.
    const GfVec3d moved = UsdGeomXformable(mesh).ComputeLocalToWorldTransform(UsdTimeCode::Default()).ExtractTranslation();
    CHECK(closeTo(moved, GfVec3d(0, 50, 0)) || (std::abs(moved[1] - 50) < 1e-6 && std::abs(moved[2]) < 1e-6),
          "the node's move is up, along Y: %s", TfStringify(moved).c_str());
    CHECK(UsdGeomPrimvarsAPI(mesh).GetPrimvar(TfToken("st")).IsDefined() &&
              UsdGeomPrimvarsAPI(mesh).GetPrimvar(TfToken("normals")).IsDefined(),
          "UVs and normals");
    int subsets = 0;
    for (const UsdGeomSubset& subset : UsdGeomSubset::GetAllGeomSubsets(UsdGeomImageable(mesh))) {
        VtIntArray faces;
        subset.GetIndicesAttr().Get(&faces);
        CHECK(faces.size() == 3 && UsdShadeMaterialBindingAPI(subset.GetPrim()).ComputeBoundMaterial(),
              "%s: three faces and a material", subset.GetPath().GetText());
        ++subsets;
    }
    CHECK(subsets == 2, "a subset per material: %d", subsets);

    // Converted: the texture beside it and the one inside it, both written out.
    QTemporaryDir temp;
    const mesh_import::Conversion done = mesh_import::convert(formats("two_materials.fbx"), temp.filePath("fbx").toStdString(), {});
    CHECK(done.ok(), "it converts: %s", qPrintable(done.error));
    std::set<std::string> names;
    for (const std::string& texture : done.textures) names.insert(fs::path(texture).filename().string());
    CHECK(names == std::set<std::string>({"checker.png", "painted.png"}), "both textures, the embedded one too: %zu",
          names.size());
    CHECK(done.warnings.empty(), "no warnings: %s", done.warnings.empty() ? "" : qPrintable(done.warnings.front()));
    CHECK(done.upAxis == UsdGeomTokens->y && done.metersPerUnit == 0.01, "Y-up, centimetres");
    CHECK(mesh_import::correctionText(done.upAxis, done.metersPerUnit, UsdGeomTokens->z, 0.01) == QStringLiteral("Y-up, 1 cm → Z-up, 1 cm"),
          "into a Z-up centimetre stage it only turns");
}

// A copy of the FBX, which needs no plugin pack: each subset is bound to a material of the
// copy, and both textures are files beside the stage.
USDCC_TEST(mesh_import_copies_an_fbx) {
    if (!hasPlugin("fbx")) return;
    QTemporaryDir temp;
    const SdfLayerRefPtr root = SdfLayer::CreateNew(temp.filePath("shot.usda").toStdString());
    const StageRefPtr stage = std::make_shared<Stage>(UsdStage::Open(root));
    const UsdStageRefPtr& usd = stage->usdStage();
    usd->DefinePrim(SdfPath("/World"), TfToken("Xform"));
    UndoManager undo;
    mesh_import::Options copy;
    copy.mode = mesh_import::Mode::Copy;
    const mesh_import::Imported imported = mesh_import::importAsset(undo, stage, formats("two_materials.fbx"), SdfPath("/World"), copy);
    CHECK(imported.ok() && imported.prim == SdfPath("/World/two_materials"), "it copies: %s", qPrintable(imported.error));
    if (!imported.ok()) return;
    CHECK(mesh_import::hasTexturesToWrite(formats("two_materials.fbx")), "the FBX has textures to write");
    CHECK(imported.conversion.textures.size() == 2 && !fs::exists(temp.filePath("imported/two_materials/two_materials.usdc").toStdString()),
          "two textures and no .usdc: %zu", imported.conversion.textures.size());
    const SdfPath meshPath("/World/two_materials/Cube/CubeMesh");
    const UsdPrim mesh = usd->GetPrimAtPath(meshPath);
    CHECK(mesh && root->GetPrimAtPath(meshPath) && !usd->GetPrimAtPath(imported.prim).HasAuthoredReferences(),
          "the mesh is in the stage's layer");
    if (!mesh) return;
    int subsets = 0;
    for (const UsdGeomSubset& subset : UsdGeomSubset::GetAllGeomSubsets(UsdGeomImageable(mesh))) {
        const UsdShadeMaterial bound = UsdShadeMaterialBindingAPI(subset.GetPrim()).ComputeBoundMaterial();
        CHECK(bound && bound.GetPath().HasPrefix(imported.prim) && bound.ComputeSurfaceSource(),
              "%s is bound to a material of the copy: %s", subset.GetPath().GetText(), bound ? bound.GetPath().GetText() : "none");
        ++subsets;
    }
    CHECK(subsets == 2, "a subset per material: %d", subsets);
    const std::set<std::string> paths = assetPaths(root);
    CHECK(paths.size() == 2, "two textures named: %zu", paths.size());
    for (const std::string& path : paths) {
        CHECK(path.rfind("./imported/two_materials/textures/", 0) == 0 && fs::is_regular_file(temp.filePath(QString::fromStdString(path)).toStdString()),
              "%s is relative to the stage, and a file", path.c_str());
    }
    // The file's own transform is kept under the correction: the cube is 50 cm up.
    const GfVec3d moved = UsdGeomXformable(mesh).ComputeLocalToWorldTransform(UsdTimeCode::Default()).ExtractTranslation();
    CHECK(std::abs(moved[1] - 50) < 1e-6, "the node's move came along: %s", TfStringify(moved).c_str());
    undo.stack(stage)->undo();
    CHECK(!root->GetPrimAtPath(imported.prim), "one step, undone");

    // Into a variant, as variant edit mode has the edit target: the copy is that variant's.
    UsdVariantSet looks = usd->GetPrimAtPath(SdfPath("/World")).GetVariantSets().AddVariantSet("look");
    looks.AddVariant("a");
    looks.SetVariantSelection("a");
    SdfPath inVariant;
    {
        const UsdEditContext context(usd, looks.GetVariantEditTarget());
        inVariant = mesh_import::authorCopy(usd, SdfPath("/World"), TfToken("Prop"), imported.conversion.layer,
                                            imported.conversion.folder, GfMatrix4d(1.0));
    }
    CHECK(inVariant == SdfPath("/World/Prop") && root->GetPrimAtPath(SdfPath("/World{look=a}Prop/Cube/CubeMesh")),
          "the copy's specs are in the variant: %s", inVariant.GetText());
    const UsdPrim variantMesh = usd->GetPrimAtPath(SdfPath("/World/Prop/Cube/CubeMesh"));
    CHECK(variantMesh, "and it composes");
    if (!variantMesh) return;
    for (const UsdGeomSubset& subset : UsdGeomSubset::GetAllGeomSubsets(UsdGeomImageable(variantMesh))) {
        const UsdShadeMaterial bound = UsdShadeMaterialBindingAPI(subset.GetPrim()).ComputeBoundMaterial();
        CHECK(bound && bound.GetPath().HasPrefix(inVariant), "%s is bound inside it: %s", subset.GetPath().GetText(),
              bound ? bound.GetPath().GetText() : "none");
    }
}

USDCC_TEST(mesh_import_draco_and_alembic) {
    // Draco-compressed glTF: the pack built with Draco, and the patch that gives tinygltf
    // the define (deps/usd-plugins/patches/adobe-fileformats-draco.patch).
    if (hasPlugin("glb")) {
        const UsdStageRefPtr draco = UsdStage::Open(formats("draco_cube.glb"));
        int meshes = 0;
        VtVec3fArray extent;
        for (const UsdPrim& prim : draco ? draco->Traverse() : UsdPrimRange()) {
            if (!prim.IsA<UsdGeomMesh>()) continue;
            ++meshes;
            UsdGeomMesh(prim).GetExtentAttr().Get(&extent);
        }
        const bool decoded = extent.size() == 2 && extent[1] == GfVec3f(0.5f);
        if (meshes == 1 && !decoded) {
            std::printf("  skipped Draco: this glTF plugin doesn't decode KHR_draco_mesh_compression\n");
        } else {
            CHECK(meshes == 1 && decoded, "the Draco cube decodes: %d mesh(es)", meshes);
        }
    }
    if (!hasPlugin("abc")) return;
    CHECK(mesh_import::canImport("/a/b/shot.abc"), "an .abc is imported");
    CHECK(mesh_import::suggestedMode("/a/b/shot.abc", mesh_import::Mode::Convert) == mesh_import::Mode::Reference,
          "Alembic is referenced by default");
    CHECK(mesh_import::suggestedMode("/a/b/shot.glb", mesh_import::Mode::Convert) == mesh_import::Mode::Convert,
          "the rest as the settings say");
    QTemporaryDir temp;
    const mesh_import::Conversion done =
        mesh_import::convert(formats("animated_cube.abc"), temp.filePath("abc").toStdString(), {});
    CHECK(done.ok(), "converting stays possible: %s", qPrintable(done.error));
    const UsdStageRefPtr converted = done.ok() ? UsdStage::Open(done.layerPath) : nullptr;
    const UsdPrim cube = converted ? converted->GetPrimAtPath(SdfPath("/AnimatedCube")) : UsdPrim();
    CHECK(cube && UsdGeomXformable(cube).TransformMightBeTimeVarying(), "with its animation");
    if (cube) {
        const GfVec3d at10 = UsdGeomXformable(cube).ComputeLocalToWorldTransform(10).ExtractTranslation();
        CHECK(std::abs(at10[1] - 0.9) < 1e-6, "frame 10 is 0.9 up: %s", TfStringify(at10).c_str());
    }
}

USDCC_TEST(mesh_import_reimport) {
    if (!hasPlugin("glb")) return;
    QTemporaryDir temp;
    // A source of its own, to change.
    const std::string source = temp.filePath("Prop.glb").toStdString();
    fs::copy_file(formats("textured_cube.glb"), source);
    const mesh_import::Conversion first = mesh_import::convert(source, temp.filePath("imported/Prop").toStdString(), {});
    CHECK(first.ok(), "%s", qPrintable(first.error));
    if (!first.ok()) return;

    const mesh_import::Provenance from = mesh_import::provenanceOf(first.layerPath);
    CHECK(from.imported && from.source == fs::path(source).lexically_normal().generic_string(), "where it came from: %s",
          from.source.c_str());
    CHECK(mesh_import::sourceState(from) == mesh_import::SourceState::Unchanged, "unchanged");
    CHECK(!mesh_import::provenanceOf(formats("../cube_and_sphere.usda")).imported, "a plain layer isn't a conversion");

    // A stage with an edit of its own over the referenced cube.
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    UsdPrim prop = stage->DefinePrim(SdfPath("/Prop"), TfToken("Xform"));
    prop.GetReferences().AddReference(first.layerPath);
    stage->OverridePrim(SdfPath("/Prop/TestCube")).CreateAttribute(TfToken("userNote"), SdfValueTypeNames->String).Set(std::string("kept"));
    CHECK(stage->GetPrimAtPath(SdfPath("/Prop/TestCube/CubeMesh")), "the cube composes");

    // The source changes: now the Draco cube's file, another mesh.
    fs::remove(source);
    fs::copy_file(formats("draco_cube.glb"), source);
    CHECK(mesh_import::sourceState(mesh_import::provenanceOf(first.layerPath)) == mesh_import::SourceState::Changed,
          "changed is seen");
    const mesh_import::Conversion again = mesh_import::reimport(first.layerPath);
    CHECK(again.ok() && again.layerPath == first.layerPath, "over the same file: %s", qPrintable(again.error));
    mesh_import::reloadConverted(first.layerPath);
    CHECK(stage->GetPrimAtPath(SdfPath("/Prop/DracoCube/DracoMesh")), "the stage shows the new contents");
    std::string note;
    stage->GetPrimAtPath(SdfPath("/Prop/TestCube")).GetAttribute(TfToken("userNote")).Get(&note);
    CHECK(note == "kept", "the stage's own edit stays");
    CHECK(mesh_import::sourceState(mesh_import::provenanceOf(first.layerPath)) == mesh_import::SourceState::Unchanged,
          "and it's up to date again");

    fs::remove(source);
    CHECK(mesh_import::sourceState(mesh_import::provenanceOf(first.layerPath)) == mesh_import::SourceState::Missing,
          "a source that's gone is missing");
    CHECK(!mesh_import::reimport(first.layerPath).ok(), "and can't be imported again");
}

USDCC_TEST(mesh_import_several_files) {
    if (!hasPlugin("glb") || !hasPlugin("obj")) return;
    QTemporaryDir temp;
    const SdfLayerRefPtr root = SdfLayer::CreateNew(temp.filePath("shot.usda").toStdString());
    const StageRefPtr stage = std::make_shared<Stage>(UsdStage::Open(root));
    stage->usdStage()->DefinePrim(SdfPath("/World"), TfToken("Xform"));
    UndoManager undo;

    // Two converted, one referenced as it is, one that fails: the rest still go in.
    const std::vector<std::string> sources = {formats("textured_cube.glb"), formats("textured_triangle.obj"),
                                              formats("triangle.ply"), formats("no_such_file.glb")};
    mesh_import::Options options;
    const mesh_import::Conversion cube = mesh_import::convert(sources[0], temp.filePath("imported/textured_cube").toStdString(), options);
    const mesh_import::Conversion triangle =
        mesh_import::convert(sources[1], temp.filePath("imported/textured_triangle").toStdString(), options);
    const mesh_import::Conversion missing = mesh_import::convert(sources[3], temp.filePath("imported/x").toStdString(), options);
    const std::vector<mesh_import::Imported> results =
        mesh_import::placeAll(undo, stage, sources, SdfPath("/World"), options, {&cube, &triangle, nullptr, &missing});
    CHECK(results.size() == 4, "a result per file");
    CHECK(results[0].ok() && results[1].ok() && results[2].ok() && !results[3].ok(), "three in, the missing one not");
    CHECK(results[2].conversion.layerPath.empty() && results[2].assetPath.find("triangle.ply") != std::string::npos,
          "the PLY referenced as it is: %s", results[2].assetPath.c_str());
    QUndoStack* stack = undo.stack(stage);
    CHECK(stack->count() == 1 && stack->undoText() == "Import 4 Files", "one step: %d, %s", stack->count(),
          qPrintable(stack->undoText()));
    stack->undo();
    CHECK(!stage->usdStage()->GetPrimAtPath(results[0].prim) && !stage->usdStage()->GetPrimAtPath(results[2].prim),
          "which takes them all away");
}
