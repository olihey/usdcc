// A stage that shares no layer with the app (docs/in-progress/ASSET_BROWSER.md §4.2): what a
// thumbnail is rendered from. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"

#include "usdcc/usd/private_stage.h"

#include <pxr/usd/sdf/zipFile.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/variantSets.h>
#include <pxr/usd/usdGeom/sphere.h>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <string>

using namespace usdcc::usd;
using PXR_NS::SdfAssetPath;
using PXR_NS::SdfLayer;
using PXR_NS::SdfPath;
using PXR_NS::TfToken;

namespace {

void writeText(const QString& file, const QByteArray& text) {
    QDir().mkpath(QFileInfo(file).absolutePath());
    QFile out(file);
    CHECK(out.open(QIODevice::WriteOnly) && out.write(text) == text.size(), "write %s", qPrintable(file));
}

double radiusIn(const PXR_NS::UsdStageRefPtr& stage, const char* path) {
    double radius = -1;
    if (stage) PXR_NS::UsdGeomSphere(stage->GetPrimAtPath(SdfPath(path))).GetRadiusAttr().Get(&radius);
    return radius;
}

std::string textureIn(const PXR_NS::UsdStageRefPtr& stage, const char* path, const char* name) {
    SdfAssetPath texture;
    if (stage) stage->GetPrimAtPath(SdfPath(path)).GetAttribute(TfToken(name)).Get(&texture);
    return texture.GetAssetPath();
}

const QByteArray kBall = R"(#usda 1.0
(
    defaultPrim = "Ball"
)
def Sphere "Ball"
{
    double radius = 3
    asset wood = @./tex/wood.png@
    asset plain = @tex/wood.png@
    asset tiles = @tex/wood.<UDIM>.png@
}
)";

// A payload, a reference in a variant that isn't chosen, a sublayer, and a circle.
const QByteArray kAsset = R"(#usda 1.0
(
    defaultPrim = "Hero"
    subLayers = [@./look.usda@]
)
def Xform "Hero" (
    prepend payload = @./geo/ball.usda@
    variants = {
        string size = "small"
    }
    prepend variantSets = "size"
)
{
    variantSet "size" = {
        "small" {
        }
        "large" (
            prepend references = @geo/large.usda@
        ) {
        }
    }
}
def "Missing" (
    prepend references = @./nowhere.usda@
)
{
}
)";

}  // namespace

USDCC_TEST(private_stage_shares_nothing) {
    QTemporaryDir dir;
    writeText(dir.filePath("geo/ball.usda"), kBall);
    writeText(dir.filePath("geo/tex/wood.png"), "x");
    writeText(dir.filePath("geo/large.usda"), "#usda 1.0\n(\n    defaultPrim = \"Ball\"\n)\ndef Sphere \"Ball\"\n{\n    double radius = 9\n}\n");
    writeText(dir.filePath("look.usda"), "#usda 1.0\n(\n    subLayers = [@./hero.usda@]\n)\nover \"Hero\"\n{\n    custom int look = 1\n}\n");
    writeText(dir.filePath("hero.usda"), kAsset);
    const std::string hero = dir.filePath("hero.usda").toStdString();
    const std::string ball = QFileInfo(dir.filePath("geo/ball.usda")).canonicalFilePath().toStdString();

    const PrivateStage own = openPrivateStage(hero);
    CHECK(own.stage && own.error.empty(), "opened: %s", own.error.c_str());
    if (!own.stage) return;
    CHECK(own.layers.size() == 4, "each layer once, a variant's too: %zu", own.layers.size());
    CHECK(radiusIn(own.stage, "/Hero") == 3, "the payload is loaded: %f", radiusIn(own.stage, "/Hero"));
    CHECK(own.stage->GetPrimAtPath(SdfPath("/Hero")).HasAttribute(TfToken("look")), "the sublayer is there");
    bool shared = false;
    for (const PXR_NS::SdfLayerHandle& layer : own.stage->GetUsedLayers()) shared = shared || !layer->IsAnonymous();
    CHECK(!shared, "every layer is a copy");
    CHECK(!SdfLayer::Find(hero) && !SdfLayer::Find(ball), "and the app has none of the files open");
    own.stage->GetPrimAtPath(SdfPath("/Hero")).GetVariantSet("size").SetVariantSelection("large");
    CHECK(radiusIn(own.stage, "/Hero") == 9, "the other variant composes: %f", radiusIn(own.stage, "/Hero"));

    // Asset paths name the files, wherever the copy is.
    for (const char* name : {"wood", "plain"}) {
        const std::string found = textureIn(own.stage, "/Hero", name);
        CHECK(QFile::exists(QString::fromStdString(found)) && QDir::isAbsolutePath(QString::fromStdString(found)), "%s: %s", name, found.c_str());
    }
    const std::string tiles = textureIn(own.stage, "/Hero", "tiles");
    CHECK(tiles.ends_with("geo/tex/wood.<UDIM>.png") && QDir::isAbsolutePath(QString::fromStdString(tiles)), "a tile set: %s", tiles.c_str());
}

USDCC_TEST(private_stage_is_the_file) {
    QTemporaryDir dir;
    writeText(dir.filePath("ball.usda"), kBall);
    const std::string file = dir.filePath("ball.usda").toStdString();
    const PXR_NS::UsdStageRefPtr open = PXR_NS::UsdStage::Open(file);
    PXR_NS::UsdGeomSphere(open->GetPrimAtPath(SdfPath("/Ball"))).GetRadiusAttr().Set(7.0);
    const PrivateStage own = openPrivateStage(file);
    CHECK(radiusIn(own.stage, "/Ball") == 3, "the file's, not the open stage's edit: %f", radiusIn(own.stage, "/Ball"));
    PXR_NS::UsdGeomSphere(open->GetPrimAtPath(SdfPath("/Ball"))).GetRadiusAttr().Set(8.0);
    CHECK(radiusIn(own.stage, "/Ball") == 3, "nor an edit since");
    CHECK(radiusIn(open, "/Ball") == 8, "and the open stage is as it was");
}

USDCC_TEST(private_stage_packages_and_limits) {
    QTemporaryDir dir;
    // Another ball beside the package, which isn't the one in it.
    writeText(dir.filePath("ball.usda"), QByteArray(kBall).replace("radius = 3", "radius = 5"));
    writeText(dir.filePath("in/ball.usda"), kBall);
    writeText(dir.filePath("in/tex/wood.png"), "x");
    writeText(dir.filePath("root.usda"), "#usda 1.0\n(\n    defaultPrim = \"A\"\n)\ndef \"A\" (\n    prepend references = @./ball.usda@\n)\n{\n}\n");
    const std::string package = dir.filePath("ball.usdz").toStdString();
    {
        PXR_NS::SdfZipFileWriter zip = PXR_NS::SdfZipFileWriter::CreateNew(package);
        zip.AddFile(dir.filePath("root.usda").toStdString(), "root.usda");
        for (const char* name : {"ball.usda", "tex/wood.png"}) zip.AddFile(dir.filePath(QStringLiteral("in/") + name).toStdString(), name);
        CHECK(zip.Save(), "a package");
    }
    const PrivateStage own = openPrivateStage(package);
    CHECK(own.stage && radiusIn(own.stage, "/A") == 3 && own.layers.size() == 2, "a package and what is in it: %s", own.error.c_str());
    CHECK(textureIn(own.stage, "/A", "wood").ends_with("ball.usdz[tex/wood.png]"), "its texture: %s", textureIn(own.stage, "/A", "wood").c_str());
    bool shared = false;
    for (const PXR_NS::SdfLayerRefPtr& layer : own.layers) shared = shared || !layer->IsAnonymous();
    CHECK(!shared && !SdfLayer::Find(dir.filePath("ball.usda").toStdString()), "from the package, not from beside it");

    const std::string root = dir.filePath("root.usda").toStdString();
    const std::uint64_t all = openPrivateStage(root).bytes;
    CHECK(all == std::uint64_t(QFile(dir.filePath("root.usda")).size() + kBall.size()), "the size of both files: %llu", static_cast<unsigned long long>(all));
    CHECK(openPrivateStage(root, {}, all).stage, "within the limit");
    const PrivateStage large = openPrivateStage(root, {}, all - 1);
    CHECK(!large.stage && large.tooLarge, "what is referenced counts");

    writeText(dir.filePath("broken.usda"), "not a layer");
    const PrivateStage broken = openPrivateStage(dir.filePath("broken.usda").toStdString());
    CHECK(!broken.stage && !broken.tooLarge && !broken.error.empty(), "a broken one says why: %s", broken.error.c_str());
    CHECK(!openPrivateStage(dir.filePath("none.usda").toStdString()).stage, "and one that isn't there");
}
