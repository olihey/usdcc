// Packaging a stage (docs/in-progress/STAGE_PACKAGE.md, phase 1): a shot using ../../assets in each
// layout, a texture outside the package root, a UDIM set, a reference back to the root
// layer, a name in another case than the disk's, unsaved edits, a missing file, a cancel,
// and every package opened from inside itself (checkPackage()). And phase 3's .usdz: the
// same shot as one file, its root layer first, with a .tif flagged and a missing file known.
// Its .zip: the folder in one file, unpacked again. Phase 4's flattened stage, and phase
// 5's deeper look: what a MaterialX document and a string attribute name.
#include "test_harness.h"

#include "usdcc/usd/stage_package.h"
#include "usdcc/usd/zip_archive.h"

#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/zipFile.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/editContext.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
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

// The file from outside the package root whose place in the package ends in `tail`: its
// folders below _external/ are those it was in.
const PackageFile* findExternal(const PackagePlan& plan, const QString& tail) {
    for (const PackageFile& file : plan.files) {
        if (file.dest.contains("_external/") && file.dest.endsWith(tail)) return &file;
    }
    return nullptr;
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

USDCC_TEST(zip_archive_round_trip) {
    QTemporaryDir dir;
    // What compresses, what is stored as it is, nothing at all, and a name beyond ASCII.
    const QByteArray text = QByteArray("def Xform \"World\"\n{\n}\n").repeated(4000);
    QByteArray binary;
    for (int i = 0; i < 70000; ++i) binary.append(char((i * 31 + i / 7) & 0xFF));
    write(dir.filePath("in/layer.usda"), text);
    write(dir.filePath("in/image.png"), binary);
    write(dir.filePath("in/empty.txt"), QByteArray());
    const QString accented = QStringLiteral("caf\u00e9.txt");
    write(dir.filePath("in/") + accented, "coffee");

    const QString archive = dir.filePath("out.zip");
    {
        usdcc::usd::ZipArchiveWriter writer(archive);
        CHECK(writer.isOpen(), "the archive is made");
        QString why;
        CHECK(writer.add(dir.filePath("in/layer.usda"), "layer.usda", &why), "a text file: %s", qPrintable(why));
        CHECK(writer.add(dir.filePath("in/image.png"), "resources/tex/image.png", &why), "one in folders: %s", qPrintable(why));
        CHECK(writer.add(dir.filePath("in/empty.txt"), "empty.txt", &why), "an empty one: %s", qPrintable(why));
        CHECK(writer.add(dir.filePath("in/") + accented, QStringLiteral("names/") + accented, &why), "a name with an accent: %s",
              qPrintable(why));
        CHECK(!writer.add(dir.filePath("in/gone.txt"), "gone.txt", &why) && !why.isEmpty() && !writer.isOpen(),
              "a file that isn't there fails the archive");
    }
    CHECK(!QFileInfo::exists(archive), "one that wasn't finished is removed");
    {
        usdcc::usd::ZipArchiveWriter writer(archive);
        writer.add(dir.filePath("in/layer.usda"), "layer.usda");
        writer.add(dir.filePath("in/image.png"), "resources/tex/image.png");
        writer.add(dir.filePath("in/empty.txt"), "empty.txt");
        writer.add(dir.filePath("in/") + accented, QStringLiteral("names/") + accented);
        QString why;
        CHECK(writer.finish(&why), "finished: %s", qPrintable(why));
    }
    const qint64 size = QFileInfo(archive).size();
    CHECK(size > binary.size() && size < binary.size() + text.size() / 4, "the text is deflated, the image stored: %lld bytes",
          static_cast<long long>(size));

    QString why;
    const QString unpacked = dir.filePath("unpacked");
    CHECK(usdcc::usd::unzip(archive, unpacked, &why), "unpacked: %s", qPrintable(why));
    CHECK(read(unpacked + "/layer.usda") == text && read(unpacked + "/resources/tex/image.png") == binary, "byte for byte");
    CHECK(QFileInfo(unpacked + "/empty.txt").isFile() && read(unpacked + "/empty.txt").isEmpty(), "the empty file too");
    CHECK(read(unpacked + "/names/" + accented) == "coffee", "and the name with its accent");

    // Another program's reading of it, where there is one.
    const QString tool = QStandardPaths::findExecutable(QStringLiteral("unzip"));
    if (!tool.isEmpty()) {
        QProcess process;
        process.start(tool, {QStringLiteral("-tqq"), archive});
        CHECK(process.waitForFinished(30000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0,
              "unzip takes it for sound: %s", process.readAllStandardError().constData());
    }

    // What must not unpack: a file changed after it was written, a name that leads out of
    // the folder, and a file that is no archive.
    QByteArray bytes = read(archive);
    const qsizetype at = bytes.indexOf("\x89PNG") < 0 ? bytes.indexOf(binary.left(16)) : bytes.indexOf("\x89PNG");
    CHECK(at > 0, "the image's bytes are in it as they are");
    if (at > 0) {
        bytes[at + 8] = char(bytes[at + 8] ^ 0x55);
        write(dir.filePath("damaged.zip"), bytes);
        CHECK(!usdcc::usd::unzip(dir.filePath("damaged.zip"), dir.filePath("damaged"), &why) && why.contains("damaged"),
              "a damaged file is refused: %s", qPrintable(why));
    }
    {
        usdcc::usd::ZipArchiveWriter writer(dir.filePath("escape.zip"));
        writer.add(dir.filePath("in/empty.txt"), "../outside.txt");
        writer.finish();
    }
    CHECK(!usdcc::usd::unzip(dir.filePath("escape.zip"), dir.filePath("escape/inner"), &why) && !QFileInfo::exists(dir.filePath("escape/outside.txt")),
          "a name leading out of the folder is refused: %s", qPrintable(why));
    CHECK(!usdcc::usd::unzip(dir.filePath("in/layer.usda"), dir.filePath("nothing"), &why), "a layer is no archive");
}

USDCC_TEST(stage_package_zip) {
    QTemporaryDir dir;
    const QString project = dir.filePath("project");
    const QString library = dir.filePath("library");
    writeProject(project, library);
    write(project + "/shots/sh010/extra.usda", "#usda 1.0\ndef Xform \"Extra\" (\n    references = @./gone.usda@\n)\n{\n}\n");
    const UsdStageRefPtr stage = UsdStage::Open((project + "/shots/sh010/shot.usda").toStdString(), UsdStage::LoadNone);
    CHECK(stage, "the shot opens");
    if (!stage) return;
    stage->GetRootLayer()->InsertSubLayerPath("./extra.usda");

    // A .zip is the folder: the layout asked for is the one it has.
    PackageOptions options;
    options.container = PackageOptions::Container::Zip;
    options.layout = PackageOptions::Layout::KeepProject;
    options.packageRoot = project;
    const PackagePlan plan = usdcc::usd::scanPackage(stage, options);
    CHECK(plan.ok() && plan.stage == "shots/sh010/shot.usda", "scanned, the project's structure kept: %s %s", qPrintable(plan.error),
          qPrintable(plan.stage));

    CHECK(!usdcc::usd::writePackage(plan, dir.filePath("out/sh010")).ok, "a name that doesn't end in .zip is refused");
    const QString zip = dir.filePath("out/sh010.zip");
    int calls = 0;
    const usdcc::usd::PackageResult stopped =
        usdcc::usd::writePackage(plan, zip, false, [&calls](qint64, qint64, const QString&) { return ++calls < 3; });
    CHECK(stopped.cancelled && QDir(dir.filePath("out")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty(),
          "a cancel leaves no .zip and nothing temporary");

    const usdcc::usd::PackageResult result = usdcc::usd::writePackage(plan, zip);
    CHECK(result.ok, "written: %s", qPrintable(result.error));
    CHECK(result.files == plan.fileCount() && result.stage == zip && QFileInfo(zip).isFile(), "every file in it: %d", result.files);
    CHECK(QDir(dir.filePath("out")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden) == QStringList{"sh010.zip"},
          "nothing temporary left beside it");
    CHECK(!usdcc::usd::writePackage(plan, zip).ok, "an existing .zip isn't overwritten unless asked");
    CHECK(usdcc::usd::writePackage(plan, zip, true).ok && QFileInfo(zip).isFile(), "and is when asked");

    // Checked as it is, by unpacking it: its package.json lists the missing file.
    const QStringList problems = usdcc::usd::checkPackage(zip);
    CHECK(problems.isEmpty(), "everything resolves inside it: %s", qPrintable(problems.join("; ")));

    QString why;
    const QString folder = dir.filePath("unpacked");
    CHECK(usdcc::usd::unzip(zip, folder, &why), "it unpacks: %s", qPrintable(why));
    const QJsonObject json = packageJson(folder);
    CHECK(json.value("stage").toString() == "shots/sh010/shot.usda" && json.value("files").toArray().size() == result.files,
          "with the folder's package.json: %s", qPrintable(json.value("stage").toString()));
    const PackageFile* sky = findExternal(plan, "library/hdri/sky.exr");
    CHECK(QFileInfo(folder + "/assets/chair/tex/rough.1002.png").isFile() && sky && read(folder + "/" + sky->dest) == "sky",
          "and its files where the folder has them");
    const UsdStageRefPtr packaged = UsdStage::Open((folder + "/shots/sh010/shot.usda").toStdString());
    CHECK(packaged && packaged->GetPrimAtPath(SdfPath("/Animated")) && packaged->GetPrimAtPath(SdfPath("/Extra")),
          "the unpacked stage opens, the sublayer added in memory in it");
    CHECK(usdcc::usd::checkPackage(dir.filePath("out/none.zip")).size() == 1, "a .zip that isn't there is a problem");
}

USDCC_TEST(stage_package_flattened) {
    QTemporaryDir dir;
    const QString project = dir.filePath("project");
    const QString library = dir.filePath("library");
    writeProject(project, library);
    const UsdStageRefPtr stage = UsdStage::Open((project + "/shots/sh010/shot.usda").toStdString());
    CHECK(stage, "the shot opens");
    if (!stage) return;
    // An opinion of the session layer: what the stage shows is what is flattened.
    {
        const UsdEditContext session(stage, stage->GetSessionLayer());
        stage->DefinePrim(SdfPath("/World/FromSession"), TfToken("Xform"));
    }

    PackageOptions options;
    options.content = PackageOptions::Content::Flattened;
    options.layout = PackageOptions::Layout::KeepProject;
    options.packageRoot = project;
    const PackagePlan plan = usdcc::usd::scanPackage(stage, options);
    CHECK(plan.ok(), "scanned: %s", qPrintable(plan.error));
    CHECK(plan.options.layout == PackageOptions::Layout::StageOnTop && plan.stage == "shot.usdc",
          "one .usdc on top, whatever layout is asked for: %s", qPrintable(plan.stage));
    int layers = 0;
    for (const PackageFile& file : plan.files) layers += file.kind == PackageFile::Kind::Layer;
    const PackageFile* root = findDest(plan, "shot.usdc");
    CHECK(layers == 1 && root && root->isRoot && QDir::fromNativeSeparators(root->source).endsWith("shots/sh010/shot.usda"),
          "the only layer, shown as made from the root layer: %d", layers);
    CHECK(findDest(plan, "resources/assets/chair/tex/wood.png") && findDest(plan, "resources/assets/chair/tex/rough.1001.png") &&
              findExternal(plan, "library/hdri/sky.exr"),
          "the files it uses below it, where the folder layout has them");
    CHECK(!findDest(plan, "resources/shots/sh010/anim.usda") && !findDest(plan, "resources/assets/chair/chair.usda"),
          "and none of the layers it was composed from");
    CHECK(plan.warnings.isEmpty(), "nothing to warn about with everything loaded: %s", qPrintable(plan.warnings.join("; ")));

    const QString folder = dir.filePath("out/sh010_flat");
    const usdcc::usd::PackageResult result = usdcc::usd::writePackage(plan, folder);
    CHECK(result.ok, "written: %s", qPrintable(result.error));
    CHECK(read(folder + "/shot.usdc").startsWith("PXR-USDC"), "a binary layer");
    CHECK(packageJson(folder).value("content").toString() == "flattened", "package.json says what it is");
    const QStringList problems = usdcc::usd::checkPackage(folder);
    CHECK(problems.isEmpty(), "everything resolves inside it: %s", qPrintable(problems.join("; ")));

    const UsdStageRefPtr packaged = UsdStage::Open((folder + "/shot.usdc").toStdString());
    CHECK(packaged, "it opens");
    if (!packaged) return;
    CHECK(packaged->GetRootLayer()->GetSubLayerPaths().empty() && !packaged->GetPrimAtPath(SdfPath("/World/Chair")).HasAuthoredReferences(),
          "no sublayer and no reference left");
    CHECK(packaged->GetPrimAtPath(SdfPath("/Animated")) && packaged->GetPrimAtPath(SdfPath("/World/Set")) &&
              packaged->GetPrimAtPath(SdfPath("/World/FromSession")),
          "what the sublayer, the payload and the session layer bring is in it");
    const QString wood = QDir::fromNativeSeparators(QString::fromStdString(authored(packaged, "/World/Chair", "wood")));
    CHECK(wood.endsWith("sh010_flat/resources/assets/chair/tex/wood.png"), "the chair's texture resolves inside the package: %s",
          qPrintable(wood));
    const QString sky = QDir::fromNativeSeparators(QString::fromStdString(authored(packaged, "/World", "sky")));
    CHECK(sky.contains("sh010_flat/resources/_external/"), "so does the HDRI from outside the root: %s", qPrintable(sky));

    // Named stage.usd, it is binary all the same; and a .usdz takes it.
    options.nameItStage = true;
    options.container = PackageOptions::Container::Usdz;
    const PackagePlan named = usdcc::usd::scanPackage(stage, options);
    CHECK(named.ok() && named.stage == "stage.usd", "named stage.usd: %s %s", qPrintable(named.error), qPrintable(named.stage));
    const QString usdz = dir.filePath("out/flat.usdz");
    CHECK(usdcc::usd::writePackage(named, usdz).ok && usdcc::usd::checkPackage(usdz).isEmpty(), "written as a .usdz that resolves");
    const SdfZipFile zip = SdfZipFile::Open(usdz.toStdString());
    CHECK(zip && *zip.begin() == "stage.usd" && QByteArray(zip.begin().GetFile(), 8) == "PXR-USDC", "its first file a binary layer");

    // What isn't loaded isn't in it, and the scan says so.
    const UsdStageRefPtr unloaded = UsdStage::Open((project + "/shots/sh010/shot.usda").toStdString(), UsdStage::LoadNone);
    PackageOptions flat;
    flat.content = PackageOptions::Content::Flattened;
    flat.packageRoot = project;
    const PackagePlan partial = usdcc::usd::scanPackage(unloaded, flat);
    CHECK(partial.ok() && partial.warnings.join("; ").contains("payload"), "an unloaded payload is warned about: %s",
          qPrintable(partial.warnings.join("; ")));
}

USDCC_TEST(stage_package_looks_into_materialx_and_strings) {
    QTemporaryDir dir;
    const QString project = dir.filePath("project");
    const QString library = dir.filePath("library");
    write(library + "/lut/show.cube", "lut");
    write(library + "/hdri/sky.exr", "sky");
    write(project + "/assets/mat/tex/wood_color.png", "color");
    write(project + "/assets/mat/tex/rough.1001.png", "1001");
    write(project + "/assets/mat/tex/rough.1002.png", "1002");
    write(project + "/assets/mat/shared/noise.png", "noise");
    write(project + "/assets/mat/shared/defs.mtlx", R"(<?xml version="1.0"?>
<materialx version="1.38">
  <nodegraph name="NG_shared">
    <image name="noise" type="float">
      <input name="file" type="filename" value="noise.png" />
    </image>
  </nodegraph>
</materialx>
)");
    // Its textures by a fileprefix, a UDIM set, one by its full path outside the project,
    // one that isn't there, and a document it includes.
    write(project + "/assets/mat/wood.mtlx", QStringLiteral(R"(<?xml version="1.0"?>
<materialx version="1.38" xmlns:xi="http://www.w3.org/2001/XInclude" fileprefix="tex/">
  <xi:include href="shared/defs.mtlx" />
  <nodegraph name="NG_wood">
    <image name="color" type="color3">
      <input name="file" type="filename" value="wood_color.png" />
      <input name="layer" type="string" value="not_a_file.png" />
    </image>
    <tiledimage name="rough" type="float">
      <input name="file" type="filename" value="rough.&lt;UDIM&gt;.png" />
    </tiledimage>
    <image name="sky" type="color3" fileprefix="">
      <input name="file" type="filename" value="%1/hdri/sky.exr" />
    </image>
    <image name="gone" type="color3">
      <input name="file" type="filename" value="gone.png" />
    </image>
  </nodegraph>
</materialx>
)")
                                                 .arg(library)
                                                 .toUtf8());
    write(project + "/shots/sh010/tex/label.png", "label");
    write(project + "/assets/prop.usda", QStringLiteral(R"(#usda 1.0
(
    defaultPrim = "Prop"
)

def Xform "Prop"
{
    string lut = "%1/lut/show.cube"
    string note = "see the readme.txt of the show"
    string version = "v1.2"
}
)")
                                             .arg(library)
                                             .toUtf8());
    // The document is no layer of the stage here: an asset, as a renderer's own shader
    // names it.
    write(project + "/shots/sh010/shot.usda", R"(#usda 1.0
def Xform "World"
{
    asset material = @../../assets/mat/wood.mtlx@
    string label = "./tex/label.png"
    string comment = "tex/label"

    def Xform "Prop" (
        references = @../../assets/prop.usda@
    )
    {
    }
}
)");
    const UsdStageRefPtr stage = UsdStage::Open((project + "/shots/sh010/shot.usda").toStdString());
    CHECK(stage, "the shot opens");
    if (!stage) return;

    PackageOptions options;
    options.packageRoot = project;
    const PackagePlan plan = usdcc::usd::scanPackage(stage, options);
    CHECK(plan.ok(), "scanned: %s", qPrintable(plan.error));
    QStringList dests;
    for (const PackageFile& file : plan.files) dests << file.dest;
    const QString all = dests.join("; ");
    const auto has = [&plan](const char* dest) { return findDest(plan, dest) != nullptr; };
    CHECK(has("resources/assets/mat/wood.mtlx") && has("resources/assets/mat/tex/wood_color.png"),
          "the document, and its texture behind the fileprefix: %s", qPrintable(all));
    CHECK(has("resources/assets/mat/tex/rough.1001.png") && has("resources/assets/mat/tex/rough.1002.png"), "the tiles of its UDIM set");
    CHECK(has("resources/assets/mat/shared/defs.mtlx") && has("resources/assets/mat/shared/noise.png"),
          "the document it includes, and what that one names");
    CHECK(findExternal(plan, "library/hdri/sky.exr"), "a texture by its full path, outside the root: %s", qPrintable(all));
    CHECK(!all.contains("not_a_file"), "no string of the document");
    CHECK(plan.missing().join("; ").contains("gone.png"), "a texture that isn't there is missing: %s", qPrintable(plan.missing().join("; ")));
    const PackageFile* noise = findDest(plan, "resources/assets/mat/shared/noise.png");
    CHECK(noise && noise->foundIn == "defs.mtlx", "and the file says what names it: %s", noise ? qPrintable(noise->foundIn) : "");

    // The string attributes that are files, and none of the others.
    CHECK(has("resources/shots/sh010/tex/label.png") && findExternal(plan, "library/lut/show.cube"),
          "a relative and a full path in string attributes: %s", qPrintable(all));
    const PackageFile* label = findDest(plan, "resources/shots/sh010/tex/label.png");
    CHECK(label && label->foundIn.contains("string"), "named by a string attribute: %s", label ? qPrintable(label->foundIn) : "");
    CHECK(!all.contains("readme") && plan.missing().size() == 1, "a sentence and a version are no paths: %s", qPrintable(all));
    const QString warnings = plan.warnings.join("; ");
    CHECK(warnings.contains("2 string attribute"), "the scan says that strings are rewritten: %s", qPrintable(warnings));
    CHECK(warnings.contains("wood.mtlx") && warnings.contains("1 path"), "and that the document's full path is lost: %s", qPrintable(warnings));

    const QString folder = dir.filePath("out/package");
    const usdcc::usd::PackageResult result = usdcc::usd::writePackage(plan, folder);
    CHECK(result.ok, "written: %s", qPrintable(result.error));
    const QStringList problems = usdcc::usd::checkPackage(folder);
    CHECK(problems.isEmpty(), "everything resolves inside it: %s", qPrintable(problems.join("; ")));
    CHECK(read(folder + "/resources/assets/mat/wood.mtlx") == read(project + "/assets/mat/wood.mtlx"), "the document is copied as it is");
    CHECK(read(folder + "/resources/assets/mat/shared/noise.png") == "noise", "with what it names beside it");

    // The strings lead to their files from the layers' new places.
    const UsdStageRefPtr packaged = UsdStage::Open((folder + "/shot.usda").toStdString());
    CHECK(packaged, "the package opens");
    if (!packaged) return;
    std::string text;
    packaged->GetPrimAtPath(SdfPath("/World")).GetAttribute(TfToken("label")).Get(&text);
    CHECK(text == "./resources/shots/sh010/tex/label.png" && read(folder + "/" + QString::fromStdString(text)) == "label",
          "the root layer's string follows the layer to the top: %s", text.c_str());
    packaged->GetPrimAtPath(SdfPath("/World/Prop")).GetAttribute(TfToken("lut")).Get(&text);
    CHECK(QString::fromStdString(text).startsWith("../_external/") && read(folder + "/resources/assets/" + QString::fromStdString(text)) == "lut",
          "a full path becomes one relative to its layer: %s", text.c_str());
    packaged->GetPrimAtPath(SdfPath("/World")).GetAttribute(TfToken("comment")).Get(&text);
    CHECK(text == "tex/label", "a string that is no file is left alone: %s", text.c_str());
    packaged->GetPrimAtPath(SdfPath("/World/Prop")).GetAttribute(TfToken("note")).Get(&text);
    CHECK(text == "see the readme.txt of the show", "so is a sentence: %s", text.c_str());
}
