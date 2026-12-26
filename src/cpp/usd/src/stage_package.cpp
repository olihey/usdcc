#include "usdcc/usd/stage_package.h"

#include "usdcc/core/qt_text.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/zip_archive.h"

#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/defaultResolverContext.h>
#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/ar/writableAsset.h>
#include <pxr/base/tf/errorMark.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/attributeSpec.h>
#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/layerUtils.h>
#include <pxr/usd/sdf/usdFileFormat.h>
#include <pxr/usd/sdf/zipFile.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usdUtils/dependencies.h>

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMap>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryDir>
#include <QXmlStreamReader>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>

#if defined(__APPLE__)
#include <fcntl.h>
#include <sys/clonefile.h>
#include <sys/param.h>
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

namespace {

using usdcc::core::qs;

const QString kPackageJson = QStringLiteral("package.json");
const QString kResources = QStringLiteral("resources/");
const QString kExternal = QStringLiteral("_external/");
const QString kUdim = QStringLiteral("<UDIM>");
// What OpenUSD's zip writer takes: the size of one file, and of the whole archive (Zip32).
constexpr qint64 kUsdzLimit = std::numeric_limits<std::uint32_t>::max();

// What the key of a flattened stage's root ends in: the root layer's own, which is no file
// of the package, with this behind it.
const QString kFlattenedMark = QStringLiteral("#flattened");

bool isUsdzName(const QString& path) { return path.endsWith(QLatin1String(".usdz"), Qt::CaseInsensitive); }
bool isZipName(const QString& path) { return path.endsWith(QLatin1String(".zip"), Qt::CaseInsensitive); }

bool isRemote(const std::string& path) {
    const size_t colon = path.find("://");
    return colon != std::string::npos && colon >= 2;  // a drive letter isn't a scheme
}

bool isAbsolute(const std::string& path) {
    if (path.empty() || isRemote(path)) return false;
    if (path[0] == '/' || path[0] == '\\') return true;
    return path.size() > 2 && path[1] == ':' && (path[2] == '/' || path[2] == '\\');
}

// An existing file or folder as the disk names it: the case of every name, links resolved.
// Empty when it can't be asked.
QString finalPath(const QString& existing) {
#if defined(__APPLE__)
    const int fd = ::open(QFile::encodeName(existing).constData(), O_RDONLY);
    if (fd < 0) return {};
    char buffer[MAXPATHLEN];
    const bool ok = fcntl(fd, F_GETPATH, buffer) != -1;
    ::close(fd);
    return ok ? QFile::decodeName(buffer) : QString();
#elif defined(_WIN32)
    const std::wstring native = QDir::toNativeSeparators(existing).toStdWString();
    const HANDLE handle = CreateFileW(native.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                      OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return {};
    std::wstring buffer(32768, L'\0');
    const DWORD n = GetFinalPathNameByHandleW(handle, buffer.data(), DWORD(buffer.size()), FILE_NAME_NORMALIZED);
    CloseHandle(handle);
    if (n == 0 || n >= buffer.size()) return {};
    QString path = QString::fromWCharArray(buffer.data(), int(n));
    if (path.startsWith(QLatin1String("\\\\?\\UNC\\"))) {
        path = QStringLiteral("\\\\") + path.mid(8);
    } else if (path.startsWith(QLatin1String("\\\\?\\"))) {
        path = path.mid(4);
    }
    return QDir::fromNativeSeparators(path);
#else
    return QFileInfo(existing).canonicalFilePath();
#endif
}

// `path` as the disk names it (finalPath()); for one that doesn't exist, its nearest
// folder that does, and the rest as given. Two names of one file give the same path.
QString onDiskPath(const QString& path) {
    QString existing = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    QString rest;
    while (!QFileInfo::exists(existing)) {
        const QString up = QFileInfo(existing).path();
        if (up == existing || up.isEmpty()) return QDir::cleanPath(path);
        rest = QFileInfo(existing).fileName() + (rest.isEmpty() ? QString() : QLatin1Char('/') + rest);
        existing = up;
    }
    QString real = finalPath(existing);
    if (real.isEmpty()) real = existing;
    return rest.isEmpty() ? real : QDir::cleanPath(real + QLatin1Char('/') + rest);
}

// `path` below `base`, with `/`; empty when it isn't below it.
QString relativeTo(const QString& base, const QString& path) {
    if (base.isEmpty()) return {};
    if (base == QLatin1String("/")) return path.startsWith(QLatin1Char('/')) ? path.mid(1) : QString();
    if (!path.startsWith(base + QLatin1Char('/'))) return {};
    return path.mid(base.size() + 1);
}

// The deepest folder that holds every one of `paths`; empty when there is none, as for
// files on two drives.
QString commonFolder(const QStringList& paths) {
    QString base;
    for (const QString& path : paths) {
        const QString folder = QFileInfo(path).path();
        if (base.isEmpty()) {
            base = folder;
            continue;
        }
        while (base != folder && !folder.startsWith(base == QLatin1String("/") ? base : base + QLatin1Char('/'))) {
            const QString up = QFileInfo(base).path();
            if (up == base || up.isEmpty() || up == QLatin1String(".")) return {};
            base = up;
        }
    }
    return base;
}

// Whether `folder` is too high to be a package root: a drive, a folder right below one
// (/Users, /Volumes, C:/Users) or the home folder or above it, which would put a user's
// whole disk into the package's structure.
bool tooHigh(const QString& folder) {
    if (folder.isEmpty()) return true;
    const QStringList parts = folder.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    qsizetype depth = parts.size();
    if (!parts.isEmpty() && parts.first().endsWith(QLatin1Char(':'))) --depth;
    if (depth < 2) return true;
    const QString home = onDiskPath(QDir::homePath());
    return home == folder || home.startsWith(folder + QLatin1Char('/'));
}

// A full path without its drive or its leading slashes, for its place under _external/.
QString withoutRoot(const QString& path) {
    QString rest = path;
    if (rest.size() > 1 && rest[1] == QLatin1Char(':')) rest = rest.mid(2);
    while (rest.startsWith(QLatin1Char('/'))) rest = rest.mid(1);
    return rest;
}

// A URL's place under _external/: its scheme, then its server and path.
QString urlPlace(const QString& url) {
    QString rest = url.section(QLatin1Char('?'), 0, 0).section(QLatin1Char('#'), 0, 0);
    const qsizetype colon = rest.indexOf(QLatin1String("://"));
    return rest.left(colon) + QLatin1Char('/') + rest.mid(colon + 3);
}

QString parentOf(const QString& path) {
    const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
    return slash < 0 ? QString() : path.left(slash);
}

QString nameOf(const QString& path) { return path.mid(path.lastIndexOf(QLatin1Char('/')) + 1); }

QString safeRel(const QString& rel) {
    QStringList parts = rel.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (QString& part : parts) part = safePackageName(part);
    return parts.join(QLatin1Char('/'));
}

// `to` written relative to the folder `from`, both paths in the package: "./" or "../" in
// front, so that no resolver takes it for a search path.
QString relativePath(const QString& from, const QString& to) {
    const QStringList a = from.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    const QStringList b = to.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    qsizetype common = 0;
    while (common < a.size() && common < b.size() - 1 && a[common] == b[common]) ++common;
    QString path;
    for (qsizetype i = common; i < a.size(); ++i) path += QStringLiteral("../");
    path += b.mid(common).join(QLatin1Char('/'));
    return path.startsWith(QLatin1String("../")) ? path : QStringLiteral("./") + path;
}

// What the scan knows of one file, by its key: the path on disk as the disk names it, or a
// server's URL as the UI shows it.
struct Found {
    PackageFile::Kind kind = PackageFile::Kind::Asset;
    std::string resolved;  // to read it by; empty for a missing file
    QString key;
    bool remote = false;
    bool caseFixed = false;  // a layer names it in another case than the disk's
    qint64 size = -1;
    SdfLayerRefPtr layer;
    QString foundIn;  // PackageFile::foundIn
};

// What a layer's anchored asset path points at: a file by its key, inside a package or not.
struct Target {
    QString key;
    QString inner;  // the path inside a package (.usdz), with its brackets
};

struct Collector {
    QHash<QString, Found> found;
    std::map<std::string, Target> targets;  // by anchored path, format arguments left out
    // An anchored UDIM or clip template: the key of its folder and its file name.
    std::map<std::string, std::pair<QString, QString>> templates;
    QStringList warnings;
    // What names the files recorded from here on, when it is no asset path (§7).
    QString via;

    // Records the file at `anchored`, which a layer names, and returns its key. A server's
    // file that doesn't resolve is left as the layer names it, and has no key.
    QString record(const std::string& anchored) {
        std::string file;
        SdfLayer::FileFormatArguments args;
        SdfLayer::SplitIdentifier(anchored, &file, &args);
        if (file.empty()) return {};
        if (const auto known = targets.find(file); known != targets.end()) return known->second.key;
        Target target;
        std::string outer = file;
        if (ArIsPackageRelativePath(file)) {
            const auto split = ArSplitPackageRelativePathOuter(file);
            outer = split.first;
            target.inner = QLatin1Char('[') + qs(split.second) + QLatin1Char(']');
        }
        const ArResolvedPath resolved = ArGetResolver().Resolve(outer);
        if (resolved.empty() && isRemote(outer)) return {};
        Found f;
        f.foundIn = via;
        f.remote = isRemote(resolved.empty() ? outer : resolved.GetPathString());
        if (resolved.empty()) {
            f.kind = PackageFile::Kind::Missing;
            f.key = onDiskPath(qs(outer));
        } else {
            f.resolved = resolved.GetPathString();
            f.key = f.remote ? qs(displayAssetPath(f.resolved)) : onDiskPath(qs(f.resolved));
            if (!f.remote) {
                f.size = QFileInfo(f.key).size();
                const QString named = QFileInfo(qs(outer)).fileName();
                f.caseFixed = named != nameOf(f.key) && named.compare(nameOf(f.key), Qt::CaseInsensitive) == 0;
            }
        }
        target.key = f.key;
        targets[file] = target;
        auto it = found.find(f.key);
        if (it == found.end()) {
            found.insert(f.key, f);
        } else if (f.caseFixed) {
            it->caseFixed = true;
        }
        return f.key;
    }

    // For UsdUtilsComputeAllDependencies: records every path a layer names, as it is
    // anchored to that layer.
    UsdUtilsDependencyInfo look(const SdfLayerHandle& layer, const UsdUtilsDependencyInfo& info) {
        const std::string& path = info.GetAssetPath();
        if (!layer || path.empty()) return info;
        // A package is taken whole, and what is in it isn't changed.
        if (layer->GetFileFormat()->IsPackage() || ArIsPackageRelativePath(layer->GetIdentifier())) return info;
        if (!info.GetRawAssetPath().empty() && info.GetRawAssetPath() != path) {
            warnings << QObject::tr("%1: the expression %2 is written as it evaluates here, %3")
                            .arg(qs(layer->GetDisplayName()), qs(info.GetRawAssetPath()), qs(path));
        }
        const std::string anchored = SdfComputeAssetPathRelativeToLayer(layer, path);
        if (!info.GetDependencies().empty() || path.find("<UDIM>") != std::string::npos) {
            // A UDIM set or a clip template: its files, and its folder for the path itself.
            const QString file = qs(SdfLayer::SplitIdentifier(anchored).first);
            const QString folder = parentOf(QDir::fromNativeSeparators(file));
            templates[SdfLayer::SplitIdentifier(anchored).first] = {
                isRemote(folder.toStdString()) ? folder : onDiskPath(folder), nameOf(QDir::fromNativeSeparators(file))};
            for (const std::string& dependency : info.GetDependencies()) {
                record(SdfComputeAssetPathRelativeToLayer(layer, dependency));
            }
            return info;
        }
        record(anchored);
        return info;
    }

    // The key of a layer that the walk opened, or of the package it is in.
    QString keyOfLayer(const SdfLayerRefPtr& layer) {
        std::string path = layer->GetResolvedPath().GetPathString();
        if (path.empty()) path = layer->GetIdentifier();
        if (ArIsPackageRelativePath(path)) path = ArSplitPackageRelativePathOuter(path).first;
        return isRemote(path) ? qs(displayAssetPath(path)) : onDiskPath(qs(path));
    }
};

// Whether `text`, a string attribute's value, has the form of a path to a file: one line,
// an extension, none of the characters a file's name can't have.
bool pathLike(const std::string& text) {
    if (text.empty() || text.size() > 1024) return false;
    if (text.find_first_of("\n\r\t<>|\"*?") != std::string::npos) return false;
    const size_t slash = text.find_last_of("/\\");
    const size_t dot = text.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= text.size()) return false;
    return slash == std::string::npos || dot > slash + 1;
}

// The string attributes of `layer` whose value is the path of a file that is there, each
// file recorded (§7). A relative one is taken from the layer's folder, as an asset path is;
// a layer in memory, as a flattened stage, has none, and only its full paths count.
std::vector<SdfPath> lookIntoStrings(Collector* collector, const SdfLayerRefPtr& layer) {
    std::vector<SdfPath> paths;
    const bool anonymous = layer->IsAnonymous();
    const bool onServer = isRemote(layer->GetIdentifier());
    layer->Traverse(SdfPath::AbsoluteRootPath(), [&](const SdfPath& path) {
        if (!path.IsPropertyPath()) return;
        const SdfAttributeSpecHandle attribute = layer->GetAttributeAtPath(path);
        if (!attribute || attribute->GetTypeName() != SdfValueTypeNames->String) return;
        const VtValue value = attribute->GetDefaultValue();
        if (!value.IsHolding<std::string>()) return;
        const std::string& text = value.UncheckedGet<std::string>();
        if (!pathLike(text)) return;
        const bool full = isRemote(text) || isAbsolute(text);
        if (anonymous && !full) return;
        // Asking a server about every string with a dot in it would take long.
        if (onServer && !full && text.find('/') == std::string::npos) return;
        const std::string anchored = full ? text : SdfComputeAssetPathRelativeToLayer(layer, text);
        if (!isRemote(anchored) && !isAbsolute(anchored)) return;
        const std::string resolved = ArGetResolver().Resolve(anchored).GetPathString();
        if (resolved.empty() || (!isRemote(resolved) && !QFileInfo(qs(resolved)).isFile())) return;
        if (!collector->record(anchored).isEmpty()) paths.push_back(path);
    });
    return paths;
}

// A path that a MaterialX document names: the document's key, the path as it is written
// there (its fileprefix in front), and the key of the file it leads to.
struct MtlxUse {
    QString document;
    QString authored;
    QString file;
};

// Reads the MaterialX document `document` for the files it names (§7): the documents it
// includes, and every value of type filename, with the fileprefix of the elements around
// it in front. A relative path is taken from the document's folder. An include that isn't
// there is left out: MaterialX finds its libraries by a search path. The keys of the
// included documents are returned, to be read in turn.
QStringList lookIntoMtlx(Collector* collector, const Found& document, QList<MtlxUse>* uses) {
    QStringList included;
    const std::shared_ptr<ArAsset> asset = ArGetResolver().OpenAsset(ArResolvedPath(document.resolved));
    const std::shared_ptr<const char> buffer = asset ? asset->GetBuffer() : nullptr;
    if (!buffer) return included;
    const QString folder = parentOf(document.key);
    const auto record = [&](const QString& authored, const std::string& anchored, bool include) {
        if (include && ArGetResolver().Resolve(anchored).empty()) return;
        const QString key = collector->record(anchored);
        if (key.isEmpty()) return;
        *uses << MtlxUse{document.key, authored, key};
        if (include && key.endsWith(QLatin1String(".mtlx"), Qt::CaseInsensitive)) included << key;
    };
    QXmlStreamReader xml(QByteArray::fromRawData(buffer.get(), qsizetype(asset->GetSize())));
    // An include is found by its name alone, whether its prefix is declared or not.
    xml.setNamespaceProcessing(false);
    QStringList prefixes;
    while (!xml.atEnd()) {
        const QXmlStreamReader::TokenType token = xml.readNext();
        if (token == QXmlStreamReader::EndElement) {
            if (!prefixes.isEmpty()) prefixes.removeLast();
            continue;
        }
        if (token != QXmlStreamReader::StartElement) continue;
        const QXmlStreamAttributes attributes = xml.attributes();
        QString prefix = prefixes.isEmpty() ? QString() : prefixes.last();
        if (attributes.hasAttribute(QLatin1String("fileprefix"))) prefix = attributes.value(QLatin1String("fileprefix")).toString();
        prefixes << prefix;
        const bool include = xml.qualifiedName() == QLatin1String("xi:include");
        QString authored;
        if (include) {
            authored = attributes.value(QLatin1String("href")).toString();
        } else if (attributes.value(QLatin1String("type")) == QLatin1String("filename")) {
            const QString value = attributes.value(QLatin1String("value")).toString();
            if (!value.isEmpty()) authored = prefix + value;
        }
        authored.replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (authored.isEmpty()) continue;
        const bool full = isRemote(authored.toStdString()) || isAbsolute(authored.toStdString());
        const QString anchored =
            full ? authored : (document.remote ? folder + QLatin1Char('/') + authored : QDir::cleanPath(folder + QLatin1Char('/') + authored));
        if (!anchored.contains(kUdim)) {
            record(authored, anchored.toStdString(), include);
            continue;
        }
        // A UDIM set: the tiles that are there, which only a folder on disk can list.
        if (isRemote(anchored.toStdString())) continue;
        const QFileInfo pattern(anchored);
        const QString tiles = QString(pattern.fileName()).replace(kUdim, QStringLiteral("[0-9][0-9][0-9][0-9]"));
        const qsizetype at = pattern.fileName().indexOf(kUdim);
        for (const QString& tile : QDir(pattern.path()).entryList({tiles}, QDir::Files, QDir::Name)) {
            record(QString(authored).replace(kUdim, tile.mid(at, 4)), (pattern.path() + QLatin1Char('/') + tile).toStdString(), false);
        }
    }
    return included;
}

// Copies the file at `resolved` (a path on disk, or a server's resolved path) to
// `target`. The bytes copied, or -1.
qint64 copyFile(const std::string& resolved, bool remote, const QString& target) {
    if (!remote) {
        const QString source = qs(resolved);
#if defined(__APPLE__)
        // A clone on APFS: no space taken until one of them changes.
        if (clonefile(QFile::encodeName(source).constData(), QFile::encodeName(target).constData(), 0) == 0) {
            return QFileInfo(target).size();
        }
#endif
        return QFile::copy(source, target) ? QFileInfo(target).size() : -1;
    }
    const std::shared_ptr<ArAsset> asset = ArGetResolver().OpenAsset(ArResolvedPath(resolved));
    if (!asset) return -1;
    const std::shared_ptr<const char> buffer = asset->GetBuffer();
    if (!buffer && asset->GetSize() > 0) return -1;
    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly)) return -1;
    file.write(buffer.get(), qint64(asset->GetSize()));
    return file.commit() ? qint64(asset->GetSize()) : -1;
}

QString kindName(PackageFile::Kind kind) {
    switch (kind) {
        case PackageFile::Kind::Layer: return QStringLiteral("layer");
        case PackageFile::Kind::Asset: return QStringLiteral("asset");
        case PackageFile::Kind::Missing: return QStringLiteral("missing");
    }
    return {};
}

}  // namespace

QString safePackageName(const QString& name) {
    // The UDIM token stands in as one character of private use while the name is made safe.
    const QChar token(0xE000);
    QString safe = QString(name).replace(kUdim, token).normalized(QString::NormalizationForm_C);
    static const QString refused = QStringLiteral("<>:\"|?*\\");
    for (QChar& c : safe) {
        if (c.unicode() < 32 || refused.contains(c)) c = QLatin1Char('_');
    }
    while (safe.endsWith(QLatin1Char('.')) || safe.endsWith(QLatin1Char(' '))) safe.chop(1);
    if (safe.isEmpty()) return QStringLiteral("_");
    static const QSet<QString> reserved = {
        QStringLiteral("CON"), QStringLiteral("PRN"), QStringLiteral("AUX"), QStringLiteral("NUL"),
        QStringLiteral("COM1"), QStringLiteral("COM2"), QStringLiteral("COM3"), QStringLiteral("COM4"),
        QStringLiteral("COM5"), QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
        QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"), QStringLiteral("LPT3"),
        QStringLiteral("LPT4"), QStringLiteral("LPT5"), QStringLiteral("LPT6"), QStringLiteral("LPT7"),
        QStringLiteral("LPT8"), QStringLiteral("LPT9")};
    const qsizetype dot = safe.indexOf(QLatin1Char('.'));
    const QString stem = dot < 0 ? safe : safe.left(dot);
    if (reserved.contains(stem.toUpper())) safe = stem + QLatin1Char('_') + (dot < 0 ? QString() : safe.mid(dot));
    return safe.replace(token, kUdim);
}

bool allowedInUsdz(const QString& name) {
    // The list of OpenUSD's FileExtensionValidator, which usdchecker runs on a package.
    static const QSet<QString> allowed = {
        QStringLiteral("usd"), QStringLiteral("usda"), QStringLiteral("usdc"), QStringLiteral("usdz"),
        QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("exr"),
        QStringLiteral("avif"), QStringLiteral("m4a"), QStringLiteral("mp3"), QStringLiteral("wav")};
    return allowed.contains(QFileInfo(name).suffix().toLower());
}

int PackagePlan::fileCount() const {
    return int(std::count_if(files.begin(), files.end(), [](const PackageFile& f) { return f.kind != PackageFile::Kind::Missing; }));
}

qint64 PackagePlan::bytes() const {
    qint64 total = 0;
    for (const PackageFile& file : files) {
        if (file.kind != PackageFile::Kind::Missing && file.size > 0) total += file.size;
    }
    return total;
}

QStringList PackagePlan::missing() const {
    QStringList paths;
    for (const PackageFile& file : files) {
        if (file.kind == PackageFile::Kind::Missing) paths << file.source;
    }
    return paths;
}

QStringList PackagePlan::missingDests() const {
    QStringList dests;
    for (const PackageFile& file : files) {
        if (file.kind == PackageFile::Kind::Missing) dests << file.dest;
    }
    return dests;
}

PackagePlan scanPackage(const UsdStageRefPtr& stage, const PackageOptions& asked) {
    PackagePlan plan;
    plan.options = asked;
    // A .usdz opens as one file, its root layer first: the stage is on top (§4.3).
    const bool usdz = asked.container == PackageOptions::Container::Usdz;
    // A flattened stage too: one layer, and what it uses below it (§4.1).
    const bool flattened = asked.content == PackageOptions::Content::Flattened;
    if (usdz || flattened) plan.options.layout = PackageOptions::Layout::StageOnTop;
    const PackageOptions& options = plan.options;
    if (!stage) {
        plan.error = QObject::tr("There is no stage");
        return plan;
    }
    const SdfLayerHandle root = stage->GetRootLayer();
    if (root->IsAnonymous()) {
        plan.error = QObject::tr("The stage hasn't been saved");
        return plan;
    }
    plan.context = stage->GetPathResolverContext();

    // --- What the stage uses ---
    Collector collector;
    std::vector<SdfLayerRefPtr> layers;
    std::vector<std::string> assets;
    std::vector<std::string> unresolved;
    QString rootKey;
    // What the deeper look finds (§7): per layer's key its string attributes that are paths,
    // and the paths of the MaterialX documents.
    std::map<QString, std::vector<SdfPath>> pathStrings;
    QList<MtlxUse> mtlxUses;
    {
        ArResolverContextBinder binder(plan.context);
        SdfLayerRefPtr walked(root);
        if (flattened) {
            // The stage as it is composed, its asset paths made full ones. It is no file: its
            // key is the root layer's with a mark, which names and places it.
            const SdfLayerRefPtr flat = stage->Flatten(/*addSourceFileComment=*/false);
            if (!flat) {
                plan.error = QObject::tr("The stage couldn't be flattened");
                return plan;
            }
            Found f;
            f.kind = PackageFile::Kind::Layer;
            f.key = collector.keyOfLayer(SdfLayerRefPtr(root)) + kFlattenedMark;
            f.remote = isRemote(f.key.toStdString());
            f.layer = flat;
            rootKey = f.key;
            collector.found.insert(f.key, f);
            walked = flat;
            int unloaded = 0;
            for (const UsdPrim& prim : stage->TraverseAll()) {
                if (prim.HasAuthoredPayloads() && !prim.IsLoaded()) ++unloaded;
            }
            if (unloaded) {
                collector.warnings << QObject::tr("%n prim(s) with a payload aren't loaded: what they bring isn't in a flattened package",
                                                  nullptr, unloaded);
            }
        } else {
            collector.record(root->GetIdentifier());
            rootKey = collector.keyOfLayer(SdfLayerRefPtr(root));
        }
        UsdUtilsComputeAllDependencies(
            SdfAssetPath(walked->GetIdentifier()), &layers, &assets, &unresolved,
            [&collector](const SdfLayerHandle& layer, const UsdUtilsDependencyInfo& info) { return collector.look(layer, info); });
        for (const SdfLayerRefPtr& layer : layers) {
            if (!layer || layer->IsAnonymous()) continue;
            const QString key = collector.keyOfLayer(layer);
            auto it = collector.found.find(key);
            if (it == collector.found.end()) {
                // One the walk opened by a path the look didn't see, as a clip's layer.
                collector.record(layer->GetIdentifier());
                it = collector.found.find(key);
                if (it == collector.found.end()) continue;
            }
            const bool packaged = layer->GetFileFormat()->IsPackage() || ArIsPackageRelativePath(layer->GetIdentifier());
            if (packaged) continue;
            it->kind = PackageFile::Kind::Layer;
            it->layer = layer;
        }
        for (const std::string& asset : assets) {
            std::string outer = asset;
            if (ArIsPackageRelativePath(outer)) outer = ArSplitPackageRelativePathOuter(outer).first;
            const QString key = isRemote(outer) ? qs(displayAssetPath(outer)) : onDiskPath(qs(outer));
            if (!collector.found.contains(key)) collector.record(outer);
        }
        // The root layer itself is a layer even when nothing opened it as one (a .usdz root).
        if (auto it = collector.found.find(rootKey); !flattened && it != collector.found.end() && it->kind == PackageFile::Kind::Layer) {
            it->layer = SdfLayerRefPtr(root);
        }

        // --- What OpenUSD doesn't look into (§7) ---
        // The layers first, as they are now: what is recorded here adds to them.
        QList<std::pair<QString, SdfLayerRefPtr>> written;
        for (const Found& f : std::as_const(collector.found)) {
            if (f.kind == PackageFile::Kind::Layer && f.layer && f.layer->GetFileFormat()->SupportsWriting()) written << std::pair(f.key, f.layer);
        }
        collector.via = QObject::tr("a string attribute");
        for (const auto& [key, layer] : std::as_const(written)) {
            std::vector<SdfPath> paths = lookIntoStrings(&collector, layer);
            if (!paths.empty()) pathStrings[key] = std::move(paths);
        }
        QStringList documents;
        for (const Found& f : std::as_const(collector.found)) {
            if (f.key.endsWith(QLatin1String(".mtlx"), Qt::CaseInsensitive)) documents << f.key;
        }
        documents.sort();
        QSet<QString> read;
        while (!documents.isEmpty()) {
            const QString key = documents.takeFirst();
            if (read.contains(key)) continue;
            read.insert(key);
            const Found document = collector.found.value(key);
            if (document.resolved.empty()) continue;
            collector.via = nameOf(key);
            documents << lookIntoMtlx(&collector, document, &mtlxUses);
        }
        collector.via.clear();
    }
    plan.warnings = collector.warnings;
    const bool rootLocal = !isRemote(rootKey.toStdString());

    // --- The package root (§4.3) ---
    QStringList localFiles;
    QStringList localLayers;
    for (const Found& f : std::as_const(collector.found)) {
        // A flattened stage is in memory: no file whose folder the package keeps.
        if (f.remote || f.kind == PackageFile::Kind::Missing || (flattened && f.key == rootKey)) continue;
        localFiles << f.key;
        if (f.kind == PackageFile::Kind::Layer) localLayers << f.key;
    }
    QString base;
    if (!options.packageRoot.isEmpty()) {
        base = onDiskPath(QDir::cleanPath(QFileInfo(options.packageRoot).absoluteFilePath()));
        if (rootLocal && relativeTo(base, rootKey).isEmpty()) {
            plan.error = QObject::tr("The package root %1 doesn't hold the root layer").arg(QDir::toNativeSeparators(base));
            return plan;
        }
    } else {
        base = commonFolder(localFiles);
        if (tooHigh(base)) base = commonFolder(localLayers);
        if (tooHigh(base)) base = rootLocal ? parentOf(rootKey) : QString();
    }
    plan.packageRoot = base;

    // --- Where each file goes (§4, §5) ---
    const bool onTop = options.layout == PackageOptions::Layout::StageOnTop;
    QHash<QString, int> hiddenFolders;
    // The place of a file or folder by its key, before names are claimed.
    const auto placeOf = [&](const QString& key, bool remote, bool* outside) {
        QString rel = remote ? QString() : relativeTo(base, key);
        *outside = rel.isEmpty();
        if (*outside) {
            if (options.hideOriginalPaths) {
                const QString folder = parentOf(key);
                const int n = int(hiddenFolders.value(folder, int(hiddenFolders.size())));
                hiddenFolders.insert(folder, n);
                rel = QString::number(n) + QLatin1Char('/') + nameOf(key);
            } else {
                rel = remote ? urlPlace(key) : withoutRoot(key);
            }
            rel = kExternal + rel;
        }
        rel = safeRel(rel);
        return onTop ? kResources + rel : rel;
    };

    // Names compared ignoring case, as a .zip, S3 and Linux don't but Windows and macOS do;
    // a folder keeps the case it was first claimed in.
    QHash<QString, QString> taken;    // folded dest -> dest
    QHash<QString, QString> folders;  // folded folder -> folder
    const auto claim = [&](QString dest, QString* renamed) {
        QStringList parts = dest.split(QLatin1Char('/'));
        QString prefix;
        for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
            prefix += (i ? QStringLiteral("/") : QString()) + parts[i];
            const QString folded = prefix.toCaseFolded();
            if (const auto it = folders.constFind(folded); it != folders.constEnd()) {
                parts[i] = nameOf(*it);
                prefix = *it;
            } else {
                folders.insert(folded, prefix);
            }
        }
        dest = parts.join(QLatin1Char('/'));
        QString candidate = dest;
        for (int n = 1; taken.contains(candidate.toCaseFolded()); ++n) {
            const QString folder = parentOf(dest);
            const QString name = nameOf(dest);
            const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
            const QString renamedName = (dot <= 0 ? name : name.left(dot)) + QLatin1Char('_') + QString::number(n) +
                                        (dot <= 0 ? QString() : name.mid(dot));
            candidate = folder.isEmpty() ? renamedName : folder + QLatin1Char('/') + renamedName;
        }
        if (candidate != dest && renamed) {
            *renamed = taken.value(dest.toCaseFolded()) == dest
                           ? QObject::tr("another file has its name")
                           : QObject::tr("its name differs only in case from %1's").arg(taken.value(dest.toCaseFolded()));
        }
        taken.insert(candidate.toCaseFolded(), candidate);
        return candidate;
    };
    taken.insert(kPackageJson.toCaseFolded(), kPackageJson);

    // The root layer first, so that it keeps its name; then the rest by key.
    QStringList keys = collector.found.keys();
    std::sort(keys.begin(), keys.end());
    keys.removeOne(rootKey);
    keys.prepend(rootKey);
    QHash<QString, QString> destOfKey;
    for (const QString& key : std::as_const(keys)) {
        const auto it = collector.found.constFind(key);
        if (it == collector.found.constEnd()) continue;
        const Found& f = *it;
        PackageFile file;
        file.kind = f.kind;
        file.size = f.size;
        file.remote = f.remote;
        file.isRoot = key == rootKey;
        file.foundIn = f.foundIn;
        // A flattened stage is shown as made from its root layer.
        const QString shown = flattened && file.isRoot ? key.chopped(kFlattenedMark.size()) : f.key;
        file.source = f.remote || f.kind == PackageFile::Kind::Missing ? shown : QDir::toNativeSeparators(shown);
        QString dest;
        if (file.isRoot && flattened) {
            dest = options.nameItStage ? QStringLiteral("stage.usd")
                                       : safePackageName(QFileInfo(nameOf(shown)).completeBaseName() + QStringLiteral(".usdc"));
        } else if (file.isRoot && onTop) {
            const QString suffix = QFileInfo(nameOf(key)).suffix().toLower();
            dest = options.nameItStage ? (suffix == QLatin1String("usdz") ? QStringLiteral("stage.usdz") : QStringLiteral("stage.usd"))
                                       : safePackageName(nameOf(key));
        } else {
            dest = placeOf(key, f.remote, &file.outside);
        }
        file.dest = claim(dest, &file.renamed);
        if (file.renamed.isEmpty() && f.caseFixed) {
            file.renamed = QObject::tr("a layer names it in another case than the disk's, %1").arg(nameOf(key));
        }
        destOfKey.insert(key, file.dest);
        if (file.isRoot) plan.stage = file.dest;
        if (f.kind == PackageFile::Kind::Layer) plan.layers[file.dest] = f.layer;
        if (!f.resolved.empty()) plan.resolved[file.dest] = f.resolved;
        plan.files << file;
    }
    for (const auto& [anchored, target] : collector.targets) {
        const auto it = destOfKey.constFind(target.key);
        if (it != destOfKey.constEnd()) plan.destOfAnchored[anchored] = *it + target.inner;
    }
    for (const auto& [anchored, place] : collector.templates) {
        bool outside = false;
        const QString folder = placeOf(place.first, isRemote(place.first.toStdString()), &outside);
        plan.destOfAnchored[anchored] = folder + QLatin1Char('/') + safePackageName(place.second);
    }

    // --- What the deeper look found (§7) ---
    int strings = 0;
    for (auto& [key, paths] : pathStrings) {
        strings += int(paths.size());
        plan.pathStrings[destOfKey.value(key)] = std::move(paths);
    }
    if (strings) {
        plan.warnings << QObject::tr(
            "%n string attribute(s) hold the path of a file, which is packaged: each is written "
            "relative to its layer, which the program that reads it may not expect",
            nullptr, strings);
    }
    // A MaterialX document is copied as it is: a file that isn't where the document looks
    // for it, in the package, is one it no longer finds.
    QMap<QString, int> lost;
    for (const MtlxUse& use : std::as_const(mtlxUses)) {
        const QString document = destOfKey.value(use.document);
        const QString file = destOfKey.value(use.file);
        if (document.isEmpty() || file.isEmpty()) continue;
        const bool full = isRemote(use.authored.toStdString()) || isAbsolute(use.authored.toStdString());
        const QString folder = parentOf(document);
        const QString looked = QDir::cleanPath(folder.isEmpty() ? use.authored : folder + QLatin1Char('/') + use.authored);
        if (full || looked != file) ++lost[document];
    }
    for (auto it = lost.constBegin(); it != lost.constEnd(); ++it) {
        plan.warnings << QObject::tr("%1 is copied as it is, and %n path(s) in it don't lead to their files in the package", nullptr,
                                     it.value())
                             .arg(it.key());
    }

    if (usdz) {
        // --- What a .usdz can't take (§7) ---
        QStringList types;
        int flagged = 0;
        for (PackageFile& file : plan.files) {
            if (file.kind == PackageFile::Kind::Missing) continue;
            const QString suffix = QFileInfo(file.dest).suffix().toLower();
            if (file.isRoot && suffix != QLatin1String("usd") && suffix != QLatin1String("usda") && suffix != QLatin1String("usdc")) {
                plan.error = QObject::tr("A .usdz starts with a USD layer (.usd, .usda or .usdc), which %1 isn't").arg(file.dest);
            }
            if (allowedInUsdz(file.dest)) continue;
            file.notForUsdz = true;
            ++flagged;
            const QString type = suffix.isEmpty() ? QObject::tr("no extension") : suffix;
            if (!types.contains(type)) types << type;
        }
        if (flagged) {
            types.sort();
            plan.warnings << QObject::tr(
                                 "%n file(s) are of a type a .usdz isn't meant to hold (%1): they are written, "
                                 "but a reader that keeps to the format may skip them",
                                 nullptr, flagged)
                                 .arg(types.join(QStringLiteral(", ")));
        }
        if (plan.error.isEmpty() && plan.bytes() >= kUsdzLimit) {
            plan.error = QObject::tr("A .usdz holds 4 GB at most, and this package is %1")
                             .arg(QLocale().formattedDataSize(plan.bytes(), 1, QLocale::DataSizeTraditionalFormat));
        }
    }
    if (plan.error.isEmpty() && options.stopOnMissing && !plan.missing().isEmpty()) {
        plan.error = QObject::tr("%n file(s) the stage uses can't be found", nullptr, int(plan.missing().size()));
    }
    return plan;
}

namespace {

// Writes the layer that goes to `file.dest` into `target`, its asset paths pointing at
// their places in the package. Copied as it is when nothing in it changes.
bool writeLayer(const PackagePlan& plan, const PackageFile& file, const QString& target, QStringList* warnings) {
    const auto layerIt = plan.layers.find(file.dest);
    const auto resolvedIt = plan.resolved.find(file.dest);
    if (layerIt == plan.layers.end() || !layerIt->second) {
        return resolvedIt != plan.resolved.end() && copyFile(resolvedIt->second, file.remote, target) >= 0;
    }
    const SdfLayerRefPtr& layer = layerIt->second;
    const QString folder = parentOf(file.dest);
    bool changed = false;
    SdfLayerRefPtr copy = SdfLayer::CreateAnonymous("package.usda");
    copy->TransferContent(layer);
    // A path of the layer as it is written in the package: to its file's place there.
    const auto inPackage = [&](const std::string& path) -> std::string {
        if (path.empty()) return path;
        const std::string anchored = SdfComputeAssetPathRelativeToLayer(layer, path);
        std::string inner;
        SdfLayer::FileFormatArguments args;
        SdfLayer::SplitIdentifier(anchored, &inner, &args);
        const auto it = plan.destOfAnchored.find(inner);
        if (it == plan.destOfAnchored.end()) return path;
        const QString dest = it->second;
        if (!isRemote(path) && !isAbsolute(path)) {
            const QString authored = qs(SdfLayer::SplitIdentifier(path).first);
            const QString placed = QDir::cleanPath(folder.isEmpty() ? authored : folder + QLatin1Char('/') + authored);
            if (placed == dest) return path;
        }
        changed = true;
        const qsizetype bracket = dest.indexOf(QLatin1Char('['));
        const QString relative = bracket < 0 ? relativePath(folder, dest)
                                             : relativePath(folder, dest.left(bracket)) + dest.mid(bracket);
        return args.empty() ? relative.toStdString() : SdfLayer::CreateIdentifier(relative.toStdString(), args);
    };
    UsdUtilsModifyAssetPaths(copy, inPackage, /*keepEmptyPathsInArrays=*/true);
    // The string attributes that the scan took for paths (§7), which OpenUSD leaves alone.
    if (const auto strings = plan.pathStrings.find(file.dest); strings != plan.pathStrings.end()) {
        for (const SdfPath& path : strings->second) {
            const SdfAttributeSpecHandle attribute = copy->GetAttributeAtPath(path);
            const VtValue value = attribute ? attribute->GetDefaultValue() : VtValue();
            if (!value.IsHolding<std::string>()) continue;
            const std::string written = inPackage(value.UncheckedGet<std::string>());
            if (written != value.UncheckedGet<std::string>()) attribute->SetDefaultValue(VtValue(written));
        }
    }
    if (!changed && !layer->IsDirty() && resolvedIt != plan.resolved.end()) {
        return copyFile(resolvedIt->second, file.remote, target) >= 0;
    }
    if (!layer->GetFileFormat()->SupportsWriting()) {
        if (changed && warnings) {
            *warnings << QObject::tr(
                             "%1 is copied as it is: OpenUSD can't write its format, so the paths in it "
                             "may not find their files in the package")
                             .arg(file.dest);
        }
        return resolvedIt != plan.resolved.end() && copyFile(resolvedIt->second, file.remote, target) >= 0;
    }
    SdfLayer::FileFormatArguments args;
    if (QFileInfo(target).suffix().toLower() == QLatin1String("usd")) {
        const TfToken underlying = SdfUsdFileFormat::GetUnderlyingFormatForLayer(*layer);
        if (file.isRoot && plan.options.content == PackageOptions::Content::Flattened) {
            // A flattened stage is binary whatever its name (§3).
            args["format"] = "usdc";
        } else if (underlying == TfToken("usda") || underlying == TfToken("usdc")) {
            args["format"] = underlying.GetString();
        }
    }
    return copy->Export(QDir::toNativeSeparators(target).toStdString(), std::string(), args);
}

QJsonObject packageJson(const PackagePlan& plan, const QStringList& warnings) {
    const bool hide = plan.options.hideOriginalPaths;
    QJsonArray files;
    QJsonArray missing;
    QSet<QString> formats;
    for (const PackageFile& file : plan.files) {
        QJsonObject entry{{QStringLiteral("path"), file.dest}};
        if (!hide) entry.insert(QStringLiteral("source"), QDir::fromNativeSeparators(file.source));
        if (file.kind == PackageFile::Kind::Missing) {
            missing.append(entry);
            continue;
        }
        entry.insert(QStringLiteral("kind"), kindName(file.kind));
        if (!file.foundIn.isEmpty()) entry.insert(QStringLiteral("foundIn"), file.foundIn);
        if (file.size >= 0) entry.insert(QStringLiteral("size"), double(file.size));
        if (!file.renamed.isEmpty()) entry.insert(QStringLiteral("renamed"), file.renamed);
        files.append(entry);
        const auto layer = plan.layers.find(file.dest);
        if (layer != plan.layers.end() && layer->second) formats.insert(qs(layer->second->GetFileFormat()->GetFormatId().GetString()));
    }
    // Formats beyond OpenUSD's own need their plugins where the package is opened (§7).
    for (const char* own : {"usda", "usdc", "usd", "usdz"}) formats.remove(QLatin1String(own));
    QStringList formatList(formats.begin(), formats.end());
    formatList.sort();
    QJsonObject json{
        {QStringLiteral("stage"), plan.stage},
        {QStringLiteral("layout"), plan.options.layout == PackageOptions::Layout::StageOnTop ? QStringLiteral("stage_on_top")
                                                                                             : QStringLiteral("project")},
        {QStringLiteral("content"), plan.options.content == PackageOptions::Content::Flattened ? QStringLiteral("flattened")
                                                                                               : QStringLiteral("as_authored")},
        {QStringLiteral("created"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
        {QStringLiteral("files"), files},
    };
    if (!hide && !plan.packageRoot.isEmpty()) json.insert(QStringLiteral("packageRoot"), plan.packageRoot);
    if (!missing.isEmpty()) json.insert(QStringLiteral("missing"), missing);
    if (!formatList.isEmpty()) json.insert(QStringLiteral("fileFormats"), QJsonArray::fromStringList(formatList));
    if (!warnings.isEmpty() && !hide) json.insert(QStringLiteral("warnings"), QJsonArray::fromStringList(warnings));
    return json;
}

}  // namespace

namespace {

// writePackage() into a folder on disk.
PackageResult writeToFolder(const PackagePlan& plan, const QString& destination, bool overwrite, const PackageProgress& progress) {
    PackageResult result;
    result.warnings = plan.warnings;
    const auto fail = [&result](const QString& why) {
        result.error = why;
        return result;
    };
    if (!plan.ok()) return fail(plan.error);
    if (plan.stage.isEmpty()) return fail(QObject::tr("The package has no stage"));
    const QString folder = QDir::cleanPath(QFileInfo(destination).absoluteFilePath());
    const QString folderOnDisk = onDiskPath(folder);
    if (!plan.packageRoot.isEmpty() && (folderOnDisk == plan.packageRoot || !relativeTo(plan.packageRoot, folderOnDisk).isEmpty())) {
        return fail(QObject::tr("The package can't go inside the folder it packages, %1").arg(QDir::toNativeSeparators(plan.packageRoot)));
    }
    if (QFileInfo::exists(folder) && !overwrite) return fail(QObject::tr("%1 exists").arg(QDir::toNativeSeparators(folder)));
    const QDir parent = QFileInfo(folder).dir();
    if (!QDir().mkpath(parent.path())) return fail(QObject::tr("Couldn't make %1").arg(QDir::toNativeSeparators(parent.path())));
    const auto randomName = [&folder](const char* what) {
        return QStringLiteral("%1.%2-%3").arg(folder, QLatin1String(what)).arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'));
    };
    const QString temporary = randomName("partial");
    if (!QDir().mkdir(temporary)) return fail(QObject::tr("Couldn't make %1").arg(QDir::toNativeSeparators(temporary)));
    struct Cleanup {
        QString path;
        ~Cleanup() {
            if (!path.isEmpty()) QDir(path).removeRecursively();
        }
    } cleanup{temporary};

    const qint64 total = plan.bytes();
    const ArResolverContextBinder binder(plan.context);
    for (const PackageFile& file : plan.files) {
        if (file.kind == PackageFile::Kind::Missing) continue;
        if (progress && !progress(result.bytes, total, file.dest)) {
            result.cancelled = true;
            return fail(QObject::tr("Cancelled"));
        }
        const QString target = temporary + QLatin1Char('/') + file.dest;
        if (!QDir().mkpath(parentOf(target))) return fail(QObject::tr("Couldn't make the folder of %1").arg(file.dest));
        bool written = false;
        if (file.kind == PackageFile::Kind::Layer) {
            written = writeLayer(plan, file, target, &result.warnings);
        } else if (const auto it = plan.resolved.find(file.dest); it != plan.resolved.end()) {
            written = copyFile(it->second, file.remote, target) >= 0;
        }
        if (!written) return fail(QObject::tr("Couldn't write %1 from %2").arg(file.dest, file.source));
        ++result.files;
        result.bytes += QFileInfo(target).size();
    }

    QSaveFile json(temporary + QLatin1Char('/') + kPackageJson);
    if (!json.open(QIODevice::WriteOnly)) return fail(QObject::tr("Couldn't write %1").arg(kPackageJson));
    json.write(QJsonDocument(packageJson(plan, result.warnings)).toJson(QJsonDocument::Indented));
    if (!json.commit()) return fail(QObject::tr("Couldn't write %1").arg(kPackageJson));
    if (progress) progress(total, total, QString());

    QString old;
    if (QFileInfo::exists(folder)) {
        old = randomName("old");
        if (!QDir().rename(folder, old)) return fail(QObject::tr("Couldn't move %1 out of the way").arg(QDir::toNativeSeparators(folder)));
    }
    if (!QDir().rename(temporary, folder)) {
        if (!old.isEmpty()) QDir().rename(old, folder);
        return fail(QObject::tr("Couldn't rename the package to %1").arg(QDir::toNativeSeparators(folder)));
    }
    cleanup.path = old;
    result.ok = true;
    result.folder = folder;
    result.stage = folder + QLatin1Char('/') + plan.stage;
    return result;
}

// What OpenUSD said since `mark` was set, and the mark cleared; `fallback` when it said
// nothing.
QString saidSince(TfErrorMark& mark, const QString& fallback) {
    QStringList errors;
    for (auto it = mark.GetBegin(); it != mark.GetEnd(); ++it) errors << qs(it->GetCommentary());
    mark.Clear();
    return errors.isEmpty() ? fallback : errors.join(QStringLiteral("; "));
}

// What an archive is written through: OpenUSD's writer for a .usdz, ours for a .zip.
struct ArchiveSink {
    virtual ~ArchiveSink() = default;
    ArchiveSink() = default;
    ArchiveSink(const ArchiveSink&) = delete;
    ArchiveSink& operator=(const ArchiveSink&) = delete;
    // Why it can't be written at all; empty: it can.
    virtual QString whyNot() = 0;
    // The file on disk at `source` as `dest` in the archive. Empty, or why not.
    virtual QString add(const QString& source, const QString& dest) = 0;
    // Puts the archive in its place. Empty, or why not.
    virtual QString save() = 0;
};

// OpenUSD's writer makes the archive beside its place and puts it there when it is saved,
// so a cancel or a failure leaves what was there.
struct UsdzSink final : ArchiveSink {
    TfErrorMark mark;
    SdfZipFileWriter writer;

    explicit UsdzSink(const QString& archive) : writer(SdfZipFileWriter::CreateNew(QDir::toNativeSeparators(archive).toStdString())) {}
    // A writer that is let go saves what it has: one that didn't get every file is discarded.
    ~UsdzSink() override {
        if (writer) writer.Discard();
    }
    QString whyNot() override { return writer ? QString() : saidSince(mark, QObject::tr("it can't be made there")); }
    QString add(const QString& source, const QString& dest) override {
        mark.SetMark();
        if (!writer.AddFile(QDir::toNativeSeparators(source).toStdString(), dest.toStdString()).empty()) return {};
        return saidSince(mark, QObject::tr("%1 can't be read").arg(QDir::toNativeSeparators(source)));
    }
    QString save() override {
        mark.SetMark();
        if (!writer.Save()) return saidSince(mark, QObject::tr("saving it failed"));
        mark.Clear();
        return {};
    }
};

// Ours writes into a file beside the archive's place, which takes that place when saved.
struct ZipSink final : ArchiveSink {
    QString archive;
    QString partial;
    ZipArchiveWriter writer;

    ZipSink(const QString& place, const QString& beside) : archive(place), partial(beside), writer(beside) {}
    ~ZipSink() override { QFile::remove(partial); }
    QString whyNot() override { return writer.isOpen() ? QString() : QObject::tr("it can't be made there"); }
    QString add(const QString& source, const QString& dest) override {
        QString why;
        return writer.add(source, dest, &why) ? QString() : why;
    }
    QString save() override {
        QString why;
        if (!writer.finish(&why)) return why;
        if (QFileInfo::exists(archive) && !QFile::remove(archive)) return QObject::tr("what is there can't be replaced");
        return QFile::rename(partial, archive) ? QString() : QObject::tr("it couldn't be moved into place");
    }
};

// writePackage() into a .usdz or a .zip on disk. The layers and the files from servers are
// written into a temporary sibling folder first; a file on disk goes into the archive from
// where it is. A cancel or a failure leaves what was there.
PackageResult writeToArchive(const PackagePlan& plan, const QString& destination, bool overwrite, const PackageProgress& progress) {
    PackageResult result;
    result.warnings = plan.warnings;
    const auto fail = [&result](const QString& why) {
        result.error = why;
        return result;
    };
    if (!plan.ok()) return fail(plan.error);
    if (plan.stage.isEmpty()) return fail(QObject::tr("The package has no stage"));
    const bool zip = plan.options.container == PackageOptions::Container::Zip;
    const QString kind = zip ? QStringLiteral(".zip") : QStringLiteral(".usdz");
    const QString archive = QDir::cleanPath(QFileInfo(destination).absoluteFilePath());
    const QString shown = QDir::toNativeSeparators(archive);
    if (zip ? !isZipName(archive) : !isUsdzName(archive)) return fail(QObject::tr("%1 doesn't end in %2").arg(shown, kind));
    if (QFileInfo(archive).isDir()) return fail(QObject::tr("%1 is a folder").arg(shown));
    const bool existed = QFileInfo::exists(archive);
    if (existed) {
        if (!overwrite) return fail(QObject::tr("%1 exists").arg(shown));
        // The archive may be one of the files it is made from: a .usdz the stage references.
        const QString onDisk = onDiskPath(archive);
        for (const auto& [dest, resolved] : plan.resolved) {
            if (!isRemote(resolved) && onDiskPath(qs(resolved)) == onDisk) {
                return fail(QObject::tr("%1 is one of the files the stage uses").arg(shown));
            }
        }
    }
    const QDir parent = QFileInfo(archive).dir();
    if (!QDir().mkpath(parent.path())) return fail(QObject::tr("Couldn't make %1").arg(QDir::toNativeSeparators(parent.path())));
    const QString random = QStringLiteral("%1").arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'));
    const QString temporary = QStringLiteral("%1.partial-%2").arg(archive, random);
    if (!QDir().mkdir(temporary)) return fail(QObject::tr("Couldn't make %1").arg(QDir::toNativeSeparators(temporary)));
    struct Cleanup {
        QString path;
        ~Cleanup() { QDir(path).removeRecursively(); }
    } cleanup{temporary};

    std::unique_ptr<ArchiveSink> sink;
    if (zip) {
        sink = std::make_unique<ZipSink>(archive, QStringLiteral("%1.writing-%2").arg(archive, random));
    } else {
        sink = std::make_unique<UsdzSink>(archive);
    }
    if (const QString why = sink->whyNot(); !why.isEmpty()) return fail(QObject::tr("Couldn't write %1: %2").arg(shown, why));

    // The root layer first, which is what makes it the stage of a .usdz.
    QList<const PackageFile*> files;
    for (const PackageFile& file : plan.files) {
        if (file.kind == PackageFile::Kind::Missing) continue;
        if (file.isRoot) {
            files.prepend(&file);
        } else {
            files.append(&file);
        }
    }
    const qint64 total = plan.bytes();
    const ArResolverContextBinder binder(plan.context);
    for (const PackageFile* file : std::as_const(files)) {
        if (progress && !progress(result.bytes, total, file->dest)) {
            result.cancelled = true;
            return fail(QObject::tr("Cancelled"));
        }
        const auto resolved = plan.resolved.find(file->dest);
        QString source;
        if (file->kind == PackageFile::Kind::Layer || file->remote) {
            source = temporary + QLatin1Char('/') + file->dest;
            if (!QDir().mkpath(parentOf(source))) return fail(QObject::tr("Couldn't make the folder of %1").arg(file->dest));
            const bool written = file->kind == PackageFile::Kind::Layer
                                     ? writeLayer(plan, *file, source, &result.warnings)
                                     : resolved != plan.resolved.end() && copyFile(resolved->second, true, source) >= 0;
            if (!written) return fail(QObject::tr("Couldn't write %1 from %2").arg(file->dest, file->source));
        } else if (resolved != plan.resolved.end()) {
            source = qs(resolved->second);
        }
        const QString why = source.isEmpty() ? QObject::tr("%1 can't be read").arg(file->source) : sink->add(source, file->dest);
        if (!why.isEmpty()) return fail(QObject::tr("Couldn't add %1 to the %2: %3").arg(file->dest, kind, why));
        ++result.files;
        result.bytes += QFileInfo(source).size();
    }
    if (zip) {
        // A .zip is the folder in one file: its package.json too, which a .usdz may not hold.
        const QString json = temporary + QLatin1Char('/') + kPackageJson;
        QSaveFile file(json);
        const bool written = file.open(QIODevice::WriteOnly) &&
                             file.write(QJsonDocument(packageJson(plan, result.warnings)).toJson(QJsonDocument::Indented)) >= 0 &&
                             file.commit();
        const QString why = written ? sink->add(json, kPackageJson) : file.errorString();
        if (!why.isEmpty()) return fail(QObject::tr("Couldn't add %1 to the %2: %3").arg(kPackageJson, kind, why));
    }
    if (const QString why = sink->save(); !why.isEmpty()) {
        // OpenUSD closes the file it was writing where it stopped: that is no package.
        if (!zip && !existed) QFile::remove(archive);
        return fail(QObject::tr("Couldn't write %1: %2").arg(shown, why));
    }
    if (progress) progress(total, total, QString());
    result.ok = true;
    result.folder = archive;
    result.stage = archive;
    return result;
}

// `file` written to `url`, through the bound context: to the first server of its stack that
// isn't read-only (docs/in-progress/REMOTE_ASSETS.md §6).
bool upload(const QString& file, const std::string& url, QString* error) {
    TfErrorMark mark;
    const auto why = [&mark](const QString& fallback) {
        QStringList errors;
        for (auto it = mark.GetBegin(); it != mark.GetEnd(); ++it) errors << qs(it->GetCommentary());
        mark.Clear();
        return errors.isEmpty() ? fallback : errors.join(QStringLiteral("; "));
    };
    ArResolver& resolver = ArGetResolver();
    const ArResolvedPath target = resolver.ResolveForNewAsset(url);
    std::string whyNot;
    if (target.empty() || !resolver.CanWriteAssetToPath(target, &whyNot)) {
        *error = whyNot.empty() ? why(QObject::tr("it can't be written there")) : qs(whyNot);
        return false;
    }
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly)) {
        *error = in.errorString();
        return false;
    }
    const std::shared_ptr<ArWritableAsset> asset = resolver.OpenAssetForWrite(target, ArResolver::WriteMode::Replace);
    if (!asset) {
        *error = why(QObject::tr("it can't be written there"));
        return false;
    }
    size_t offset = 0;
    while (!in.atEnd()) {
        const QByteArray chunk = in.read(4 << 20);
        if (chunk.isEmpty() || asset->Write(chunk.constData(), size_t(chunk.size()), offset) != size_t(chunk.size())) {
            *error = why(QObject::tr("writing it failed"));
            return false;
        }
        offset += size_t(chunk.size());
    }
    if (!asset->Close()) {
        *error = why(QObject::tr("the server didn't take it"));
        return false;
    }
    mark.Clear();
    return true;
}

// writePackage() to a server: written on disk first, then uploaded. A folder goes file by
// file, package.json last, so that a package without it is known to be incomplete; a .usdz
// or a .zip is one file.
PackageResult writeToServer(const PackagePlan& plan, const QString& destination, bool overwrite, const PackageProgress& progress) {
    QString url = destination.trimmed();
    while (url.endsWith(QLatin1Char('/'))) url.chop(1);
    const bool zip = plan.options.container == PackageOptions::Container::Zip;
    // One file, where a folder is many.
    const bool usdz = zip || plan.options.container == PackageOptions::Container::Usdz;
    const auto at = [&url](const QString& rel) { return (url + QLatin1Char('/') + rel).toStdString(); };
    // What says that a package is there: its package.json, or the archive itself.
    const std::string marker = usdz ? url.toStdString() : at(kPackageJson);
    const ArResolverContext context = stageResolverContext(marker);
    PackageResult result;
    result.warnings = plan.warnings;
    if (usdz && (zip ? !isZipName(url) : !isUsdzName(url))) {
        result.error = QObject::tr("%1 doesn't end in %2").arg(url, zip ? QStringLiteral(".zip") : QStringLiteral(".usdz"));
        return result;
    }
    {
        const ArResolverContextBinder binder(context);
        if (!overwrite && !ArGetResolver().Resolve(marker).empty()) {
            result.error = usdz ? QObject::tr("%1 exists").arg(url) : QObject::tr("%1 holds a package already").arg(url);
            return result;
        }
    }
    QTemporaryDir staging(QDir::tempPath() + QStringLiteral("/usdcc-package-XXXXXX"));
    if (!staging.isValid()) {
        result.error = QObject::tr("Couldn't make a staging folder");
        return result;
    }
    // Writing it here is the first half of the progress, uploading it the second.
    const qint64 bytes = std::max<qint64>(plan.bytes(), 1);
    const PackageProgress firstHalf = [&progress, bytes](qint64 done, qint64, const QString& dest) {
        return !progress || progress(done, 2 * bytes, dest);
    };
    const QString archiveName = zip ? QStringLiteral("package.zip") : QStringLiteral("package.usdz");
    const PackageResult local = usdz ? writeToArchive(plan, staging.filePath(archiveName), false, firstHalf)
                                     : writeToFolder(plan, staging.filePath(QStringLiteral("package")), false, firstHalf);
    if (!local.ok) return local;
    result = local;
    result.ok = false;
    result.folder.clear();
    result.stage.clear();

    // What is uploaded: the file on disk, where it goes, and its name for the progress.
    struct Upload {
        QString file;
        std::string url;
        QString name;
    };
    QList<Upload> uploads;
    if (usdz) {
        uploads << Upload{local.folder, url.toStdString(), nameOf(url)};
    } else {
        QStringList rels;
        QDirIterator it(local.folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) rels << QDir(local.folder).relativeFilePath(it.next());
        rels.sort();
        rels.removeOne(kPackageJson);
        rels.append(kPackageJson);
        for (const QString& rel : std::as_const(rels)) uploads << Upload{local.folder + QLatin1Char('/') + rel, at(rel), rel};
    }
    const ArResolverContextBinder binder(context);
    qint64 uploaded = 0;
    for (qsizetype i = 0; i < uploads.size(); ++i) {
        const Upload& one = uploads[i];
        if (progress && !progress(bytes + uploaded * bytes / std::max<qint64>(local.bytes, 1), 2 * bytes, one.name)) {
            result.cancelled = true;
            result.error = usdz ? QObject::tr("Cancelled")
                                : QObject::tr(
                                      "Cancelled: %n file(s) of the package are on the server already, without its "
                                      "package.json",
                                      nullptr, int(i));
            return result;
        }
        QString why;
        if (!upload(one.file, one.url, &why)) {
            result.error = QObject::tr("Couldn't upload %1: %2").arg(one.name, why);
            return result;
        }
        uploaded += QFileInfo(one.file).size();
    }
    if (progress) progress(2 * bytes, 2 * bytes, QString());
    result.ok = true;
    result.folder = url;
    result.stage = usdz ? url : url + QLatin1Char('/') + plan.stage;
    return result;
}

}  // namespace

PackageResult writePackage(const PackagePlan& plan, const QString& destination, bool overwrite, const PackageProgress& progress) {
    if (isRemote(destination.trimmed().toStdString())) return writeToServer(plan, destination, overwrite, progress);
    if (plan.options.container != PackageOptions::Container::Folder) return writeToArchive(plan, destination, overwrite, progress);
    return writeToFolder(plan, destination, overwrite, progress);
}

QStringList checkPackage(const QString& package, const QStringList& knownMissing) {
    const bool remote = isRemote(package.trimmed().toStdString());
    QString base = package.trimmed();
    while (remote && base.endsWith(QLatin1Char('/'))) base.chop(1);
    if (!remote) base = onDiskPath(QDir::cleanPath(QFileInfo(package).absoluteFilePath()));
    if (isZipName(base) && (remote || !QFileInfo(base).isDir())) {
        // A .zip opens once it is unpacked: what is checked is the folder it holds.
        QTemporaryDir unpacked(QDir::tempPath() + QStringLiteral("/usdcc-package-XXXXXX"));
        if (!unpacked.isValid()) return {QObject::tr("Couldn't make a folder to unpack %1 into").arg(QDir::toNativeSeparators(package))};
        QString archive = base;
        if (remote) {
            const ArResolverContext server = stageResolverContext(base.toStdString());
            const ArResolverContextBinder bound(server);
            const ArResolvedPath resolved = ArGetResolver().Resolve(base.toStdString());
            archive = unpacked.filePath(QStringLiteral("package.zip"));
            if (resolved.empty() || copyFile(resolved.GetPathString(), true, archive) < 0) return {QObject::tr("%1 isn't there").arg(package)};
        } else if (!QFileInfo::exists(archive)) {
            return {QObject::tr("%1 isn't there").arg(QDir::toNativeSeparators(package))};
        }
        QString why;
        const QString folder = unpacked.filePath(QStringLiteral("package"));
        if (!unzip(archive, folder, &why)) return {why};
        return checkPackage(folder, knownMissing);
    }
    const bool usdz = isUsdzName(base) && (remote || !QFileInfo(base).isDir());
    const QString jsonPath = base + QLatin1Char('/') + kPackageJson;
    // On disk: no search paths and none of usdcc's environments, only what is in the
    // package. On a server: the server's own context, as the package would be opened.
    const ArResolverContext context = remote ? stageResolverContext((usdz ? base : jsonPath).toStdString())
                                             : ArResolverContext(ArDefaultResolverContext());
    const ArResolverContextBinder binder(context);

    QSet<QString> missing(knownMissing.begin(), knownMissing.end());
    // A .usdz is its own stage, and has no package.json.
    QString stagePath = base;
    if (!usdz) {
        QByteArray jsonBytes;
        if (remote) {
            const ArResolvedPath resolved = ArGetResolver().Resolve(jsonPath.toStdString());
            const std::shared_ptr<ArAsset> asset = resolved.empty() ? nullptr : ArGetResolver().OpenAsset(resolved);
            if (asset && asset->GetBuffer()) jsonBytes = QByteArray(asset->GetBuffer().get(), qsizetype(asset->GetSize()));
        } else {
            QFile file(jsonPath);
            if (file.open(QIODevice::ReadOnly)) jsonBytes = file.readAll();
        }
        if (jsonBytes.isEmpty()) return {QObject::tr("%1 has no %2").arg(QDir::toNativeSeparators(package), kPackageJson)};
        const QJsonObject json = QJsonDocument::fromJson(jsonBytes).object();
        const QString stage = json.value(QLatin1String("stage")).toString();
        if (stage.isEmpty()) return {QObject::tr("%1 names no stage").arg(kPackageJson)};
        for (const QJsonValue& value : json.value(QLatin1String("missing")).toArray()) {
            missing.insert(value.toObject().value(QLatin1String("path")).toString());
        }
        stagePath = base + QLatin1Char('/') + stage;
    }
    if (remote ? ArGetResolver().Resolve(stagePath.toStdString()).empty() : !QFileInfo::exists(stagePath)) {
        return {usdz ? QObject::tr("%1 isn't there").arg(QDir::toNativeSeparators(package))
                     : QObject::tr("The stage %1 isn't in the package").arg(stagePath.mid(base.size() + 1))};
    }
    // Whether `path` is the .usdz itself.
    const auto isPackage = [&](const std::string& path) {
        if (remote) return isRemote(path) && qs(displayAssetPath(path)) == base;
        return !isRemote(path) && onDiskPath(qs(path)) == base;
    };
    // A path's place in the package; empty when it isn't in it. In a .usdz, the path
    // between its brackets.
    const auto relOf = [&](const std::string& path) {
        if (usdz) {
            if (!ArIsPackageRelativePath(path)) return QString();
            const std::pair<std::string, std::string> split = ArSplitPackageRelativePathOuter(path);
            return isPackage(split.first) ? qs(split.second) : QString();
        }
        if (remote) return isRemote(path) ? relativeTo(base, qs(displayAssetPath(path))) : QString();
        return isRemote(path) ? QString() : relativeTo(base, onDiskPath(qs(path)));
    };

    QStringList problems;
    const auto inside = [&](std::string path, const QString& what) {
        if (usdz) {
            if (isPackage(path) || !relOf(path).isEmpty()) return;
        } else {
            if (ArIsPackageRelativePath(path)) path = ArSplitPackageRelativePathOuter(path).first;
            if (!relOf(path).isEmpty()) return;
        }
        problems << QObject::tr("%1 is outside the package: %2").arg(what, qs(displayAssetPath(path)));
    };
    std::vector<SdfLayerRefPtr> layers;
    std::vector<std::string> assets;
    std::vector<std::string> unresolved;
    UsdUtilsComputeAllDependencies(SdfAssetPath(stagePath.toStdString()), &layers, &assets, &unresolved);
    for (const SdfLayerRefPtr& layer : layers) {
        if (!layer) continue;
        const std::string path = layer->GetResolvedPath().GetPathString();
        inside(path.empty() ? layer->GetIdentifier() : path, QObject::tr("A layer"));
    }
    for (const std::string& asset : assets) inside(asset, QObject::tr("A file"));
    for (const std::string& path : unresolved) {
        const QString rel = relOf(SdfLayer::SplitIdentifier(path).first);
        if (!rel.isEmpty() && missing.contains(rel)) continue;
        // A UDIM set is listed as unresolved itself; its tiles are among the files.
        if (path.find("<UDIM>") != std::string::npos) continue;
        problems << QObject::tr("Doesn't resolve: %1").arg(qs(path));
    }
    return problems;
}

}  // namespace usdcc::usd
