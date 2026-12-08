#include "usdcc/usd/share/stage_files.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/peers/transfer.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/render/render_bundle.h"

#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/layerUtils.h>
#include <pxr/usd/usdUtils/dependencies.h>
#include <pxr/usd/usdUtils/localizeAsset.h>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <filesystem>

using namespace PXR_NS;

namespace usdcc::usd::share {

namespace {

using usdcc::core::qs;

QString kindName(StageFile::Kind kind) {
    switch (kind) {
        case StageFile::Kind::Layer: return QStringLiteral("layer");
        case StageFile::Kind::Asset: return QStringLiteral("asset");
        case StageFile::Kind::Url: return QStringLiteral("url");
        case StageFile::Kind::Missing: return QStringLiteral("missing");
    }
    return {};
}

StageFile::Kind kindOf(const QString& name) {
    if (name == QLatin1String("layer")) return StageFile::Kind::Layer;
    if (name == QLatin1String("url")) return StageFile::Kind::Url;
    if (name == QLatin1String("missing")) return StageFile::Kind::Missing;
    return StageFile::Kind::Asset;
}

std::string schemeOf(const std::string& path) {
    const size_t colon = path.find("://");
    if (colon == std::string::npos || colon < 2) return {};  // a drive letter isn't a scheme
    return path.substr(0, colon);
}

// `path` below `base`, with `/`; empty when it isn't below it.
QString relativeTo(const QString& base, const QString& path) {
    if (base == QLatin1String("/")) return path.startsWith(QLatin1Char('/')) ? path.mid(1) : QString();
    if (!path.startsWith(base + QLatin1Char('/'))) return {};
    return path.mid(base.size() + 1);
}

// The deepest folder that holds every one of `paths` (clean, absolute); empty when
// there is none, as for files on two drives.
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

QString sha256OfFile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) return {};
    return QString::fromLatin1(hash.result().toHex());
}

qint64 modifiedMs(const QFileInfo& info) { return info.lastModified().toMSecsSinceEpoch(); }

// The copy's index: what each file under files/ is.
struct CopyIndex {
    struct Entry {
        qint64 size = 0;
        qint64 modified = 0;
        QString sha256;
    };
    QString folder;
    QHash<QString, Entry> entries;

    explicit CopyIndex(const QString& copyFolder) : folder(copyFolder) {
        QFile file(QDir(folder).filePath(QStringLiteral("index.json")));
        if (!file.open(QIODevice::ReadOnly)) return;
        const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
        for (auto it = json.begin(); it != json.end(); ++it) {
            const QJsonArray entry = it.value().toArray();
            entries.insert(it.key(), {qint64(entry.at(0).toDouble()), qint64(entry.at(1).toDouble()), entry.at(2).toString()});
        }
    }
    QString path(const QString& rel) const { return folder + QStringLiteral("/files/") + rel; }
    // Whether files/<rel> is still the file recorded with this hash.
    bool has(const QString& rel, const QString& sha256) const {
        const auto it = entries.find(rel);
        if (it == entries.end() || sha256.isEmpty() || it->sha256 != sha256) return false;
        const QFileInfo info(path(rel));
        return info.isFile() && info.size() == it->size && modifiedMs(info) == it->modified;
    }
    void record(const QString& rel, const QString& sha256) {
        const QFileInfo info(path(rel));
        entries.insert(rel, {info.size(), modifiedMs(info), sha256});
    }
    void save() const {
        QJsonObject json;
        for (auto it = entries.begin(); it != entries.end(); ++it) {
            json.insert(it.key(), QJsonArray{double(it->size), double(it->modified), it->sha256});
        }
        QDir().mkpath(folder);
        QSaveFile file(QDir(folder).filePath(QStringLiteral("index.json")));
        if (!file.open(QIODevice::WriteOnly)) return;
        file.write(QJsonDocument(json).toJson(QJsonDocument::Compact));
        file.commit();
    }
};

}  // namespace

bool isAbsoluteFilePath(const std::string& assetPath) {
    if (assetPath.empty() || !schemeOf(assetPath).empty()) return false;
    if (assetPath[0] == '/' || assetPath[0] == '\\') return true;
    return assetPath.size() > 2 && assetPath[1] == ':' && (assetPath[2] == '/' || assetPath[2] == '\\');
}

// ---------------------------------------------------------------------------------
// The list

QJsonObject StageFile::toJson() const {
    QJsonObject json{{QStringLiteral("kind"), kindName(kind)}, {QStringLiteral("path"), path}};
    if (!rel.isEmpty()) json.insert(QStringLiteral("rel"), rel);
    if (size >= 0) json.insert(QStringLiteral("size"), double(size));
    if (!sha256.isEmpty()) json.insert(QStringLiteral("sha256"), sha256);
    return json;
}

StageFile StageFile::fromJson(const QJsonObject& json) {
    StageFile file;
    file.kind = kindOf(json.value(QLatin1String("kind")).toString());
    file.path = json.value(QLatin1String("path")).toString();
    file.rel = json.value(QLatin1String("rel")).toString();
    file.size = qint64(json.value(QLatin1String("size")).toDouble(-1));
    file.sha256 = json.value(QLatin1String("sha256")).toString();
    return file;
}

const StageFile* StageFileList::find(const QString& rel) const {
    if (rel.isEmpty()) return nullptr;
    for (const StageFile& file : files) {
        if (file.isFile() && file.rel == rel) return &file;
    }
    return nullptr;
}

int StageFileList::fileCount() const {
    return int(std::count_if(files.begin(), files.end(), [](const StageFile& f) { return f.isFile(); }));
}

qint64 StageFileList::fileBytes() const {
    qint64 bytes = 0;
    for (const StageFile& file : files) {
        if (file.isFile() && file.size > 0) bytes += file.size;
    }
    return bytes;
}

QStringList StageFileList::missing() const {
    QStringList paths;
    for (const StageFile& file : files) {
        if (file.kind == StageFile::Kind::Missing) paths << file.path;
    }
    return paths;
}

QStringList StageFileList::outsideRootFolder() const {
    QStringList paths;
    const int slash = root.lastIndexOf(QLatin1Char('/'));
    const QString rootFolder = slash < 0 ? QString() : root.left(slash + 1);
    for (const StageFile& file : files) {
        if (file.isFile() && !file.rel.startsWith(rootFolder)) paths << file.path;
    }
    return paths;
}

QString StageFileList::shareFolder() const {
    if (root.isEmpty()) return {};
    const int slash = root.lastIndexOf(QLatin1Char('/'));
    const QString name = QFileInfo(root.mid(slash + 1)).completeBaseName();
    return root.left(slash + 1) + name + QStringLiteral(".shared");
}

void StageFileList::add(const StageFile& file) {
    for (StageFile& mine : files) {
        if (mine.isFile() && file.isFile() && mine.rel == file.rel) {
            mine = file;
            return;
        }
    }
    files.append(file);
}

QByteArray StageFileList::toBytes() const {
    QJsonArray array;
    for (const StageFile& file : files) array.append(file.toJson());
    QJsonObject json{{QStringLiteral("base"), base}, {QStringLiteral("root"), root}, {QStringLiteral("files"), array}};
    if (!whyPacked.isEmpty()) json.insert(QStringLiteral("whyPacked"), whyPacked);
    if (!localFiles.isEmpty()) {
        QJsonArray local;
        for (const StageFile& file : localFiles) local.append(file.toJson());
        json.insert(QStringLiteral("localFiles"), local);
    }
    return qCompress(QJsonDocument(json).toJson(QJsonDocument::Compact));
}

std::optional<StageFileList> StageFileList::fromBytes(const QByteArray& bytes, QString* error) {
    const auto fail = [error](const QString& why) -> std::optional<StageFileList> {
        if (error) *error = why;
        return std::nullopt;
    };
    const QJsonDocument document = QJsonDocument::fromJson(qUncompress(bytes));
    if (!document.isObject()) return fail(QStringLiteral("The list of the stage's files can't be read"));
    const QJsonObject json = document.object();
    StageFileList list;
    list.base = json.value(QLatin1String("base")).toString();
    list.root = json.value(QLatin1String("root")).toString();
    list.whyPacked = json.value(QLatin1String("whyPacked")).toString();
    QSet<QString> seen;
    for (const QJsonValue& value : json.value(QLatin1String("files")).toArray()) {
        StageFile file = StageFile::fromJson(value.toObject());
        if (file.isFile()) {
            // It names where a file is written here: nothing but a safe, relative path.
            QString why;
            if (!usdcc::peers::isSafeTransferPath(file.rel, &why)) return fail(QStringLiteral("\"%1\": %2").arg(file.rel, why));
            if (seen.contains(file.rel)) continue;
            seen.insert(file.rel);
        }
        list.files.append(file);
    }
    if (list.fileCount() > 0 && !list.find(list.root)) {
        return fail(QStringLiteral("The list of the stage's files has no root layer"));
    }
    // Only looked at where they are, never written: a full path is all they need.
    for (const QJsonValue& value : json.value(QLatin1String("localFiles")).toArray()) {
        StageFile file = StageFile::fromJson(value.toObject());
        if (file.isFile() && !file.path.isEmpty()) list.localFiles.append(file);
    }
    return list;
}

StageFileList listStageFiles(const UsdStageRefPtr& stage) {
    StageFileList list;
    if (!stage) return list;
    const SdfLayerHandle root = stage->GetRootLayer();
    if (root->IsAnonymous()) return list;
    // A root on a server: every peer resolves the stage itself, and the list only says
    // what that takes.
    const bool onDisk = isLocalAssetPath(root->GetIdentifier()) && QFileInfo(qs(root->GetRealPath())).isFile();
    const QString rootPath = onDisk ? QDir::cleanPath(qs(root->GetRealPath())) : QString();

    std::vector<SdfLayerRefPtr> layers;
    std::vector<std::string> assets;
    std::vector<std::string> unresolved;
    QString fullPath;  // the first file a layer names by its full path, or finds by a search path
    {
        ArResolverContextBinder binder(stage->GetPathResolverContext());
        const auto look = [&fullPath](const SdfLayerHandle& layer, const UsdUtilsDependencyInfo& info) {
            const std::string& authored = info.GetRawAssetPath().empty() ? info.GetAssetPath() : info.GetRawAssetPath();
            if (!fullPath.isEmpty() || authored.empty() || !schemeOf(authored).empty() || !layer) return info;
            if (isAbsoluteFilePath(authored)) {
                fullPath = QObject::tr("%1 names %2 by its full path").arg(qs(layer->GetDisplayName()), qs(authored));
            } else if (authored[0] != '.' && SdfComputeAssetPathRelativeToLayer(layer, authored) == authored &&
                       !ArGetResolver().Resolve(authored).empty()) {
                // Not beside the layer: a search path found it, which another machine hasn't.
                fullPath = QObject::tr("%1 finds %2 by a search path").arg(qs(layer->GetDisplayName()), qs(authored));
            }
            return info;
        };
        UsdUtilsComputeAllDependencies(SdfAssetPath(root->GetIdentifier()), &layers, &assets, &unresolved, look);
    }

    QSet<QString> seen;
    QStringList filePaths;
    const auto take = [&](std::string path, StageFile::Kind kind) {
        if (ArIsPackageRelativePath(path)) {
            // A file in a package (.usdz): the package is the file.
            path = ArSplitPackageRelativePathOuter(path).first;
            kind = StageFile::Kind::Layer;
        }
        path = displayAssetPath(path);
        StageFile file;
        if (!schemeOf(path).empty()) {
            file.kind = StageFile::Kind::Url;
            file.path = qs(path);
        } else {
            const QFileInfo info(QDir::cleanPath(qs(path)));
            file.kind = info.isFile() ? kind : StageFile::Kind::Missing;
            file.path = info.isFile() ? info.absoluteFilePath() : qs(path);
            if (info.isFile()) {
                file.size = info.size();
                if (info.isSymLink() && list.whyPacked.isEmpty()) {
                    list.whyPacked = QObject::tr("%1 is a link").arg(info.fileName());
                }
            }
        }
        if (seen.contains(file.path)) return;
        seen.insert(file.path);
        if (file.isFile()) filePaths << file.path;
        list.files.append(file);
    };
    if (onDisk) take(rootPath.toStdString(), StageFile::Kind::Layer);
    for (const SdfLayerRefPtr& layer : layers) {
        if (!layer || layer->IsAnonymous()) continue;
        take(layer->GetRealPath().empty() ? layer->GetIdentifier() : layer->GetRealPath(), StageFile::Kind::Layer);
    }
    for (const std::string& asset : assets) take(asset, StageFile::Kind::Asset);
    for (const std::string& path : unresolved) {
        if (seen.contains(qs(path))) continue;
        seen.insert(qs(path));
        StageFile file;
        file.kind = StageFile::Kind::Missing;
        file.path = qs(path);
        list.files.append(file);
    }

    if (!onDisk) {
        // Every peer resolves the stage's URLs itself. A file on this disk that one of its
        // layers names by its full path is the same path on another machine only if that
        // machine has it there: a member checks, and nothing is sent.
        QList<StageFile> kept;
        for (StageFile& file : list.files) {
            if (file.isFile()) {
                list.localFiles.append(file);
            } else {
                kept.append(file);
            }
        }
        list.files = kept;
        return list;
    }
    list.base = commonFolder(filePaths);
    if (list.base.isEmpty()) {
        list.base = QFileInfo(rootPath).path();
        list.whyPacked = QObject::tr("Its files are on more than one drive");
    }
    QSet<QString> lower;
    for (StageFile& file : list.files) {
        if (!file.isFile()) continue;
        file.rel = relativeTo(list.base, file.path);
        if (file.path == rootPath) list.root = file.rel;
        if (!list.whyPacked.isEmpty()) continue;
        QString why;
        if (file.rel.isEmpty() || !usdcc::peers::isSafeTransferPath(file.rel, &why)) {
            list.whyPacked = QObject::tr("%1 has a name that can't be sent as it is").arg(file.path);
        } else if (lower.contains(file.rel.toLower())) {
            list.whyPacked = QObject::tr("Two of its files differ only in their names' case: %1").arg(file.rel);
        }
        lower.insert(file.rel.toLower());
    }
    if (list.whyPacked.isEmpty()) list.whyPacked = fullPath;
    return list;
}

// ---------------------------------------------------------------------------------
// Hashes

FileHashes::FileHashes(QString file) : m_file(std::move(file)) {
    QFile in(m_file);
    if (m_file.isEmpty() || !in.open(QIODevice::ReadOnly)) return;
    const QJsonObject json = QJsonDocument::fromJson(in.readAll()).object();
    for (auto it = json.begin(); it != json.end(); ++it) {
        const QJsonArray entry = it.value().toArray();
        m_entries.insert(it.key(), {qint64(entry.at(0).toDouble()), qint64(entry.at(1).toDouble()), entry.at(2).toString()});
    }
}

QString FileHashes::sha256(const QString& path) {
    const QFileInfo info(path);
    if (!info.isFile()) return {};
    const qint64 size = info.size();
    const qint64 modified = modifiedMs(info);
    {
        QMutexLocker lock(&m_mutex);
        const auto it = m_entries.constFind(path);
        if (it != m_entries.constEnd() && it->size == size && it->modified == modified) return it->sha256;
    }
    const QString sha = sha256OfFile(path);
    if (sha.isEmpty()) return {};
    QMutexLocker lock(&m_mutex);
    m_entries.insert(path, {size, modified, sha});
    m_dirty = true;
    return sha;
}

void FileHashes::save() {
    QMutexLocker lock(&m_mutex);
    if (!m_dirty || m_file.isEmpty()) return;
    QJsonObject json;
    for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
        // Files that are gone aren't kept.
        if (!QFileInfo::exists(it.key())) continue;
        json.insert(it.key(), QJsonArray{double(it->size), double(it->modified), it->sha256});
    }
    QDir().mkpath(QFileInfo(m_file).path());
    QSaveFile out(m_file);
    if (!out.open(QIODevice::WriteOnly)) return;
    out.write(QJsonDocument(json).toJson(QJsonDocument::Compact));
    if (out.commit()) m_dirty = false;
}

void hashStageFiles(StageFileList& list, FileHashes& hashes) {
    for (QList<StageFile>* files : {&list.files, &list.localFiles}) {
        for (StageFile& file : *files) {
            if (!file.isFile()) continue;
            const QFileInfo info(file.path);
            file.size = info.isFile() ? info.size() : -1;
            file.sha256 = hashes.sha256(file.path);
        }
    }
    hashes.save();
}

// ---------------------------------------------------------------------------------
// A member's files

QString FilesHere::path(const StageFileList& list, const QString& rel) const {
    if (!root.isEmpty() && rel == list.root) return root;
    return base == QLatin1String("/") ? base + rel : base + QLatin1Char('/') + rel;
}

FilesHere FilesHere::fromRoot(const StageFileList& list, const QString& rootPath) {
    FilesHere here;
    here.root = QDir::cleanPath(rootPath);
    QString folder = QFileInfo(here.root).path();
    for (int i = 0; i < list.root.count(QLatin1Char('/')); ++i) {
        const QString up = QFileInfo(folder).path();
        if (up == folder) break;
        folder = up;
    }
    here.base = folder;
    return here;
}

StageFileCheck checkStageFiles(const StageFileList& list, const FilesHere& here, FileHashes& hashes,
                               const std::string& rootIdentifier, const std::string& environment) {
    StageFileCheck check;
    const ArResolverContextBinder binder(stageResolverContext(rootIdentifier, environment));
    const std::vector<std::string> known = ArGetRegisteredURISchemes();
    QSet<QString> noResolver;
    for (const StageFile& file : list.files) {
        if (file.kind == StageFile::Kind::Url) {
            const std::string scheme = schemeOf(file.path.toStdString());
            if (std::find(known.begin(), known.end(), scheme) == known.end()) {
                if (!noResolver.contains(qs(scheme))) check.problems << QObject::tr("no resolver for %1://").arg(qs(scheme));
                noResolver.insert(qs(scheme));
            } else if (ArGetResolver().Resolve(file.path.toStdString()).empty()) {
                check.problems << QObject::tr("doesn't resolve: %1").arg(file.path);
            }
            continue;
        }
        if (!file.isFile()) continue;
        const QString path = here.isValid() ? here.path(list, file.rel) : QString();
        const QFileInfo info(path);
        if (path.isEmpty() || !info.isFile()) {
            check.missing << file.rel;
        } else if (info.size() != file.size ||
                   (file.kind == StageFile::Kind::Layer && !file.sha256.isEmpty() && hashes.sha256(path) != file.sha256)) {
            check.different << file.rel;
        } else {
            continue;
        }
        check.bytes += std::max<qint64>(file.size, 0);
    }
    for (const StageFile& file : list.localFiles) {
        const QFileInfo info(file.path);
        if (!info.isFile()) {
            check.localMissing << file.path;
        } else if (info.size() != file.size ||
                   (file.kind == StageFile::Kind::Layer && !file.sha256.isEmpty() && hashes.sha256(file.path) != file.sha256)) {
            check.localDifferent << file.path;
        } else {
            continue;
        }
        check.bytes += std::max<qint64>(file.size, 0);
    }
    hashes.save();
    return check;
}

bool placeFile(const QString& src, const QString& dst) {
    if (QFileInfo(src).absoluteFilePath() == QFileInfo(dst).absoluteFilePath()) return true;
    QDir().mkpath(QFileInfo(dst).path());
    if (QFileInfo::exists(dst) && !QFile::remove(dst)) return false;
    if (QFile::rename(src, dst)) return true;
    if (!QFile::copy(src, dst)) return false;
    QFile::remove(src);
    return true;
}

void recordInCopy(const QString& copyFolder, const QList<std::pair<QString, QString>>& relsAndHashes) {
    CopyIndex index(copyFolder);
    for (const auto& [rel, sha256] : relsAndHashes) index.record(rel, sha256);
    index.save();
}

QStringList prepareCopy(const StageFileList& list, const QString& copyFolder, const FilesHere& here,
                        const StageFileCheck& check) {
    QStringList need;
    CopyIndex index(copyFolder);
    QSet<QString> notHere(check.missing.begin(), check.missing.end());
    for (const QString& rel : check.different) notHere.insert(rel);
    for (const StageFile& file : list.files) {
        if (!file.isFile()) continue;
        if (index.has(file.rel, file.sha256)) continue;
        const QString target = index.path(file.rel);
        const QString mine = here.isValid() ? here.path(list, file.rel) : QString();
        if (!mine.isEmpty() && !notHere.contains(file.rel) && QFileInfo(mine).isFile()) {
            // It is here as the host has it: the same file under another name, where the
            // volume allows; a copy otherwise.
            QDir().mkpath(QFileInfo(target).path());
            QFile::remove(target);
            std::error_code failed;
            std::filesystem::create_hard_link(usdcc::core::toPath(mine),
                                              usdcc::core::toPath(target), failed);
            if (!failed || QFile::copy(mine, target)) {
                index.record(file.rel, file.sha256);
                continue;
            }
        }
        need << file.rel;
    }
    index.save();
    return need;
}

void trimCopies(const QString& folder, int days) {
    const QDir from(QDir(folder).filePath(QStringLiteral("from")));
    const QDateTime limit = QDateTime::currentDateTime().addDays(-days);
    for (const QFileInfo& copy : from.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        // The index is written each time the copy is used.
        const QFileInfo index(QDir(copy.absoluteFilePath()).filePath(QStringLiteral("index.json")));
        const QDateTime used = index.exists() ? index.lastModified() : copy.lastModified();
        if (used < limit) QDir(copy.absoluteFilePath()).removeRecursively();
    }
}

namespace {

// What removing a copy frees: its files, but not one that is a hard link to a file of the
// member's own (prepareCopy()), which stays where it was.
qint64 sizeOfFolder(const QString& folder) {
    qint64 bytes = 0;
    QDirIterator it(folder, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        std::error_code failed;
        const auto links = std::filesystem::hard_link_count(usdcc::core::toPath(info.absoluteFilePath()), failed);
        if (failed || links <= 1) bytes += info.size();
    }
    return bytes;
}

QFileInfoList copiesIn(const QString& folder) {
    return QDir(QDir(folder).filePath(QStringLiteral("from"))).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
}

}  // namespace

CopiesSize sizeOfCopies(const QString& folder) {
    CopiesSize size;
    for (const QFileInfo& copy : copiesIn(folder)) {
        ++size.copies;
        size.bytes += sizeOfFolder(copy.absoluteFilePath());
    }
    return size;
}

ClearedCopies clearCopies(const QString& folder, const QStringList& inUse) {
    ClearedCopies cleared;
    for (const QFileInfo& copy : copiesIn(folder)) {
        const QString path = QDir::cleanPath(copy.absoluteFilePath());
        const bool used = std::any_of(inUse.begin(), inUse.end(), [&path](const QString& use) {
            const QString clean = QDir::cleanPath(use);
            return clean == path || clean.startsWith(path + QLatin1Char('/'));
        });
        if (used) {
            ++cleared.kept;
            continue;
        }
        const qint64 bytes = sizeOfFolder(path);
        if (QDir(path).removeRecursively()) {
            ++cleared.copies;
            cleared.bytes += bytes;
        }
    }
    return cleared;
}

bool packStage(const std::string& rootIdentifier, const QString& folder, const ArResolverContext& context, QString* error) {
    QDir(folder).removeRecursively();
    if (!QDir().mkpath(folder)) {
        if (error) *error = QObject::tr("Couldn't make %1").arg(folder);
        return false;
    }
    const ArResolverContextBinder binder(context);
    if (!UsdUtilsLocalizeAsset(SdfAssetPath(rootIdentifier), QDir::toNativeSeparators(folder).toStdString(), false,
                               usdcc::render::keepWhatResolves)) {
        QDir(folder).removeRecursively();
        if (error) *error = QObject::tr("USD couldn't gather the stage's files");
        return false;
    }
    return true;
}

}  // namespace usdcc::usd::share
