#include "usdcc/usd/thumbnail_service.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/core/toast.h"
#include "usdcc/core/worker.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/color_management.h"
#include "usdcc/usd/mesh_import.h"
#include "usdcc/usd/render/render_scheduler.h"
#include "usdcc/usd/render/thumbnail_renderer.h"
#include "usdcc/usd/shading_preview_widget.h"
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
constexpr const char* kLocal = "local";
constexpr const char* kAlways = "always";

// Files read at once: enough for a disk, few enough for a server and for the rest of the app.
constexpr int kMaxRunning = 4;
constexpr int kMemoryKilobytes = 256 * 1024;
constexpr int kWritesPerTrim = 200;

// A change here makes the thumbnails kept from before be made again.
const QString kImageGenerator = QStringLiteral("image 1");
const QString kModelGenerator = QStringLiteral("model 1");

// Images are kept at a few sizes, so that a tile that grows a little needs no other.
int sizeClass(int side) { return side <= 128 ? 128 : side <= 256 ? 256
                                                                 : kThumbnailSide; }

QString imageKey(const QString& version, int side) { return QStringLiteral("%1|%2").arg(side).arg(version); }

std::string createSetting() {
    const core::Settings& settings = core::Settings::instance();
    return settings.definition(kThumbnailsCreateKey) ? settings.get<std::string>(kThumbnailsCreateKey) : kRequest;
}

// What has to be rendered: a USD file, or one an import reads.
bool isModelFile(const std::string& path) { return !isImageFile(path) && (isUsdFile(path) || mesh_import::canImport(path)); }

// On this machine: one a peer renders doesn't need its GPU.
bool finalRenderRuns() {
    const std::vector<render::RenderScheduler::RunningTask> tasks = render::RenderScheduler::instance().running();
    return std::any_of(tasks.begin(), tasks.end(), [](const auto& task) { return dynamic_cast<const render::LocalWorker*>(task.worker) != nullptr; });
}

QImage scaledTo(const QImage& image, int side) {
    if (std::max(image.width(), image.height()) <= side) return image;
    return image.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation);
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
                                    "request: of images on this computer or a share. local: of models and materials there "
                                    "too, which are rendered in the background, up to 200 MB each. always: also of files on "
                                    "servers, which downloads each one of up to 64 MB and what it references. Render "
                                    "Thumbnail in a file's menu makes one with any of them but never. A thumbnail that "
                                    "comes with a file is shown with all of them.",
                     .type = SettingType::Choice,
                     .defaultValue = std::string(kRequest),
                     .choices = {kNever, kRequest, kLocal, kAlways}});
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
    bool toRender = false;
};

ThumbnailService::ThumbnailService(QString cacheFolder, QObject* parent)
    : QObject(parent), m_cacheFolder(std::move(cacheFolder)), m_images(kMemoryKilobytes) {
    m_settings = core::Settings::instance().changed.connect([this](const std::string& key) {
        if (key == kThumbnailsCreateKey) {
            m_none.clear();
            // The views want theirs again if they are still made.
            std::erase_if(m_renders, [](const Render& each) { return !each.asked || !mayMake(); });
            if (!mayMake()) {
                m_asked.clear();
                m_unanswered.clear();
                m_problems.clear();
            }
        } else if (key == kColorDisplayKey || key == kColorViewKey) {
            m_shownView.reset();
        } else {
            return;
        }
        Q_EMIT changed({});
    });
    // The renderer's OpenGL has to go before Qt's own does.
    if (QCoreApplication* app = QCoreApplication::instance()) {
        connect(app, &QCoreApplication::aboutToQuit, this, [this] {
            m_quitting = true;
            m_renderer.reset();
        });
    }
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
    return wanted || running || isMaking(file) ? State::Waiting : State::Unknown;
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
    if (!files.empty()) {
        QHash<QString, int> places;
        for (size_t i = 0; i < files.size(); ++i) places.insert(versionOf(files[i]), int(i));
        m_wanted.insert(m_wanted.begin(), Wanted{view, std::move(files), sizeClass(side), context, std::move(places)});
    }
    // What none of them wants any more isn't rendered.
    std::erase_if(m_renders, [this](const Render& each) { return !each.asked && !isWanted(each.version); });
    startNext();
}

bool ThumbnailService::isWanted(const QString& version) const {
    return std::any_of(m_wanted.begin(), m_wanted.end(), [&version](const Wanted& view) { return view.places.contains(version); });
}

bool ThumbnailService::canMake(const QString& path) { return isImageFile(path.toStdString()) || isModelFile(path.toStdString()); }

bool ThumbnailService::mayMake() { return createSetting() != kNever; }

void ThumbnailService::make(std::vector<ThumbnailRequest> files, bool again, const PXR_NS::ArResolverContext& context) {
    if (!mayMake()) return;
    QStringList paths;
    for (ThumbnailRequest& file : files) {
        const QString version = versionOf(file);
        if (m_unanswered.contains(version) || !canMake(file.path)) continue;
        m_none.remove(version);
        m_failed.remove(version);
        m_unanswered.insert(version);
        // One a view waits for is this one.
        std::erase_if(m_renders, [&version](const Render& each) { return each.version == version; });
        paths << file.path;
        m_asked.push_back({std::move(file), again, context});
    }
    startNext();
    for (const QString& path : paths) Q_EMIT changed(path);
}

bool ThumbnailService::isMaking(const ThumbnailRequest& file) const {
    const QString version = versionOf(file);
    return m_unanswered.contains(version) || (m_rendering && m_rendering->version == version) ||
           std::any_of(m_renders.begin(), m_renders.end(), [&version](const Render& each) { return each.version == version; });
}

void ThumbnailService::startNext() {
    while (!m_asked.empty() && m_running.size() < kMaxRunning) {
        const Asked asked = std::move(m_asked.front());
        m_asked.pop_front();
        start(asked.file, kThumbnailSide, asked.context, true, asked.again);
    }
    for (Wanted& view : m_wanted) {
        size_t looked = 0;
        for (; looked < view.files.size() && m_running.size() < kMaxRunning; ++looked) {
            const ThumbnailRequest& file = view.files[looked];
            const QString version = versionOf(file);
            const QString key = imageKey(version, view.side);
            if (m_failed.contains(version) || m_none.contains(version) || m_running.contains(key) || m_images.contains(key)) continue;
            if (isMaking(file)) continue;
            start(file, view.side, view.context);
        }
        view.files.erase(view.files.begin(), view.files.begin() + std::ptrdiff_t(looked));
    }
    renderNext();
}

void ThumbnailService::start(const ThumbnailRequest& file, int side, const PXR_NS::ArResolverContext& context, bool asked, bool again) {
    const QString version = versionOf(file);
    m_running.insert(imageKey(version, side));
    const std::string path = file.path.toStdString();
    const bool remote = !isLocalAssetPath(path);
    const std::string create = createSetting();
    // Reading the file itself: not from a server, unless that's asked for or it's small enough.
    const bool mayRead = !remote || asked || (create == kAlways && file.size <= kMaxServerFile);
    const bool mayScale = mayRead && create != kNever;
    const bool mayRender = asked || (mayRead && m_canRender && (create == kLocal || create == kAlways));

    std::shared_ptr<Folder>& folder = m_folders[qs(folderOfFile(path))];
    if (!folder) folder = std::make_shared<Folder>();

    // Linear values look as the view of the moment shows them, so the view is part of the record.
    std::shared_ptr<const ImageTransform> transform;
    QString generator = isImageFile(path) ? kImageGenerator : kModelGenerator;
    if (isLinearFile(file.path)) {
        transform = ColorManagement::instance().imageTransform();
        generator += QLatin1Char(' ') + shownView();
    }
    const ThumbnailSource source{file.path, file.size, file.modified, generator};

    core::runOnWorker(
        this, {.category = "usdcc.assets", .what = "Looking for a thumbnail", .ownThread = remote},
        [path, folder, context, source, transform, beside = file.beside, cache = cache(), side, mayRead, mayScale, mayRender, again]() {
            std::call_once(folder->once, [&] { folder->found = readThumbnailFolder(folderOfFile(path), context); });
            const auto read = [&](const std::string& thumbnail) {
                return thumbnail.empty() ? QImage() : readThumbnailPicture(thumbnail, context, transform.get()).image;
            };
            // In the order of docs/in-progress/ASSET_BROWSER.md §4.1.
            QImage image = read(assetInfoThumbnail(path, folder->found));
            if (image.isNull() && mayRead) image = read(assetPreviewsThumbnail(path, context));
            if (image.isNull()) image = read(otherToolsThumbnail(path, folder->found, beside ? *beside : std::set<std::string>()));
            if (image.isNull() && !again) image = cache.read(source);
            if (!image.isNull()) return Outcome{scaledTo(image, side)};
            if (!isImageFile(path)) return Outcome{.toRender = mayRender && isModelFile(path)};
            if (!mayScale) return Outcome{};
            image = readThumbnailPicture(path, context, transform.get()).image;
            if (image.isNull()) return Outcome{.failed = true};
            return Outcome{scaledTo(image, side), false, cache.write(source, image)};
        },
        [this, file, context, asked, version, side](const std::optional<Outcome>& outcome) {
            if (!outcome || !outcome->toRender) {
                finish(file.path, version, side, outcome.value_or(Outcome{.failed = true}), asked);
                return;
            }
            m_running.remove(imageKey(version, side));
            // Under never, set since: the views are told by the setting.
            // What was asked for while this looked is on its way already, and what every view
            // scrolled away from meanwhile is looked for again when one wants it.
            const bool toRender = asked || (isWanted(version) && !isMaking(file));
            if (mayMake() && !m_quitting && toRender) m_renders.push_back({file, version, side, context, asked});
            startNext();
        });
}

void ThumbnailService::finish(const QString& path, const QString& version, int side, const Outcome& outcome, bool asked) {
    m_running.remove(imageKey(version, side));
    if (!outcome.image.isNull()) {
        // One made again: the smaller ones are of the last.
        for (const int each : {128, 256, kThumbnailSide}) {
            if (asked) m_images.remove(imageKey(version, each));
        }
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
    if (asked) answered(version, outcome.failed ? tr("%1: it can't be read").arg(qs(nameOfFile(path.toStdString()))) : QString());
    startNext();
    Q_EMIT changed(path);
}

void ThumbnailService::renderNext() {
    if (m_rendering || m_renders.empty() || m_quitting) return;
    if (!m_renderer) {
        m_renderer = std::make_unique<render::ThumbnailRenderer>();
        const auto freed = [this] { renderNext(); };
        connect(&render::RenderScheduler::instance(), &render::RenderScheduler::jobEnded, this, freed);
        connect(&render::RenderScheduler::instance(), &render::RenderScheduler::jobChanged, this, freed);
    }
    if (finalRenderRuns()) return;

    // Those asked for in their order, then what the view that asked last shows first.
    const auto place = [this](const Render& each) {
        if (each.asked) return std::pair(-1, 0);
        for (size_t i = 0; i < m_wanted.size(); ++i) {
            if (const auto found = m_wanted[i].places.constFind(each.version); found != m_wanted[i].places.cend()) return std::pair(int(i), *found);
        }
        return std::pair(int(m_wanted.size()), 0);
    };
    const auto next = std::min_element(m_renders.begin(), m_renders.end(), [&place](const Render& a, const Render& b) { return place(a) < place(b); });
    m_rendering = std::move(*next);
    m_renders.erase(next);

    render::ThumbnailJob job;
    job.file = m_rendering->file.path.toStdString();
    job.context = m_rendering->context;
    job.maxBytes = m_rendering->asked ? 0 : kMaxModel;
    job.side = kThumbnailSide;
    // The same for every material, whatever the previews are set to.
    const std::string shipped = shippedPreviewFolder().toStdString();
    job.shape = shipped + "/shapes/" + kDefaultPreviewShape + ".usda";
    job.hdri = m_hdri.isEmpty() ? shipped + "/hdri/" + kDefaultPreviewHdri + ".hdr" : m_hdri.toStdString();
    job.prepare = [name = job.file](const PrivateStage& file) { mesh_import::correctCopy(file.layers.front(), name); };
    m_renderer->render(std::move(job), [this](const render::ThumbnailResult& result) {
        const Render done = std::move(*m_rendering);
        m_rendering.reset();
        rendered(done, result);
    });
}

void ThumbnailService::rendered(const Render& render, const render::ThumbnailResult& result) {
    using Kind = render::ThumbnailResult::Kind;
    if (result.kind == Kind::Unavailable) m_canRender = false;
    if (result.kind == Kind::Drawn) {
        // Its place among the running until it is on the disk.
        m_running.insert(imageKey(render.version, render.side));
        const ThumbnailSource source{render.file.path, render.file.size, render.file.modified, kModelGenerator};
        core::runOnWorker(
            this, {.category = "usdcc.assets", .what = "Keeping a thumbnail"},
            [image = result.image, source, cache = cache(), side = render.side] {
                return Outcome{scaledTo(image, side), false, cache.write(source, image)};
            },
            [this, name = render.file.path, version = render.version, side = render.side, asked = render.asked](const std::optional<Outcome>& outcome) {
                finish(name, version, side, outcome.value_or(Outcome{.failed = true}), asked);
            });
        startNext();
        return;
    }
    if (result.kind == Kind::Failed) {
        m_failed.insert(render.version);
    } else {
        m_none.insert(render.version, qs(folderOfFile(render.file.path.toStdString())));
    }
    if (render.asked) answered(render.version, tr("%1: %2").arg(qs(nameOfFile(render.file.path.toStdString())), qs(result.why)));
    startNext();
    Q_EMIT changed(render.file.path);
}

void ThumbnailService::answered(const QString& version, const QString& problem) {
    m_unanswered.remove(version);
    if (!problem.isEmpty()) m_problems << problem;
    if (!m_unanswered.isEmpty() || m_problems.isEmpty()) return;
    const QStringList problems = std::exchange(m_problems, {});
    const core::ToastRequest toast{.kind = core::ToastKind::Warning,
                                   .title = problems.size() == 1 ? "No thumbnail" : std::to_string(problems.size()) + " files have no thumbnail"};
    USDCC_LOG_TOAST_AS(core::LogLevel::Warning, "usdcc.assets", toast, "{}", problems.join(QLatin1Char('\n')).toStdString());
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
