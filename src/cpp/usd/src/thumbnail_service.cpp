#include "usdcc/usd/thumbnail_service.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/core/toast.h"
#include "usdcc/core/worker.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/color_management.h"
#include "usdcc/usd/thumbnail_picture.h"
#include "usdcc/usd/thumbnail_sources.h"

#include <QApplication>
#include <QDir>
#include <QMessageBox>
#include <QPointer>

#include <algorithm>
#include <mutex>
#include <optional>
#include <utility>

namespace usdcc::usd {

namespace {

using usdcc::core::qs;

constexpr const char* kNever = "never";
constexpr const char* kRequest = "request";
constexpr const char* kAlways = "always";

// Files read at once: enough for a disk, few enough for a server and for the rest of the app.
constexpr int kMaxRunning = 4;
constexpr int kMemoryKilobytes = 256 * 1024;
constexpr int kWritesPerTrim = 200;

// A change here makes the thumbnails kept from before be made again.
const QString kImageGenerator = QStringLiteral("image 1");

// Images are kept at a few sizes, so that a tile that grows a little needs no other.
int sizeClass(int side) { return side <= 128 ? 128 : side <= 256 ? 256
                                                                 : kThumbnailSide; }

QString imageKey(const QString& version, int side) { return QStringLiteral("%1|%2").arg(side).arg(version); }

std::string createSetting() {
    const core::Settings& settings = core::Settings::instance();
    return settings.definition(kThumbnailsCreateKey) ? settings.get<std::string>(kThumbnailsCreateKey) : kRequest;
}

bool isLinearFile(const QString& path) {
    return path.endsWith(QStringLiteral(".exr"), Qt::CaseInsensitive) || path.endsWith(QStringLiteral(".hdr"), Qt::CaseInsensitive);
}

void clearThumbnailCache() {
    const ThumbnailCache cache = ThumbnailService::instance().cache();
    const QString question = QObject::tr("Remove every thumbnail usdcc made (%1) from %2?\n\nThey are made again when they are next shown.")
                                 .arg(core::byteSizeText(qint64(cache.contents().bytes)), QDir::toNativeSeparators(cache.folder()));
    if (QMessageBox::question(QApplication::activeWindow(), QObject::tr("Clear Thumbnail Cache"), question,
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
        return;
    }
    core::runOnWorker(
        qApp, {.category = "usdcc.assets", .what = "Clearing the thumbnail cache"}, [cache] { return cache.clear(); },
        [](const std::optional<ThumbnailCache::Contents>& removed) {
            if (!removed) return;  // the log says why
            ThumbnailService::instance().forgetAll();
            const core::ToastRequest toast{.kind = core::ToastKind::Success, .title = "Thumbnail cache cleared"};
            USDCC_LOG_TOAST_AS(core::LogLevel::Info, "usdcc.assets", toast, "Removed {} {} ({}).", removed->files,
                               removed->files == 1 ? "thumbnail" : "thumbnails",
                               core::byteSizeText(qint64(removed->bytes)).toStdString());
        });
}

}  // namespace

void defineThumbnailSettings(core::Settings& settings) {
    using core::SettingType;
    settings.define({.key = kThumbnailsCreateKey,
                     .category = "Assets",
                     .group = "Thumbnails",
                     .label = "Make thumbnails",
                     .description = "Which thumbnails usdcc makes by itself, for the files on screen. never: none. "
                                    "request: of images on this computer or a share. always: of images on servers too, "
                                    "which downloads each one of up to 64 MB. A thumbnail that comes with a file is shown "
                                    "with any of them.",
                     .type = SettingType::Choice,
                     .defaultValue = std::string(kRequest),
                     .choices = {kNever, kRequest, kAlways}});
    settings.define({.key = kThumbnailsClearKey,
                     .category = "Assets",
                     .group = "Thumbnails",
                     .label = "Thumbnails made",
                     .description = "They are in " + QDir::toNativeSeparators(ThumbnailService::instance().cache().folder()).toStdString() +
                                    ", up to 1 GB: those made longest ago go first.",
                     .type = SettingType::Action,
                     .defaultValue = std::string("Clear Thumbnail Cache"),
                     .action = clearThumbnailCache});
}

// What a folder has, listed once by the first worker that needs it.
struct ThumbnailService::Folder {
    std::once_flag once;
    ThumbnailFolder found;
};

struct ThumbnailService::Outcome {
    QImage image;
    bool failed = false;
    bool written = false;
};

ThumbnailService::ThumbnailService(QString cacheFolder, QObject* parent)
    : QObject(parent), m_cacheFolder(std::move(cacheFolder)), m_images(kMemoryKilobytes) {
    m_settings = core::Settings::instance().changed.connect([this](const std::string& key) {
        if (key == kThumbnailsCreateKey) {
            m_none.clear();
        } else if (key == kColorDisplayKey || key == kColorViewKey) {
            m_shownView.reset();
        } else {
            return;
        }
        Q_EMIT changed({});
    });
}

ThumbnailService::~ThumbnailService() = default;

ThumbnailService& ThumbnailService::instance() {
    static QPointer<ThumbnailService> service;
    if (!service) service = new ThumbnailService({}, QCoreApplication::instance());
    return *service;
}

ThumbnailCache ThumbnailService::cache() const {
    return ThumbnailCache(m_cacheFolder.isEmpty() ? ui::userCacheFolder() + QStringLiteral("/thumbnails") : m_cacheFolder);
}

const QString& ThumbnailService::shownView() const {
    if (!m_shownView) {
        const DisplayView shown = ColorManagement::instance().displayView();
        m_shownView = QStringLiteral("%1 / %2").arg(qs(shown.display), qs(shown.view));
    }
    return *m_shownView;
}

QString ThumbnailService::versionOf(const ThumbnailRequest& file) const {
    return QStringLiteral("%1|%2|%3|%4")
        .arg(QString::number(file.size), QString::number(file.modified, 'f', 0), isLinearFile(file.path) ? shownView() : QString(), file.path);
}

ThumbnailService::State ThumbnailService::state(const ThumbnailRequest& file) const {
    const QString version = versionOf(file);
    if (!image(file, 0).isNull()) return State::Ready;
    if (m_failed.contains(version)) return State::Failed;
    if (m_none.contains(version)) return State::None;
    const bool wanted = std::any_of(m_wanted.begin(), m_wanted.end(), [&](const Wanted& view) {
        return std::any_of(view.files.begin(), view.files.end(), [&](const ThumbnailRequest& each) { return versionOf(each) == version; });
    });
    const bool running = std::any_of(m_running.begin(), m_running.end(), [&version](const QString& key) { return key.endsWith(version); });
    return wanted || running ? State::Waiting : State::Unknown;
}

QImage ThumbnailService::image(const ThumbnailRequest& file, int side) const {
    const QString version = versionOf(file);
    // The size asked for, then the larger ones, then what there is.
    for (const int each : {sizeClass(side), 256, kThumbnailSide, 128}) {
        if (const QImage* image = m_images.object(imageKey(version, each))) return *image;
    }
    return {};
}

void ThumbnailService::want(const QObject* view, std::vector<ThumbnailRequest> files, int side, const PXR_NS::ArResolverContext& context) {
    m_wanted.erase(std::remove_if(m_wanted.begin(), m_wanted.end(), [view](const Wanted& each) { return each.view == view; }), m_wanted.end());
    if (files.empty()) return;
    m_wanted.insert(m_wanted.begin(), Wanted{view, std::move(files), sizeClass(side), context});
    startNext();
}

void ThumbnailService::startNext() {
    for (Wanted& view : m_wanted) {
        size_t looked = 0;
        for (; looked < view.files.size() && m_running.size() < kMaxRunning; ++looked) {
            const ThumbnailRequest& file = view.files[looked];
            const QString version = versionOf(file);
            const QString key = imageKey(version, view.side);
            if (m_failed.contains(version) || m_none.contains(version) || m_running.contains(key) || m_images.contains(key)) continue;
            start(file, view.side, view.context);
        }
        view.files.erase(view.files.begin(), view.files.begin() + std::ptrdiff_t(looked));
    }
}

void ThumbnailService::start(const ThumbnailRequest& file, int side, const PXR_NS::ArResolverContext& context) {
    const QString version = versionOf(file);
    m_running.insert(imageKey(version, side));
    const std::string path = file.path.toStdString();
    const bool remote = !isLocalAssetPath(path);
    const std::string create = createSetting();
    // Reading the file itself: not from a server, unless that's asked for and it's small enough.
    const bool mayRead = !remote || (create == kAlways && file.size <= kMaxServerFile);
    const bool mayMake = mayRead && create != kNever;

    std::shared_ptr<Folder>& folder = m_folders[qs(folderOfFile(path))];
    if (!folder) folder = std::make_shared<Folder>();

    // Linear values look as the view of the moment shows them, so the view is part of the record.
    std::shared_ptr<const ImageTransform> transform;
    QString generator = kImageGenerator;
    if (isLinearFile(file.path)) {
        transform = ColorManagement::instance().imageTransform();
        generator += QLatin1Char(' ') + shownView();
    }
    const ThumbnailSource source{file.path, file.size, file.modified, generator};

    core::runOnWorker(
        this, {.category = "usdcc.assets", .what = "Looking for a thumbnail", .ownThread = remote},
        [path, folder, context, source, transform, beside = file.beside, cache = cache(), side, mayRead, mayMake]() {
            const auto scaled = [side](const QImage& image) {
                if (std::max(image.width(), image.height()) <= side) return image;
                return image.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            };
            std::call_once(folder->once, [&] { folder->found = readThumbnailFolder(folderOfFile(path), context); });
            const auto read = [&](const std::string& thumbnail) {
                return thumbnail.empty() ? QImage() : readThumbnailPicture(thumbnail, context, transform.get()).image;
            };
            // In the order of docs/in-progress/ASSET_BROWSER.md §4.1.
            QImage image = read(assetInfoThumbnail(path, folder->found));
            if (image.isNull() && mayRead) image = read(assetPreviewsThumbnail(path, context));
            if (image.isNull()) image = read(otherToolsThumbnail(path, folder->found, beside ? *beside : std::set<std::string>()));
            if (image.isNull()) image = cache.read(source);
            if (!image.isNull()) return Outcome{scaled(image)};
            if (!mayMake || !isImageFile(path)) return Outcome{};
            image = readThumbnailPicture(path, context, transform.get()).image;
            if (image.isNull()) return Outcome{.failed = true};
            return Outcome{scaled(image), false, cache.write(source, image)};
        },
        [this, name = file.path, version, side](const std::optional<Outcome>& outcome) {
            finish(name, version, side, outcome.value_or(Outcome{.failed = true}));
        });
}

void ThumbnailService::finish(const QString& path, const QString& version, int side, const Outcome& outcome) {
    m_running.remove(imageKey(version, side));
    if (!outcome.image.isNull()) {
        m_images.insert(imageKey(version, side), new QImage(outcome.image), std::max<int>(1, int(outcome.image.sizeInBytes() / 1024)));
    } else if (outcome.failed) {
        m_failed.insert(version);
    } else {
        m_none.insert(version, qs(folderOfFile(path.toStdString())));
    }
    if (outcome.written && m_written++ % kWritesPerTrim == 0) {
        core::runOnWorker(
            this, {.category = "usdcc.assets", .what = "Trimming the thumbnail cache"}, [cache = cache()] { cache.trim(); }, [](bool) {});
    }
    startNext();
    Q_EMIT changed(path);
}

void ThumbnailService::forgetFolder(const QString& folder) {
    // As folderOfFile() spells it.
    const QString name = qs(folderOfFile(fileInFolder(folder.toStdString(), "x")));
    m_folders.remove(name);
    m_none.removeIf([&name](const auto& each) { return each.value() == name; });
}

void ThumbnailService::forgetAll() {
    m_folders.clear();
    m_none.clear();
    m_images.clear();
    Q_EMIT changed({});
}

}  // namespace usdcc::usd
