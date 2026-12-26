#pragma once

// The files of a shared stage (docs/done/SHARED_STAGE.md §13): what the stage needs, whether a
// member has it, and the copy a member keeps of what the host sent. Nothing here knows of
// rooms; SharedStages sends what these make.
//
// - The host lists the stage's files once (listStageFiles()): every layer and asset, each
//   with its path relative to the base, the deepest folder that holds them all.
// - A member checks the list against its own disk (checkStageFiles()), and takes what it
//   lacks into a copy (prepareCopy(), takeIntoCopy()): <folder>/from/<key>/files/<rel>,
//   laid out as the host's folders are, so the layers go unchanged and their relative
//   paths still find their files.
// - A stage that can't be laid out that way (a layer names a file by its full path, the
//   files are on several drives) is packed instead (packStage()), as phase C did.

#include "usdcc/core/export.h"

#include <pxr/usd/ar/resolverContext.h>
#include <pxr/usd/usd/stage.h>

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QMutex>
#include <QString>
#include <QStringList>

#include <optional>
#include <string>
#include <utility>

namespace usdcc::usd::share {

// One thing the stage needs.
struct USDCC_USD_UI_API StageFile {
    enum class Kind {
        Layer,    // a file USD opens as a layer
        Asset,    // any other file: a texture, a volume
        Url,      // on a server: each peer resolves it itself
        Missing,  // the host couldn't find it
    };
    Kind kind = Kind::Asset;
    QString path;    // as the host names it: a file's path, a URL, or what didn't resolve
    QString rel;     // a file's path relative to the list's base, with `/`
    qint64 size = -1;
    QString sha256;  // a file's, once hashed

    bool isFile() const { return kind == Kind::Layer || kind == Kind::Asset; }
    QJsonObject toJson() const;
    static StageFile fromJson(const QJsonObject& json);
};

struct USDCC_USD_UI_API StageFileList {
    QString base;       // the host's folder that holds every file
    QString root;       // the root layer's `rel`
    QString whyPacked;  // why the files can't be sent as they are; empty: they can
    QList<StageFile> files;
    // A stage on a server only: files on the host's disk that its layers name by their
    // full paths. A member needs each at the same path; nothing sends them. Kept apart
    // from `files`, whose every file has a `rel`, so that an older usdcc ignores them.
    QList<StageFile> localFiles;

    const StageFile* find(const QString& rel) const;
    int fileCount() const;
    qint64 fileBytes() const;
    QStringList missing() const;  // what the host couldn't find
    // The files that aren't in the root layer's folder or below it, by the host's path.
    QStringList outsideRootFolder() const;
    // Where files brought in while sharing go (§13.7): <root's folder>/<root's name>.shared,
    // as a `rel`.
    QString shareFolder() const;
    // Adds `file`, or replaces the one of its `rel`.
    void add(const StageFile& file);

    QByteArray toBytes() const;  // compressed JSON
    static std::optional<StageFileList> fromBytes(const QByteArray& bytes, QString* error = nullptr);
};

// The host's, on its own thread: what `stage` needs, without the hashes. A stage on a
// server has its URLs, what doesn't resolve, and `localFiles`, but no base, root or files.
USDCC_USD_UI_API StageFileList listStageFiles(const PXR_NS::UsdStageRefPtr& stage);

// sha256 of files, remembered by path, size and modified time in a JSON file, so a stage
// shared again isn't hashed again. Safe from any thread.
class USDCC_USD_UI_API FileHashes {
public:
    explicit FileHashes(QString file);
    // Empty when the file can't be read.
    QString sha256(const QString& path);
    void save();

private:
    struct Entry {
        qint64 size = 0;
        qint64 modified = 0;
        QString sha256;
    };
    QMutex m_mutex;
    QString m_file;
    QHash<QString, Entry> m_entries;
    bool m_dirty = false;
};

// Fills in the size and hash of every file of `list`, as they are now. Slow: for a worker.
USDCC_USD_UI_API void hashStageFiles(StageFileList& list, FileHashes& hashes);

// Where a member has the stage: the folder that is the list's base there, and the root
// layer's own path when its name isn't the host's (one the user located).
struct USDCC_USD_UI_API FilesHere {
    QString base;
    QString root;

    bool isValid() const { return !base.isEmpty(); }
    QString path(const StageFileList& list, const QString& rel) const;
    // From the root layer's path here: the base is as many folders above it as on the host.
    static FilesHere fromRoot(const StageFileList& list, const QString& rootPath);
};

struct USDCC_USD_UI_API StageFileCheck {
    QStringList missing;    // `rel`s that aren't here
    QStringList different;  // `rel`s of another size, or layers of another content
    QStringList problems;   // URLs: no resolver for the scheme, or it doesn't resolve
    // The list's `localFiles`, by their paths: not at that path here, or not the host's.
    QStringList localMissing;
    QStringList localDifferent;
    qint64 bytes = 0;       // of the missing and the different

    bool ok() const {
        return missing.isEmpty() && different.isEmpty() && problems.isEmpty() && localMissing.isEmpty() &&
               localDifferent.isEmpty();
    }
};
// A member's: what of `list` isn't at `here` as the host has it. A file by its size, a
// layer by its hash as well; a URL by resolving it in `environment`; one of `localFiles`
// at the host's own path. Slow: for a worker.
// `rootIdentifier` is the root layer as this machine opens it.
USDCC_USD_UI_API StageFileCheck checkStageFiles(const StageFileList& list, const FilesHere& here, FileHashes& hashes,
                                                const std::string& rootIdentifier, const std::string& environment);

// A member's copy of a host's stage: <copy>/files/<rel>, with index.json beside it.
// Fills it with what it can without the host: what it holds already, and what is at
// `here` as the host has it (a hard link, or a copy where that fails). Returns the `rel`s
// that must come from the host. Slow: for a worker.
USDCC_USD_UI_API QStringList prepareCopy(const StageFileList& list, const QString& copyFolder, const FilesHere& here,
                                         const StageFileCheck& check);
// Moves `src` to `dst`, replacing what is there; a copy when they are on different volumes.
USDCC_USD_UI_API bool placeFile(const QString& src, const QString& dst);
// Records what files of the copy now are: each `rel` under <copy>/files with its hash.
USDCC_USD_UI_API void recordInCopy(const QString& copyFolder, const QList<std::pair<QString, QString>>& relsAndHashes);
// Removes the copies under `folder` that weren't used for `days`.
USDCC_USD_UI_API void trimCopies(const QString& folder, int days);

// The copies under `folder` (<folder>/from/<key>), Settings > Peers' view of them.
struct USDCC_USD_UI_API CopiesSize {
    int copies = 0;
    qint64 bytes = 0;
};
// How many there are, and what removing them frees: a stage's files and the packs that
// came, but not a hard link to a file of the member's own, which stays where it was.
USDCC_USD_UI_API CopiesSize sizeOfCopies(const QString& folder);
struct USDCC_USD_UI_API ClearedCopies {
    int copies = 0;
    qint64 bytes = 0;  // freed, as sizeOfCopies() counts it
    int kept = 0;  // in use: a stage is open from it, or on its way here
};
// Removes the copies under `folder`, but not one that holds any of `inUse`.
USDCC_USD_UI_API ClearedCopies clearCopies(const QString& folder, const QStringList& inUse);

// The stage at `rootIdentifier` packed into `folder` (UsdUtilsLocalizeAsset), under
// `context`, leaving out what doesn't resolve. Slow: for a worker.
USDCC_USD_UI_API bool packStage(const std::string& rootIdentifier, const QString& folder,
                                const PXR_NS::ArResolverContext& context, QString* error);

// Whether an asset path is a file's full path ("/a/b.usd", "C:/a/b.usd"), which means
// nothing on another machine.
USDCC_USD_UI_API bool isAbsoluteFilePath(const std::string& assetPath);

}  // namespace usdcc::usd::share
