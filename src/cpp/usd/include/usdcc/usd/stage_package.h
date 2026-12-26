#pragma once

// File > Package Stage... (docs/in-progress/STAGE_PACKAGE.md): a stage and every file it uses,
// written into a folder, a .zip or a .usdz, on disk or on a server, that opens on another machine
// with nothing else.
//
// - scanPackage() finds the files and where each goes, and writes nothing (§6.1).
// - writePackage() writes them into a temporary sibling of the destination and renames it
//   when done, so that a cancel or a failure leaves no half package.
// - checkPackage() opens a package with no search paths and says what doesn't resolve
//   inside it.
//
// A .usdz (§3, §7) always has the stage on top, holds no package.json, and is 4 GB at most.
// A .zip is the folder in one file, unpacked before it opens. A flattened package (§3) is the
// stage as it is composed, in one .usdc on top of the files it uses.
//
// Beyond the asset paths OpenUSD follows, the scan reads the MaterialX documents it finds for
// their textures and includes, and takes a string attribute whose value is a file that is
// there for a path to it (§7).

#include "usdcc/core/export.h"

#include <pxr/usd/ar/resolverContext.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/stage.h>

#include <QList>
#include <QString>
#include <QStringList>

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace usdcc::usd {

// The options of §4 and §6.2.
struct USDCC_USD_UI_API PackageOptions {
    enum class Layout {
        StageOnTop,   // the root layer on top, everything else under resources/ (§4.1)
        KeepProject,  // every file where it is below the package root (§4.2)
    };
    Layout layout = Layout::StageOnTop;
    enum class Container {
        Folder,  // a folder with package.json in it
        Usdz,    // one .usdz file: Stage on top whatever `layout` says, no package.json (§4.3)
        Zip,     // the folder in one .zip file, package.json and all
    };
    Container container = Container::Folder;
    enum class Content {
        AsAuthored,  // the layers as they are, every arc and variant kept
        // The composed stage in one .usdc: Stage on top whatever `layout` says. What isn't
        // loaded isn't in it; what the session layer says is.
        Flattened,
    };
    Content content = Content::AsAuthored;
    bool nameItStage = false;        // the root layer as stage.usd; Stage on top only
    bool hideOriginalPaths = false;  // _external/0/, _external/1/... (§4.3)
    bool stopOnMissing = false;      // false: a missing file is listed and skipped
    // A folder above the one found, holding the root layer; empty: the one found (§4.3).
    QString packageRoot;
};

// One file of the package, as the scan finds it.
struct USDCC_USD_UI_API PackageFile {
    enum class Kind {
        Layer,    // a layer whose asset paths may be rewritten
        Asset,    // copied as it is: a texture, a volume, a package (.usdz)
        Missing,  // doesn't resolve: nothing is copied, paths to it still point at `dest`
    };
    Kind kind = Kind::Asset;
    QString source;    // where it is: a path on disk, a URL, or what didn't resolve
    QString dest;      // its path in the package, with `/`
    qint64 size = -1;  // -1: not known (a server's file, a missing one)
    bool remote = false;     // read through a resolver
    bool outside = false;    // outside the package root: under _external/
    QString renamed;         // why its name in the package isn't its own; empty: it is
    bool isRoot = false;     // the stage's root layer
    bool notForUsdz = false;  // of a type a .usdz may not hold (§7); set for that container only
    // What names it when no asset path does: the MaterialX document's name, or "a string
    // attribute". Empty: an asset path does.
    QString foundIn;
};

// What scanPackage() found. The layers are held, so that unsaved edits are written as
// they are in memory.
struct USDCC_USD_UI_API PackagePlan {
    PackageOptions options;
    QString packageRoot;  // the folder on disk whose structure the package keeps; may be empty
    QString stage;        // the root layer's `dest`
    QList<PackageFile> files;
    QStringList warnings;  // what the package may lack: an expression baked, a format not rewritten
    QString error;         // why there is no package; empty: there can be one

    // Everything the scan resolved, for writePackage(): an anchored asset path as the
    // layers name it, and the `dest` it goes to.
    std::map<std::string, QString> destOfAnchored;
    // Per `dest`: the layer to write, or the resolved path of the file to copy.
    std::map<QString, PXR_NS::SdfLayerRefPtr> layers;
    std::map<QString, std::string> resolved;
    // Per layer's `dest`: its string attributes whose value is the path of a packaged file.
    std::map<QString, std::vector<PXR_NS::SdfPath>> pathStrings;
    // The stage's resolver context, bound while the files are read.
    PXR_NS::ArResolverContext context;

    bool ok() const { return error.isEmpty(); }
    int fileCount() const;  // what will be written, missing files left out
    qint64 bytes() const;   // of the files whose size is known
    QStringList missing() const;
    QStringList missingDests() const;  // where in the package the missing files would be
};

// Finds what `stage` uses (UsdUtilsComputeAllDependencies, under the stage's resolver
// context) and where each file goes. Reads files and asks servers whether files are
// there, but writes nothing. Slow: for a worker, with the layers left alone meanwhile.
USDCC_USD_UI_API PackagePlan scanPackage(const PXR_NS::UsdStageRefPtr& stage, const PackageOptions& options = {});

// Called as files are written: the bytes written so far, of `total`, and the `dest` of the
// file being written. False cancels.
using PackageProgress = std::function<bool(qint64 done, qint64 total, const QString& dest)>;

struct USDCC_USD_UI_API PackageResult {
    bool ok = false;
    bool cancelled = false;
    QString error;
    QString folder;      // the package: its folder, or the .usdz
    QString stage;       // what opens it: the root layer in the folder, or the .usdz
    int files = 0;       // written
    qint64 bytes = 0;    // written
    QStringList warnings;
};

// Writes `plan` into `destination`, a folder that mustn't exist unless `overwrite`. On disk
// the package is made in a temporary sibling folder and renamed into place at the end. On a
// server (webdav://, usdcc://, s3://) it is made on disk and then uploaded through the
// resolvers, package.json last: one that stops halfway leaves files without it. There,
// `overwrite` replaces the files of the same names and leaves the others.
//
// For a .usdz, `destination` is the file, its name ending in .usdz. The root layer is its
// first file, and nothing in it is compressed. On a server it is one upload. A .zip, its
// name ending in .zip, likewise: the folder's files at its top, package.json among them.
USDCC_USD_UI_API PackageResult writePackage(const PackagePlan& plan, const QString& destination, bool overwrite = false,
                                            const PackageProgress& progress = {});

// What of the package at `package` (a folder, a .zip or a .usdz) doesn't open from inside
// it: its stage opened with no search paths (on a server, with the server's own context),
// every file it uses resolved, each one found outside the package or not at all named. The
// missing files that package.json lists are left out, and those of `missing`
// (PackagePlan::missingDests()), for a .usdz, which has no package.json. Empty: none.
// A .zip is unpacked into a temporary folder for it, and only what asset paths name is
// checked: not what a MaterialX document or a string attribute does.
USDCC_USD_UI_API QStringList checkPackage(const QString& package, const QStringList& missing = {});

// Whether a .usdz may hold a file of this name (§7): a USD layer, png, jpg, exr, avif or
// audio, as OpenUSD's own check of a package has it.
USDCC_USD_UI_API bool allowedInUsdz(const QString& name);

// A file name that is safe on every target (docs/in-progress/STAGE_PACKAGE.md §5): NFC, no
// character or name that Windows refuses, no trailing dot or space. `<UDIM>` is kept.
USDCC_USD_UI_API QString safePackageName(const QString& name);

}  // namespace usdcc::usd
