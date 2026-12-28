#pragma once

// The thumbnails usdcc made and keeps on this machine (docs/in-progress/ASSET_BROWSER.md §4.3):
// <folder>/<host and path>/.asset_info/<file name>.png, each with a record of what it was made
// from. Its functions are safe on any thread, and in several usdcc at once.

#include "usdcc/core/export.h"

#include <QImage>
#include <QString>

namespace usdcc::usd {

// What a thumbnail was made from. One made from another version of the file isn't used.
struct USDCC_USD_UI_API ThumbnailSource {
    QString path;         // on disk, or a server's logical path
    quint64 size = 0;     // of the file, in bytes
    double modified = 0;  // seconds since the epoch; 0 when the server doesn't say
    QString generator;    // what made it, with its version
};

class USDCC_USD_UI_API ThumbnailCache {
public:
    static constexpr quint64 kDefaultLimit = quint64(1024) * 1024 * 1024;

    explicit ThumbnailCache(QString folder, quint64 limit = kDefaultLimit) : m_folder(std::move(folder)), m_limit(limit) {}

    const QString& folder() const { return m_folder; }
    // Where the thumbnail of the file at `path` is, or would be.
    QString fileFor(const QString& path) const;
    // Null when there is none made from this version of the file.
    QImage read(const ThumbnailSource& source) const;
    bool write(const ThumbnailSource& source, const QImage& image) const;

    // Removes the ones made longest ago until the rest is within the limit.
    void trim() const;
    struct Contents {
        int files = 0;
        quint64 bytes = 0;
    };
    Contents contents() const;
    // Removes them all; what was removed.
    Contents clear() const;

private:
    QString m_folder;
    quint64 m_limit;
};

}  // namespace usdcc::usd
