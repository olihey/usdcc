// Packaging a stage (docs/in-progress/STAGE_PACKAGE.md, phase 1): a shot using ../../assets in each
// layout, a texture outside the package root, a UDIM set, a reference back to the root
// layer, a name in another case than the disk's, unsaved edits, a missing file, a cancel,
// and every package opened from inside itself (checkPackage()). And phase 3's .usdz: the
// same shot as one file, its root layer first, with a .tif flagged and a missing file known.
#include "test_harness.h"

#include "usdcc/usd/stage_package.h"

#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/zipFile.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

PXR_NAMESPACE_USING_DIRECTIVE
using usdcc::usd::PackageFile;
using usdcc::usd::PackageOptions;
using usdcc::usd::PackagePlan;

namespace {

void write(const QString& path, const QByteArray& text) {
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    if (file.open(QIODevice::WriteOnly)) file.write(text);
}

QByteArray read(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// A project: shots/sh010/shot.usda with a sublayer beside it, a payload that references
// the shot back, and a chair from ../../assets with a texture and a UDIM set. `library`
// holds an HDRI that the shot uses by its full path.
void writeProject(const QString& project, const QString& library) {
    write(library + "/hdri/sky.exr", "sky");
    write(project + "/assets/chair/tex/wood.png", "wood");
    write(project + "/assets/chair/tex/rough.1001.png", "1001");
    write(project + "/assets/chair/tex/rough.1002.png", "1002");
    write(project + "/assets/chair/chair.usda", R"(#usda 1.0
(
    defaultPrim = "Chair"
)

def Xform "Chair"
{
    asset wood = @./tex/wood.png@
    asset rough = @./tex/rough.<UDIM>.png@
}
)");
    write(project + "/shots/sh010/anim.usda", "#usda 1.0\ndef Xform \"Animated\"\n{\n}\n");
    write(project + "/shots/sh010/set.usda", R"(#usda 1.0
def Xform "Set" (
    references = @./shot.usda@</Proto>
)
{
}
)");
    write(project + "/shots/sh010/shot.usda", QStringLiteral(R"(#usda 1.0
(
    subLayers = [@./anim.usda@]
)

def Xform "World"
{
    def Xform "Chair" (
        references = @../../assets/chair/chair.usda@
    )
    {
    }
    def Xform "Set" (
        payload = @./set.usda@</Set>
    )
    {
    }
    asset sky = @%1/hdri/sky.exr@
}

def Xform "Proto"
{
}
)")
                                                  .arg(library)
                                                  .toUtf8());
}

const PackageFile* findDest(const PackagePlan& plan, const QString& dest) {
    for (const PackageFile& file : plan.files) {
        if (file.dest == dest) return &file;
    }
    return nullptr;
}

std::string authored(const UsdStageRefPtr& stage, const char* prim, const char* attribute) {
    SdfAssetPath value;
    stage->GetPrimAtPath(SdfPath(prim)).GetAttribute(TfToken(attribute)).Get(&value);
    return value.GetResolvedPath();
}

QJsonObject packageJson(const QString& folder) {
    return QJsonDocument::fromJson(read(folder + "/package.json")).object();
}

}  // namespace

USDCC_TEST(stage_package_names) {
    using usdcc::usd::safePackageName;
    CHECK(safePackageName("CON.png") == "CON_.png", "a name Windows reserves: %s", qPrintable(safePackageName("CON.png")));
    CHECK(safePackageName("a:b?.png") == "a_b_.png", "characters Windows refuses");
    CHECK(safePackageName("shot. ") == "shot", "no trailing dot or space");
    CHECK(safePackageName("wood.<UDIM>.png") == "wood.<UDIM>.png", "a UDIM template kept");
    const QString decomposed = QStringLiteral("cafe\u0301.png");
    CHECK(safePackageName(decomposed) == QStringLiteral("caf\u00e9.png"), "NFC");
}

USDCC_TEST(stage_package_stage_on_top) {
    QTemporaryDir dir;
    const QString project = dir.filePath("project");
    const QString library = dir.filePath("library");
    writeProject(project, library);
    const UsdStageRefPtr stage = UsdStage::Open((project + "/shots/sh010/shot.usda").toStdString(), UsdStage::LoadNone);
    CHECK(stage, "the shot opens");
    if (!stage) return;

    PackageOptions options;
    options.packageRoot = project;
    const PackagePlan plan = usdcc::usd::scanPackage(stage, options);
    CHECK(plan.ok(), "scanned: %s", qPrintable(plan.error));
    CHECK(plan.stage == "shot.usda", "the root layer on top: %s", qPrintable(plan.stage));
    CHECK(findDest(plan, "resources/shots/sh010/anim.usda"), "the sublayer keeps its place below the package root");
    CHECK(findDest(plan, "resources/assets/chair/chair.usda"), "so does the chair");
    CHECK(findDest(plan, "resources/assets/chair/tex/rough.1002.png"), "and every UDIM tile");
    const PackageFile* sky = nullptr;
    for (const PackageFile& file : plan.files) {
        if (file.dest.endsWith("hdri/sky.exr")) sky = &file;
    }
    CHECK(sky && sky->outside && sky->dest.startsWith("resources/_external/"), "the HDRI outside the root: %s",
          sky ? qPrintable(sky->dest) : "none");
    CHECK(plan.fileCount() == 8, "eight files: %d", plan.fileCount());
    CHECK(plan.missing().isEmpty(), "nothing missing");

    const QString folder = dir.filePath("out/sh010_package");
    // Nothing is written until asked.
    CHECK(!QFileInfo::exists(folder), "the scan writes nothing");
    const usdcc::usd::PackageResult result = usdcc::usd::writePackage(plan, folder);
    CHECK(result.ok, "written: %s", qPrintable(result.error));
    CHECK(result.files == 8, "eight files written: %d", result.files);
    CHECK(QDir(dir.filePath("out")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden) ==
              QStringList{"sh010_package"},
          "no temporary folder left beside it");
    const QStringList problems = usdcc::usd::checkPackage(folder);
    CHECK(problems.isEmpty(), "everything resolves inside the package: %s", qPrintable(problems.join("; ")));

    const QString shot = QString::fromUtf8(read(folder + "/shot.usda"));
    CHECK(shot.contains("@./resources/assets/chair/chair.usda@"), "the root layer's reference rewritten");
    CHECK(shot.contains("@./resources/shots/sh010/anim.usda@"), "its sublayer too");
    CHECK(read(folder + "/resources/assets/chair/chair.usda") == read(project + "/assets/chair/chair.usda"),
          "a layer whose paths still find their files is copied as it is");
    const QString set = QString::fromUtf8(read(folder + "/resources/shots/sh010/set.usda"));
    CHECK(set.contains("@../../../shot.usda@"), "a path back to the root layer points at its new place");

    const UsdStageRefPtr packaged = UsdStage::Open((folder + "/shot.usda").toStdString());
    CHECK(packaged, "the package opens");
    if (!packaged) return;
    const QString wood = QString::fromStdString(authored(packaged, "/World/Chair", "wood"));
    CHECK(wood.contains("sh010_package") && QFileInfo::exists(wood), "the chair's texture resolves in the package: %s",
          qPrintable(wood));
    CHECK(packaged->GetPrimAtPath(SdfPath("/Animated")), "the sublayer composes");

    const QJsonObject json = packageJson(folder);
    CHECK(json.value("stage").toString() == "shot.usda", "package.json names the stage");
    CHECK(json.value("files").toArray().size() == 8, "and lists the files");
}

USDCC_TEST(stage_package_keep_project) {
    QTemporaryDir dir;
    const QString project = dir.filePath("project");
    const QString library = dir.filePath("library");
    writeProject(project, library);
    const UsdStageRefPtr stage = UsdStage::Open((project + "/shots/sh010/shot.usda").toStdString(), UsdStage::LoadNone);
    if (!stage) return;
    PackageOptions options;
    options.layout = PackageOptions::Layout::KeepProject;
    options.packageRoot = project;
    options.hideOriginalPaths = true;
    const PackagePlan plan = usdcc::usd::scanPackage(stage, options);
    CHECK(plan.stage == "shots/sh010/shot.usda", "the root layer where it was: %s", qPrintable(plan.stage));
    CHECK(findDest(plan, "_external/0/sky.exr"), "an outside file without its original path");
    const QString folder = dir.filePath("sh010_project");
    const usdcc::usd::PackageResult result = usdcc::usd::writePackage(plan, folder);
    CHECK(result.ok, "written: %s", qPrintable(result.error));
    const QStringList problems = usdcc::usd::checkPackage(folder);
    CHECK(problems.isEmpty(), "everything resolves inside the package: %s", qPrintable(problems.join("; ")));
    CHECK(read(folder + "/shots/sh010/set.usda") == read(project + "/shots/sh010/set.usda"),
          "a layer whose paths still find their files is copied as it is");
    const QString shot = QString::fromUtf8(read(folder + "/shots/sh010/shot.usda"));
    CHECK(shot.contains("@../../_external/0/sky.exr@"), "only the full path is rewritten");
    CHECK(shot.contains("@../../assets/chair/chair.usda@"), "the relative ones stay");
    const QJsonObject json = packageJson(folder);
    CHECK(!json.contains("packageRoot") && !json.value("files").toArray().at(0).toObject().contains("source"),
          "hidden paths aren't in package.json");
}

USDCC_TEST(stage_package_root_found) {
    QTemporaryDir dir;
    const QString project = dir.filePath("project");
    writeProject(project, project + "/library");
    const UsdStageRefPtr stage = UsdStage::Open((project + "/shots/sh010/shot.usda").toStdString(), UsdStage::LoadNone);
    if (!stage) return;
    const PackagePlan plan = usdcc::usd::scanPackage(stage);
    CHECK(QFileInfo(plan.packageRoot).fileName() == "project", "the closest folder holding every file: %s",
          qPrintable(plan.packageRoot));
    CHECK(findDest(plan, "resources/library/hdri/sky.exr"), "the HDRI below it");
    const usdcc::usd::PackageResult inside = usdcc::usd::writePackage(plan, project + "/delivery");
    CHECK(!inside.ok && !QFileInfo::exists(project + "/delivery"), "a package inside the folder it packages is refused");
    PackageOptions below;
    below.packageRoot = project + "/assets";
    CHECK(!usdcc::usd::scanPackage(stage, below).ok(), "a package root that doesn't hold the root layer is refused");
}

USDCC_TEST(stage_package_unsaved_missing_cancel) {
    QTemporaryDir dir;
    const QString project = dir.filePath("project");
    writeProject(project, project + "/library");
    write(project + "/shots/sh010/extra.usda", QByteArray(R"(#usda 1.0
def Xform "Extra" (
    references = @./gone.usda@
)
{
}
)"));
    const UsdStageRefPtr stage = UsdStage::Open((project + "/shots/sh010/shot.usda").toStdString(), UsdStage::LoadNone);
    if (!stage) return;
    stage->GetRootLayer()->InsertSubLayerPath("./extra.usda");
    stage->DefinePrim(SdfPath("/Unsaved"));
    const PackagePlan plan = usdcc::usd::scanPackage(stage);
    CHECK(plan.ok() && plan.missing().size() == 1, "one file missing, listed: %d", int(plan.missing().size()));
    PackageOptions strict;
    strict.stopOnMissing = true;
    CHECK(!usdcc::usd::scanPackage(stage, strict).ok(), "or stopped at");

    const QString cancelled = dir.filePath("cancelled");
    int calls = 0;
    const usdcc::usd::PackageResult stopped =
        usdcc::usd::writePackage(plan, cancelled, false, [&calls](qint64, qint64, const QString&) { return ++calls < 3; });
    CHECK(stopped.cancelled && !QFileInfo::exists(cancelled), "a cancel leaves no package");
    CHECK(QDir(dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden) == QStringList{"project"},
          "nor a temporary folder");

    const QString folder = dir.filePath("package");
    const usdcc::usd::PackageResult result = usdcc::usd::writePackage(plan, folder);
    CHECK(result.ok, "written with a file missing: %s", qPrintable(result.error));
    const QStringList problems = usdcc::usd::checkPackage(folder);
    CHECK(problems.isEmpty(), "the missing file is known, nothing else fails: %s", qPrintable(problems.join("; ")));
    const UsdStageRefPtr packaged = UsdStage::Open((folder + "/shot.usda").toStdString(), UsdStage::LoadNone);
    CHECK(packaged && packaged->GetPrimAtPath(SdfPath("/Unsaved")), "unsaved edits are packaged as they are in memory");
    CHECK(packaged && packaged->GetPrimAtPath(SdfPath("/Extra")), "so is a sublayer added in memory");
    CHECK(packageJson(folder).value("missing").toArray().size() == 1, "package.json lists the missing file");

    // Again, over the one there.
    CHECK(!usdcc::usd::writePackage(plan, folder).ok, "an existing package isn't overwritten unless asked");
    CHECK(usdcc::usd::writePackage(plan, folder, true).ok, "and is when asked");
}

USDCC_TEST(stage_package_case_fixed) {
    QTemporaryDir dir;
    const QString project = dir.filePath("project");
    write(project + "/tex/wood.png", "wood");
    if (!QFileInfo::exists(project + "/tex/WOOD.png")) {
        std::printf("  (skipped: the disk tells case apart)\n");
        return;
    }
    write(project + "/shot.usda", R"(#usda 1.0
def Xform "World"
{
    asset wood = @./tex/Wood.png@
}
)");
    const UsdStageRefPtr stage = UsdStage::Open((project + "/shot.usda").toStdString());
    if (!stage) return;
    PackageOptions options;
    options.layout = PackageOptions::Layout::KeepProject;
    const PackagePlan plan = usdcc::usd::scanPackage(stage, options);
    const PackageFile* wood = findDest(plan, "tex/wood.png");
    CHECK(wood && !wood->renamed.isEmpty(), "copied under its name on disk, the fix reported");
    const QString folder = dir.filePath("package");
    CHECK(usdcc::usd::writePackage(plan, folder).ok, "written");
    CHECK(QString::fromUtf8(read(folder + "/shot.usda")).contains("@./tex/wood.png@"), "and the path rewritten to match");
}

USDCC_TEST(stage_package_usdz) {
    QTemporaryDir dir;
    const QString project = dir.filePath("project");
    const QString library = dir.filePath("library");
    writeProject(project, library);
    write(project + "/assets/chair/tex/bump.tif", "bump");
    write(project + "/shots/sh010/extra.usda", QByteArray(R"(#usda 1.0
def Xform "Extra" (
    references = @./gone.usda@
)
{
    asset bump = @../../assets/chair/tex/bump.tif@
}
)"));
    const UsdStageRefPtr stage = UsdStage::Open((project + "/shots/sh010/shot.usda").toStdString(), UsdStage::LoadNone);
    CHECK(stage, "the shot opens");
    if (!stage) return;
    // A sublayer added in memory: unsaved edits go into the .usdz as they do into a folder.
    stage->GetRootLayer()->InsertSubLayerPath("./extra.usda");

    PackageOptions options;
    options.container = PackageOptions::Container::Usdz;
    options.layout = PackageOptions::Layout::KeepProject;
    options.packageRoot = project;
    const PackagePlan plan = usdcc::usd::scanPackage(stage, options);
    CHECK(plan.ok(), "scanned: %s", qPrintable(plan.error));
    CHECK(plan.options.layout == PackageOptions::Layout::StageOnTop && plan.stage == "shot.usda",
          "a .usdz has the stage on top, whatever layout is asked for: %s", qPrintable(plan.stage));
    const PackageFile* bump = findDest(plan, "resources/assets/chair/tex/bump.tif");
    const PackageFile* wood = findDest(plan, "resources/assets/chair/tex/wood.png");
    CHECK(bump && bump->notForUsdz && wood && !wood->notForUsdz, "the .tif is flagged, the .png isn't");
    CHECK(plan.warnings.join("; ").contains("tif"), "and a warning names its type: %s", qPrintable(plan.warnings.join("; ")));
    CHECK(usdcc::usd::allowedInUsdz("a/b/sky.EXR") && !usdcc::usd::allowedInUsdz("package.json"), "the types by their endings");
    CHECK(plan.missingDests() == QStringList{"resources/shots/sh010/gone.usda"}, "the missing file's place: %s",
          qPrintable(plan.missingDests().join("; ")));

    CHECK(!usdcc::usd::writePackage(plan, dir.filePath("out/sh010")).ok, "a name that doesn't end in .usdz is refused");
    const QString usdz = dir.filePath("out/sh010.usdz");
    int calls = 0;
    const usdcc::usd::PackageResult stopped =
        usdcc::usd::writePackage(plan, usdz, false, [&calls](qint64, qint64, const QString&) { return ++calls < 3; });
    CHECK(stopped.cancelled && QDir(dir.filePath("out")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty(),
          "a cancel leaves no .usdz and nothing temporary");

    const usdcc::usd::PackageResult result = usdcc::usd::writePackage(plan, usdz);
    CHECK(result.ok, "written: %s", qPrintable(result.error));
    CHECK(result.files == plan.fileCount() && result.stage == result.folder && QFileInfo(result.stage).fileName() == "sh010.usdz",
          "every file in it, and the .usdz is what opens: %d, %s", result.files, qPrintable(result.stage));
    CHECK(QDir(dir.filePath("out")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden) == QStringList{"sh010.usdz"},
          "nothing temporary left beside it");
    CHECK(!usdcc::usd::writePackage(plan, usdz).ok, "an existing .usdz isn't overwritten unless asked");
    CHECK(usdcc::usd::writePackage(plan, usdz, true).ok, "and is when asked");

    // The archive as the format wants it: the root layer first, nothing compressed, every
    // file's data at a multiple of 64 bytes, and no package.json.
    const SdfZipFile zip = SdfZipFile::Open(usdz.toStdString());
    CHECK(bool(zip), "it is a zip archive");
    if (!zip) return;
    CHECK(*zip.begin() == "shot.usda", "the root layer first: %s", (*zip.begin()).c_str());
    bool stored = true;
    bool json = false;
    int entries = 0;
    for (auto it = zip.begin(); it != zip.end(); ++it, ++entries) {
        const SdfZipFile::FileInfo info = it.GetFileInfo();
        if (info.compressionMethod != 0 || info.dataOffset % 64 != 0) stored = false;
        if (*it == "package.json") json = true;
    }
    CHECK(stored && !json && entries == result.files, "stored, aligned, no package.json: %d entries", entries);

    const QStringList unknown = usdcc::usd::checkPackage(usdz);
    CHECK(unknown.size() == 1 && unknown.first().contains("gone.usda"), "without package.json the missing file is a problem: %s",
          qPrintable(unknown.join("; ")));
    const QStringList problems = usdcc::usd::checkPackage(usdz, plan.missingDests());
    CHECK(problems.isEmpty(), "told of it, everything resolves inside the .usdz: %s", qPrintable(problems.join("; ")));

    const UsdStageRefPtr packaged = UsdStage::Open(usdz.toStdString());
    CHECK(packaged, "the .usdz opens");
    if (!packaged) return;
    const QString inside = QString::fromStdString(authored(packaged, "/World/Chair", "wood"));
    CHECK(inside.endsWith("sh010.usdz[resources/assets/chair/tex/wood.png]"), "the chair's texture resolves inside it: %s",
          qPrintable(inside));
    const QString sky = QString::fromStdString(authored(packaged, "/World", "sky"));
    CHECK(sky.contains("sh010.usdz[resources/_external/"), "so does the HDRI from outside the root: %s", qPrintable(sky));
    CHECK(packaged->GetPrimAtPath(SdfPath("/Animated")) && packaged->GetPrimAtPath(SdfPath("/Extra")),
          "the sublayers compose, the one added in memory too");

    // A stage that is a .usdz itself has no USD layer to put first.
    PackageOptions again;
    again.container = PackageOptions::Container::Usdz;
    CHECK(!usdcc::usd::scanPackage(packaged, again).ok(), "a .usdz isn't packaged into a .usdz");
    CHECK(usdcc::usd::scanPackage(packaged).ok(), "but into a folder");
}
