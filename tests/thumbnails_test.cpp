// Thumbnails (docs/in-progress/ASSET_BROWSER.md §4): images read and scaled, the cache on this
// machine, the ones that come with a file, and the service's queue. Runs in usdcc_ui_tests
// (offscreen); those on a server are in thumbnails_server_test.cpp.
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/core/settings.h"
#include "usdcc/usd/color_management.h"
#include "usdcc/usd/linear_exr.h"
#include "usdcc/usd/thumbnail_cache.h"
#include "usdcc/usd/thumbnail_picture.h"
#include "usdcc/usd/thumbnail_service.h"
#include "usdcc/usd/thumbnail_sources.h"

#include <pxr/usd/sdf/zipFile.h>

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>

#include <chrono>
#include <cmath>
#include <string>
#include <thread>
#include <vector>

using namespace usdcc::usd;

namespace {

void writeImage(const QString& file, const QColor& color, int width = 40, int height = 20) {
    QDir().mkpath(QFileInfo(file).absolutePath());
    QImage image(width, height, QImage::Format_RGB32);
    image.fill(color);
    CHECK(image.save(file), "written: %s", qPrintable(file));
}

void writeText(const QString& file, const QByteArray& text) {
    QDir().mkpath(QFileInfo(file).absolutePath());
    QFile out(file);
    CHECK(out.open(QIODevice::WriteOnly) && out.write(text) == text.size(), "written: %s", qPrintable(file));
}

// `version` stands for the file's time: a listing's says when it changed.
ThumbnailRequest requestFor(const QString& file, double version = 1000) {
    return {file, quint64(QFileInfo(file).size()), version, nullptr};
}

template <class Done>
bool waitUntil(Done done) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 10000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

ThumbnailService::State settledState(const ThumbnailService& service, const ThumbnailRequest& file) {
    waitUntil([&]() { return service.state(file) != ThumbnailService::State::Waiting; });
    return service.state(file);
}

ThumbnailService::State ask(ThumbnailService& service, const ThumbnailRequest& file, int side = 64) {
    service.want(&service, {file}, side);
    return settledState(service, file);
}

bool isColor(const QImage& image, const QColor& color) {
    if (image.isNull()) return false;
    const QColor middle = image.pixelColor(image.width() / 2, image.height() / 2);
    return std::abs(middle.red() - color.red()) < 12 && std::abs(middle.green() - color.green()) < 12 &&
           std::abs(middle.blue() - color.blue()) < 12;
}

QStringList everythingIn(const QString& folder) {
    QStringList found;
    QDirIterator each(folder, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (each.hasNext()) found << each.next();
    found.sort();
    return found;
}

using State = ThumbnailService::State;

}  // namespace

USDCC_TEST(thumbnails_read_images) {
    QTemporaryDir dir;
    const QString wide = dir.filePath("wide.png");
    writeImage(wide, Qt::green, 2000, 500);
    const QImage scaled = readThumbnailPicture(wide.toStdString(), {}, nullptr).image;
    CHECK(scaled.size() == QSize(512, 128) && isColor(scaled, Qt::green), "scaled down: %d x %d", scaled.width(), scaled.height());
    const QString small = dir.filePath("small.png");
    writeImage(small, Qt::red);
    CHECK(readThumbnailPicture(small.toStdString(), {}, nullptr).image.size() == QSize(40, 20), "a small one stays as it is");

    // An EXR, which Qt can't read: red above, blue below, and brighter than white.
    if (linearExrAvailable()) {
        const int width = 1200;
        const int height = 600;
        std::vector<float> pixels;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const bool above = y < height / 2;
                pixels.insert(pixels.end(), {above ? 4.0f : 0.0f, 0.0f, above ? 0.0f : 4.0f, 1.0f});
            }
        }
        const std::string exr = dir.filePath("sky.exr").toStdString();
        CHECK(writeLinearExr(exr, pixels.data(), width, height), "an EXR to read");
        const ThumbnailPicture picture = readThumbnailPicture(exr, {}, nullptr);
        CHECK(picture.isLinear && picture.image.size() == QSize(512, 256), "read as linear values: %d x %d", picture.image.width(),
              picture.image.height());
        CHECK(!picture.image.isNull() && picture.image.pixelColor(200, 40) == QColor(Qt::red) &&
                  picture.image.pixelColor(200, 220) == QColor(Qt::blue),
              "the right way up, and clipped");
    }
    // A Radiance HDR: one of the previews' own.
    const QDir hdris(QStringLiteral(USDCC_SOURCE_DIR "/resources/preview/hdri"));
    const QStringList files = hdris.entryList({"*.hdr"}, QDir::Files);
    CHECK(!files.isEmpty(), "a shipped HDRI");
    if (!files.isEmpty()) {
        const QImage sky = readThumbnailPicture(hdris.filePath(files.front()).toStdString(), {}, nullptr).image;
        CHECK(sky.width() == 2 * sky.height() && sky.width() <= kThumbnailSide, "an HDRI: %d x %d", sky.width(), sky.height());
    }
    writeText(dir.filePath("broken.png"), "not a picture");
    CHECK(readThumbnailPicture(dir.filePath("broken.png").toStdString(), {}, nullptr).image.isNull(), "what can't be read is null");
    CHECK(readThumbnailPicture(dir.filePath("missing.exr").toStdString(), {}, nullptr).image.isNull(), "as is what isn't there");
}

USDCC_TEST(thumbnails_cache) {
    QTemporaryDir dir;
    const ThumbnailCache cache(dir.filePath("cache"));
    CHECK(cache.fileFor("/show/tex/wood.png") == dir.filePath("cache/local/show/tex/.asset_info/wood.png.png"), "a disk's: %s",
          qPrintable(cache.fileFor("/show/tex/wood.png")));
    CHECK(cache.fileFor("webdav://studio:80/a?b.png") == dir.filePath("cache/webdav/studio%3A80/.asset_info/a%3Fb.png.png"),
          "a server's, in names every system takes: %s", qPrintable(cache.fileFor("webdav://studio:80/a?b.png")));
    CHECK(!cache.fileFor("webdav://studio/../../out.png").contains("/../"), "never out of its folder: %s",
          qPrintable(cache.fileFor("webdav://studio/../../out.png")));

    QImage image(300, 300, QImage::Format_ARGB32);
    image.fill(Qt::red);
    const ThumbnailSource source{"/show/my  tex: 1/wood.png", 10, 1000, "test 1"};
    CHECK(cache.read(source).isNull(), "a miss");
    CHECK(cache.write(source, image) && isColor(cache.read(source), Qt::red), "a hit");
    ThumbnailSource other = source;
    other.modified = 1001;
    CHECK(cache.read(other).isNull(), "a file changed since is a miss");
    other = source;
    other.size = 11;
    CHECK(cache.read(other).isNull(), "or of another size");
    other = source;
    other.generator = "test 2";
    CHECK(cache.read(other).isNull(), "or made another way");

    // Over the limit, the one made first goes.
    const ThumbnailSource second{"/show/my  tex: 1/stone.png", 10, 1000, "test 1"};
    CHECK(cache.write(second, image), "another");
    QFile first(cache.fileFor(source.path));
    CHECK(first.open(QIODevice::ReadWrite) && first.setFileTime(QDateTime::currentDateTime().addDays(-1), QFileDevice::FileModificationTime),
          "the first is a day old");
    first.close();
    ThumbnailCache(cache.folder(), cache.contents().bytes - 1).trim();
    CHECK(cache.read(source).isNull() && !cache.read(second).isNull() && cache.contents().files == 1, "the oldest is out first");
    CHECK(cache.clear().files == 1 && cache.contents().files == 0 && everythingIn(cache.folder()).isEmpty(), "and all of them");
}

USDCC_TEST(thumbnails_that_come_with_a_file) {
    QTemporaryDir dir;
    const std::string folder = dir.path().toStdString();
    const std::string model = dir.filePath("chair.usda").toStdString();
    writeText(dir.filePath("chair.usda"), "#usda 1.0\n");
    CHECK(folderOfFile(model) == folder && nameOfFile(model) == "chair.usda", "a file's folder and name");
    CHECK(folderOfFile("webdav://studio/tex/a.png") == "webdav://studio/tex/", "a server's folder ends in a slash");
    ThumbnailFolder found = readThumbnailFolder(folder, {});
    CHECK(assetInfoThumbnail(model, found).empty() && otherToolsThumbnail(model, found, {}).empty(), "none");
    CHECK(otherToolsThumbnail(model, found, {"chair.png"}) == folder + "/chair.png", "<name>.png beside it");
    CHECK(otherToolsThumbnail(folder + "/wood.jpg", found, {"wood.png"}).empty(), "which for a picture may be another one");

    writeImage(dir.filePath(".thumbs/256x256/chair.usda.png"), Qt::blue);
    writeImage(dir.filePath(".asset_info/chair.usda.png"), Qt::green);
    found = readThumbnailFolder(folder, {});
    CHECK(otherToolsThumbnail(model, found, {"chair.png"}) == folder + "/.thumbs/256x256/chair.usda.png", ".thumbs before that");
    CHECK(assetInfoThumbnail(model, found) == folder + "/.asset_info/chair.usda.png", "and .asset_info");

    // AssetPreviewsAPI, in a layer and in a package.
    const QByteArray layer = R"(#usda 1.0
(
    defaultPrim = "Chair"
)

def Xform "Chair" (
    prepend apiSchemas = ["AssetPreviewsAPI"]
    assetInfo = {
        dictionary previews = {
            dictionary thumbnails = {
                dictionary default = {
                    asset defaultImage = @./previews/chair.png@
                }
            }
        }
    }
)
{
}
)";
    writeImage(dir.filePath("own/previews/chair.png"), Qt::magenta);
    writeText(dir.filePath("own/chair.usda"), layer);
    const std::string own = assetPreviewsThumbnail(dir.filePath("own/chair.usda").toStdString(), {});
    CHECK(isColor(readThumbnailPicture(own, {}, nullptr).image, Qt::magenta), "a USD file's own: %s", own.c_str());
    CHECK(assetPreviewsThumbnail(model, {}).empty(), "none in one without");
    const std::string package = dir.filePath("own/chair.usdz").toStdString();
    {
        PXR_NS::SdfZipFileWriter writer = PXR_NS::SdfZipFileWriter::CreateNew(package);
        writer.AddFile(dir.filePath("own/chair.usda").toStdString(), "chair.usda");
        writer.AddFile(dir.filePath("own/previews/chair.png").toStdString(), "previews/chair.png");
        CHECK(writer.Save(), "a package");
    }
    const std::string packaged = assetPreviewsThumbnail(package, {});
    CHECK(isColor(readThumbnailPicture(packaged, {}, nullptr).image, Qt::magenta), "a package's: %s", packaged.c_str());

    TestSettings settings;
    ThumbnailService service(dir.filePath("cache"));
    CHECK(ask(service, requestFor(dir.filePath("chair.usda"))) == State::Ready &&
              isColor(service.image(requestFor(dir.filePath("chair.usda")), 64), Qt::green),
          "the service shows .asset_info's");
    CHECK(ask(service, requestFor(dir.filePath("own/chair.usda"))) == State::Ready, "and the file's own");
    CHECK(service.cache().contents().files == 0, "neither is copied into the cache");
}

USDCC_TEST(thumbnails_service_makes_and_keeps) {
    TestSettings settings;
    defineThumbnailSettings();
    QTemporaryDir dir;
    QTemporaryDir cacheDir;
    const QString wood = dir.filePath("wood.png");
    writeImage(wood, Qt::red);
    writeText(dir.filePath("broken.png"), "not a picture");
    writeText(dir.filePath("notes.txt"), "text");
    const QStringList before = everythingIn(dir.path());
    {
        ThumbnailService service(cacheDir.path());
        CHECK(service.state(requestFor(wood)) == State::Unknown, "nothing is looked for by itself");
        CHECK(ask(service, requestFor(wood)) == State::Ready && isColor(service.image(requestFor(wood), 64), Qt::red), "an image");
        CHECK(service.cache().contents().files == 1, "is kept");
        CHECK(ask(service, requestFor(dir.filePath("notes.txt"))) == State::None, "a text has none");

        // A failure is remembered for this version of the file, whatever is there by now.
        const ThumbnailRequest broken = requestFor(dir.filePath("broken.png"));
        CHECK(ask(service, broken) == State::Failed, "a broken one fails");
        writeImage(dir.filePath("broken.png"), Qt::green);
        CHECK(ask(service, broken) == State::Failed, "and isn't tried again");
        CHECK(ask(service, requestFor(dir.filePath("broken.png"), 1001)) == State::Ready, "until it has changed");
    }
    CHECK(everythingIn(dir.path()) == before, "nothing is written beside the files");

    // Another usdcc: from the cache, which says so by a picture the file never had.
    ThumbnailService service(cacheDir.path());
    QImage kept(service.cache().fileFor(wood));
    kept.fill(Qt::blue);
    CHECK(kept.save(service.cache().fileFor(wood), "PNG"), "the kept one, changed by hand");
    CHECK(ask(service, requestFor(wood)) == State::Ready && isColor(service.image(requestFor(wood), 64), Qt::blue), "the kept one is shown");
    CHECK(ask(service, requestFor(wood, 1001)) == State::Ready && isColor(service.image(requestFor(wood, 1001), 64), Qt::red),
          "a changed file's is made again");
}

USDCC_TEST(thumbnails_service_follows_the_view) {
    if (!linearExrAvailable()) return;
    const TestSettings settings;
    defineThumbnailSettings();
    // The setting with no choices, so that it has no config to follow in the tests after this one.
    usdcc::core::Settings::instance().define({.key = kColorViewKey, .category = kColorCategory, .type = usdcc::core::SettingType::String, .defaultValue = std::string()});
    struct Loaded {
        ~Loaded() { ColorManagement::instance().unload(); }
    } const loaded;
    if (!ColorManagement::instance().load(kDefaultColorConfig)) {
        CHECK(false, "the default config loads: %s", ColorManagement::instance().error().c_str());
        return;
    }
    QTemporaryDir dir;
    QTemporaryDir cacheDir;
    const std::vector<float> white{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    const QString exr = dir.filePath("white.exr");
    const QString png = dir.filePath("white.png");
    CHECK(writeLinearExr(exr.toStdString(), white.data(), 2, 2), "an EXR");
    writeImage(png, Qt::white);

    ThumbnailService service(cacheDir.path());
    const auto brightness = [&service](const QString& file) {
        const QImage image = service.image(requestFor(file), 64);
        return image.isNull() ? -1 : image.pixelColor(0, 0).red();
    };
    CHECK(ask(service, requestFor(exr)) == State::Ready && ask(service, requestFor(png)) == State::Ready, "both are read");
    CHECK(brightness(exr) > 250, "white is white in the default view: %d", brightness(exr));

    // The change comes while a file is read: its place in the queue is free again after.
    bool told = false;
    QObject::connect(&service, &ThumbnailService::changed, &service, [&told](const QString& path) { told = told || path.isEmpty(); });
    service.want(&service, {requestFor(exr, 1001)}, 64);
    CHECK(usdcc::core::Settings::instance().setValue(kColorViewKey, std::string("ACES 1.0 - SDR Video")), "another view");
    CHECK(told, "the views are told");
    CHECK(brightness(exr) == -1 && brightness(png) == 255, "the EXR's is made again, the PNG's isn't");
    CHECK(ask(service, requestFor(exr)) == State::Ready && brightness(exr) < 245 && brightness(exr) > 100, "through that view: %d", brightness(exr));
    for (int version = 1002; version < 1010; ++version) {
        CHECK(ask(service, requestFor(exr, version)) == State::Ready, "version %d is read", version);
    }
}

USDCC_TEST(thumbnails_service_queue) {
    TestSettings settings;
    defineThumbnailSettings();
    QTemporaryDir dir;
    QTemporaryDir cacheDir;
    std::vector<ThumbnailRequest> files;
    for (int i = 0; i < 12; ++i) {
        const QString file = dir.filePath(QStringLiteral("%1.png").arg(i, 2, 10, QLatin1Char('0')));
        writeImage(file, Qt::red, 200, 200);
        files.push_back(requestFor(file));
    }
    ThumbnailService service(cacheDir.path());
    // Scrolled away at once: what has started is finished, and that is the first ones.
    service.want(&service, files, 64);
    service.want(&service, {});
    for (const ThumbnailRequest& file : files) settledState(service, file);
    const auto ready = [&]() { return std::count_if(files.begin(), files.end(), [&](const auto& file) { return service.state(file) == State::Ready; }); };
    CHECK(ready() == 4 && service.state(files[0]) == State::Ready && service.state(files[3]) == State::Ready &&
              service.state(files[4]) == State::Unknown,
          "the first are started first, the rest dropped: %d", int(ready()));
    service.want(&service, files, 64);
    CHECK(waitUntil([&]() { return ready() == 12; }), "wanted again, all come: %d", int(ready()));

    // Under never, only what is there is shown; the setting takes effect at once.
    usdcc::core::Settings::instance().setValue(kThumbnailsCreateKey, std::string("never"));
    ThumbnailService held(dir.filePath("other"));
    CHECK(ask(held, files[0]) == State::None, "never makes none");
    writeImage(dir.filePath(".asset_info/00.png.png"), Qt::green);
    held.forgetFolder(dir.path());
    CHECK(ask(held, files[0]) == State::Ready && isColor(held.image(files[0], 64), Qt::green), "but shows one that comes with it");
    CHECK(ask(held, files[1]) == State::None, "and none for its neighbour");
    usdcc::core::Settings::instance().setValue(kThumbnailsCreateKey, std::string("request"));
    CHECK(ask(held, files[1]) == State::Ready, "until it's allowed");

    // A larger tile gets a larger picture, and has the smaller one until then.
    const QString big = dir.filePath("big.png");
    writeImage(big, Qt::red, 1000, 1000);
    CHECK(ask(service, requestFor(big), 64) == State::Ready && service.image(requestFor(big), 500).width() == 128, "small at first");
    service.want(&service, {requestFor(big)}, 500);
    CHECK(waitUntil([&]() { return service.image(requestFor(big), 500).width() == 512; }), "then larger");
}
