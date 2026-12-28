#pragma once

// Thumbnails of files, for the views that show them (docs/in-progress/ASSET_BROWSER.md §4): the one
// that comes with a file, else the one kept on this machine, else one made here when Settings >
// Assets > Thumbnails allows it. A view says which files it wants as it scrolls and draws what is
// there; the rest is done on workers, and what has to be rendered on a thread of its own, one at a
// time. From the UI thread only.

#include "usdcc/core/export.h"
#include "usdcc/core/settings.h"
#include "usdcc/usd/thumbnail_cache.h"

#include <pxr/usd/ar/resolverContext.h>

#include <QCache>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <deque>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace usdcc::render {
class ThumbnailRenderer;
struct ThumbnailResult;
}  // namespace usdcc::render

namespace usdcc::usd {

// Which thumbnails usdcc makes by itself: "never", "request" (of images on this machine or a
// share), "local" (of models and materials there too) or "always" (on servers too).
inline constexpr const char* kThumbnailsCreateKey = "Thumbnails/create";
inline constexpr const char* kThumbnailsClearKey = "Thumbnails/clearCache";  // a button

// Settings > Assets > Thumbnails.
USDCC_USD_UI_API void defineThumbnailSettings(core::Settings& settings = core::Settings::instance());

// A file as its folder's listing has it.
struct USDCC_USD_UI_API ThumbnailRequest {
    QString path;         // on disk, or a server's logical path
    quint64 size = 0;     // in bytes
    double modified = 0;  // seconds since the epoch; 0 when not known
    // The names in its folder, among which another tool's thumbnail may be. May be null.
    std::shared_ptr<const std::set<std::string>> beside;
};

class USDCC_USD_UI_API ThumbnailService : public QObject {
    Q_OBJECT

public:
    // The largest file on a server that is downloaded for its thumbnail by itself.
    static constexpr quint64 kMaxServerFile = quint64(64) * 1024 * 1024;
    // The largest model rendered by itself: the file with the layers it brings in.
    static constexpr quint64 kMaxModel = quint64(200) * 1024 * 1024;

    // `cacheFolder` empty: thumbnails/ in the user's cache folder.
    explicit ThumbnailService(QString cacheFolder = {}, QObject* parent = nullptr);
    ~ThumbnailService() override;
    // The app's.
    static ThumbnailService& instance();

    // An HDRI for models and materials in place of the shipped one, which takes Storm most of a
    // minute per file without a GPU. For tests: the cache doesn't tell the two apart.
    void setHdri(const QString& file) { m_hdri = file; }

    enum class State {
        Unknown,  // not looked for
        Waiting,  // wanted or on its way
        Ready,
        None,    // the file has none, and none is made for it
        Failed,  // the file couldn't be read: not tried again for this version of it
    };
    State state(const ThumbnailRequest& file) const;
    // At least `side` pixels on its longer side when the file has that many, or the nearest there
    // is until that has come. Null when there is none (yet).
    QImage image(const ThumbnailRequest& file, int side) const;

    // The files `view` shows or is about to, the first the most urgent, in place of what it wanted
    // before: what it no longer wants isn't started. None once the view is done.
    void want(const QObject* view, std::vector<ThumbnailRequest> files, int side = 0,
              const PXR_NS::ArResolverContext& context = {});

    // Whether usdcc can make one of the file at `path`, by its name: of an image, a USD file or
    // what an import reads.
    static bool canMake(const QString& path);
    // Whether the settings let it.
    static bool mayMake();
    // Render Thumbnail: makes those of `files` whatever their size and wherever they are, before
    // any the views want. A thumbnail that comes with a file stays its thumbnail. `again`: in
    // place of the one made before.
    void make(std::vector<ThumbnailRequest> files, bool again, const PXR_NS::ArResolverContext& context = {});
    // Whether the file's is being made or waits for its turn.
    bool isMaking(const ThumbnailRequest& file) const;

    // `folder` is listed again: a thumbnail put there since is found.
    void forgetFolder(const QString& folder);

    ThumbnailCache cache() const;
    // Everything kept in memory; the views want it again.
    void forgetAll();

Q_SIGNALS:
    // The state of the file at `path`; of any file when it's empty.
    void changed(const QString& path);

private:
    struct Folder;
    struct Outcome;
    struct Wanted {
        const QObject* view = nullptr;
        std::vector<ThumbnailRequest> files;
        int side = 0;
        PXR_NS::ArResolverContext context;
        QHash<QString, int> places;  // of all it wants, by version
    };
    // What make() was asked for.
    struct Asked {
        ThumbnailRequest file;
        bool again = false;
        PXR_NS::ArResolverContext context;
    };
    // One that has to be rendered.
    struct Render {
        ThumbnailRequest file;
        QString version;
        int side = 0;
        PXR_NS::ArResolverContext context;
        bool asked = false;
    };
    // One version of a file, and for linear values of the view that shows them.
    QString versionOf(const ThumbnailRequest& file) const;
    const QString& shownView() const;
    // Whether a view wants the file of `version`, looked for already or not.
    bool isWanted(const QString& version) const;
    void startNext();
    void start(const ThumbnailRequest& file, int side, const PXR_NS::ArResolverContext& context, bool asked = false, bool again = false);
    // `version` as it was at the start: the view may have changed since.
    void finish(const QString& path, const QString& version, int side, const Outcome& outcome, bool asked);
    // The next one to render, unless one is being rendered or a final render runs.
    void renderNext();
    void rendered(const Render& render, const render::ThumbnailResult& result);
    // Takes one that was asked for off the list. Once it is empty, says which couldn't be made.
    void answered(const QString& version, const QString& problem = {});

    QString m_cacheFolder;
    QString m_hdri;  // empty: the shipped one
    std::vector<Wanted> m_wanted;  // the view that asked last first
    QSet<QString> m_running;  // by version and side
    QCache<QString, QImage> m_images;  // by version and side, its cost in KB
    QHash<QString, QString> m_none;    // by version, the file's folder
    QSet<QString> m_failed;            // by version
    QHash<QString, std::shared_ptr<Folder>> m_folders;
    mutable std::optional<QString> m_shownView;  // the display and view, until they change
    std::deque<Asked> m_asked;                   // not started
    QSet<QString> m_unanswered;                  // by version, all that are asked for
    QStringList m_problems;                      // why some of those couldn't be made
    std::vector<Render> m_renders;               // waiting for the renderer
    std::optional<Render> m_rendering;
    std::unique_ptr<render::ThumbnailRenderer> m_renderer;  // from the first one on
    bool m_canRender = true;                     // until it is known that Storm can't here
    bool m_quitting = false;
    int m_written = 0;  // since the cache was last trimmed
    core::Signal<const std::string&>::Connection m_settings;
};

}  // namespace usdcc::usd
