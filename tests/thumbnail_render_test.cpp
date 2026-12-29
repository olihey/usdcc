// Thumbnails of models and materials (docs/in-progress/ASSET_BROWSER.md §4.2): what they show, and
// Storm drawing it on a thread of its own. On Qt's offscreen platform Storm draws on macOS, and on
// Linux with an X server; usdcc_thumbnail_render runs these again on the platform the app has there
// (tests/CMakeLists.txt).
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/core/log.h"
#include "usdcc/core/settings.h"
#include "usdcc/usd/mesh_import.h"
#include "usdcc/usd/render/final_renderer.h"
#include "usdcc/usd/render/render_job.h"
#include "usdcc/usd/render/render_scheduler.h"
#include "usdcc/usd/render/render_spec.h"
#include "usdcc/usd/render/thumbnail_renderer.h"
#include "usdcc/usd/shading_preview_widget.h"
#include "usdcc/usd/thumbnail_service.h"
#include "usdcc/usd/thumbnail_scene.h"

#include <pxr/base/gf/frustum.h>
#include <pxr/base/gf/vec4d.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/sphere.h>
#include <pxr/usd/usdLux/lightAPI.h>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QSet>
#include <QTemporaryDir>

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <memory>
#include <optional>
#include <string>

using namespace usdcc::usd;
using usdcc::render::ThumbnailJob;
using usdcc::render::ThumbnailRenderer;
using usdcc::render::ThumbnailResult;
using Kind = ThumbnailResult::Kind;
using PXR_NS::GfRange3d;
using PXR_NS::GfVec3d;
using PXR_NS::SdfPath;

namespace {

void writeText(const QString& file, const QByteArray& text) {
    QDir().mkpath(QFileInfo(file).absolutePath());
    QFile out(file);
    CHECK(out.open(QIODevice::WriteOnly) && out.write(text) == text.size(), "write %s", qPrintable(file));
}

// `root` with a cube 10 up, `body` more prims.
QByteArray cubeFile(const QByteArray& body = {}, const QByteArray& metadata = {}) {
    return "#usda 1.0\n(\n    defaultPrim = \"Cube\"\n" + metadata + ")\n" +
           R"(def Cube "Cube"
{
    double3 xformOp:translate = (0, 10, 0)
    uniform token[] xformOpOrder = ["xformOp:translate"]
}
)" + body;
}

QByteArray materialFile(const char* color, const char* output = "outputs:surface") {
    return QByteArray("#usda 1.0\n(\n    defaultPrim = \"Paint\"\n)\ndef Material \"Paint\"\n{\n    token ") + output +
           ".connect = </Paint/Surface.outputs:surface>\n    def Shader \"Surface\"\n    {\n"
           "        uniform token info:id = \"UsdPreviewSurface\"\n        color3f inputs:diffuseColor = " +
           color + "\n        float inputs:roughness = 0.6\n        token outputs:surface\n    }\n}\n";
}

const char* const kCamera = R"(def Camera "%1"
{
    float2 clippingRange = (0.1, 1000)
    double3 xformOp:translate = (0, 10, 400)
    uniform token[] xformOpOrder = ["xformOp:translate"]
}
)";

QByteArray cameraNamed(const char* name) { return QByteArray(kCamera).replace("%1", name); }

std::string shippedShape() { return (shippedPreviewFolder() + "/shapes/Sphere.usda").toStdString(); }

// An HDRI of 64 x 32, brighter towards the top. For each file Storm works out the light from every
// part of the sky, with 1024 x 512 a billion samples: most of a minute where the CPU draws.
QString smallHdri() {
    static const QTemporaryDir dir;
    const QString file = dir.filePath("sky.hdr");
    if (QFile::exists(file)) return file;
    QByteArray sky = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 32 +X 64\n";
    for (int y = 0; y < 32; ++y) {
        // The last byte is the exponent: 2 at the top, then 0.5.
        const char pixel[] = {'\x80', '\x80', '\x80', y < 12 ? '\x82' : '\x80'};
        for (int x = 0; x < 64; ++x) sky.append(pixel, 4);
    }
    writeText(file, sky);
    return file;
}

ThumbnailScene sceneOf(const PrivateStage& file) { return makeThumbnailScene(file, shippedShape(), smallHdri().toStdString()); }

ThumbnailResult draw(ThumbnailRenderer& renderer, const QString& file, std::uint64_t maxBytes = 0) {
    ThumbnailJob job{.file = file.toStdString(), .context = {}, .maxBytes = maxBytes, .side = 256, .shape = shippedShape(), .hdri = smallHdri().toStdString(), .prepare = {}};
    job.prepare = [name = job.file](const PrivateStage& each) { mesh_import::correctCopy(each.layers.front(), name); };
    std::optional<ThumbnailResult> result;
    renderer.render(std::move(job), [&result](const ThumbnailResult& each) { result = each; });
    QElapsedTimer timer;
    timer.start();
    // The first shader takes seconds to compile, and many of them on a busy machine without a GPU.
    while (!result && timer.elapsed() < 120000) QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 50);
    if (result && qEnvironmentVariableIsSet("USDCC_TEST_PICTURES")) {
        result->image.save(qEnvironmentVariable("USDCC_TEST_PICTURES") + "/" + QFileInfo(file).fileName() + ".png");
    }
    CHECK(result.has_value(), "%s is done in time", qPrintable(QFileInfo(file).fileName()));
    return result.value_or(ThumbnailResult{});
}

// Whether Storm draws here. Only the offscreen platform and Windows may be without it.
bool stormDraws(ThumbnailRenderer& renderer, const QString& cube) {
    const ThumbnailResult result = draw(renderer, cube);
    if (result.kind != Kind::Unavailable) return true;
#ifdef _WIN32
    const bool mayLack = true;
#else
    const bool mayLack = QGuiApplication::platformName() == QLatin1String("offscreen");
#endif
    CHECK(mayLack, "Storm draws on %s: %s", qPrintable(QGuiApplication::platformName()), result.why.c_str());
    std::printf("  no pictures here: %s\n", result.why.c_str());
    return false;
}

// The share of the picture that isn't background.
double covered(const QImage& image) {
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) count += qAlpha(image.pixel(x, y)) > 127;
    }
    return image.isNull() ? 0 : double(count) / (double(image.width()) * image.height());
}

}  // namespace

USDCC_TEST(thumbnail_scene_framing) {
    for (const bool zUp : {false, true}) {
        for (const GfRange3d& bounds : {GfRange3d(GfVec3d(-1), GfVec3d(1)), GfRange3d(GfVec3d(100, 0, 0), GfVec3d(900, 1, 30)),
                                        GfRange3d(GfVec3d(0, 0, 0), GfVec3d(0, 0, 1e-3))}) {
            const ThumbnailView view = thumbnailViewOf(bounds, zUp);
            double most = 0;
            double depth = 0;
            for (size_t i = 0; i < 8; ++i) {
                const GfVec3d at = (view.view * view.projection).Transform(bounds.GetCorner(i));
                most = std::max({most, std::abs(at[0]), std::abs(at[1])});
                depth = std::max(depth, std::abs(at[2]));
            }
            CHECK(most < 1.0 && most > 0.85 && depth < 1.0, "all of it, and large: %f, %f deep", most, depth);
        }
    }
}

USDCC_TEST(thumbnail_scene_camera) {
    QTemporaryDir dir;
    const auto cameraOf = [&](const QByteArray& text) {
        writeText(dir.filePath("shot.usda"), text);
        const PrivateStage file = openPrivateStage(dir.filePath("shot.usda").toStdString());
        const ThumbnailScene scene = sceneOf(file);
        CHECK(scene.stage, "it can be shown: %s", scene.why.c_str());
        return scene.camera.GetString();
    };
    const QByteArray settings = "def RenderSettings \"Settings\"\n{\n    rel camera = </Second>\n}\n";
    CHECK(cameraOf(cubeFile()).empty(), "no camera: the fixed view");
    CHECK(cameraOf(cubeFile(cameraNamed("Only"))) == "/Only", "its only one");
    CHECK(cameraOf(cubeFile(cameraNamed("First") + cameraNamed("Second"))).empty(), "of two, neither");
    CHECK(cameraOf(cubeFile(cameraNamed("First") + cameraNamed("Second") + settings)) == "/Second", "the one its render settings name");
}

USDCC_TEST(thumbnail_scene_what_is_shown) {
    QTemporaryDir dir;
    const auto open = [&](const char* name, const QByteArray& text) {
        writeText(dir.filePath(name), text);
        return openPrivateStage(dir.filePath(name).toStdString());
    };
    const PrivateStage lamp = open("lamp.usda", cubeFile("def SphereLight \"Lamp\"\n{\n    float inputs:intensity = 5000\n}\n"));
    const ThumbnailScene lit = sceneOf(lamp);
    float intensity = -1;
    PXR_NS::UsdLuxLightAPI(lamp.stage->GetPrimAtPath(SdfPath("/Lamp"))).GetIntensityAttr().Get(&intensity);
    CHECK(lit.stage && intensity == 0.0f, "its own lights are off: %f", intensity);

    const PrivateStage red = open("red.usda", materialFile("(1, 0, 0)"));
    const ThumbnailScene paint = sceneOf(red);
    CHECK(paint.stage && paint.material == SdfPath("/Paint"), "a material is on the shape: %s", paint.why.c_str());
    const PrivateStage vray = open("vray.usda", materialFile("(1, 0, 0)", "outputs:vray:surface"));
    const ThumbnailScene other = sceneOf(vray);
    CHECK(!other.stage && !other.why.empty(), "not one for another renderer: %s", other.why.c_str());
    const PrivateStage library = open("library.usda", materialFile("(1, 0, 0)").replace("defaultPrim = \"Paint\"", "doc = \"no default\""));
    CHECK(sceneOf(library).material == SdfPath("/Paint"), "materials alone: the first one");

    const PrivateStage empty = open("empty.usda", "#usda 1.0\ndef Xform \"Nothing\"\n{\n}\n");
    CHECK(!sceneOf(empty).stage, "nothing to draw");
    const PrivateStage proxy = open("proxy.usda", "#usda 1.0\ndef Cube \"Cube\"\n{\n    uniform token purpose = \"proxy\"\n}\n");
    const ThumbnailScene stand = sceneOf(proxy);
    CHECK(stand.stage && stand.proxies, "only a proxy: that");
}

USDCC_TEST(thumbnail_render_models) {
    QTemporaryDir dir;
    ThumbnailRenderer renderer;
    writeText(dir.filePath("cube.usda"), cubeFile());
    if (!stormDraws(renderer, dir.filePath("cube.usda"))) return;

    const ThumbnailResult cube = draw(renderer, dir.filePath("cube.usda"));
    CHECK(cube.kind == Kind::Drawn && cube.image.size() == QSize(256, 256), "a cube: %s", cube.why.c_str());
    CHECK(covered(cube.image) > 0.3 && covered(cube.image) < 0.9, "it fills the picture: %f", covered(cube.image));
    CHECK(qAlpha(cube.image.pixel(1, 1)) == 0 && qAlpha(cube.image.pixel(128, 128)) == 255, "on a transparent background");
    // The top faces the light and the fixed view is from above.
    CHECK(qGray(cube.image.pixel(128, 70)) > 30, "it is lit: %d", qGray(cube.image.pixel(128, 70)));

    writeText(dir.filePath("asset.usda"), "#usda 1.0\n(\n    defaultPrim = \"Asset\"\n)\ndef \"Asset\" (\n    prepend payload = @./cube.usda@\n)\n{\n}\n");
    const ThumbnailResult asset = draw(renderer, dir.filePath("asset.usda"));
    CHECK(asset.kind == Kind::Drawn && covered(asset.image) > 0.3, "what is behind a payload is drawn: %f", covered(asset.image));

    writeText(dir.filePath("shot.usda"), cubeFile(cameraNamed("Shot")));
    const ThumbnailResult shot = draw(renderer, dir.filePath("shot.usda"));
    CHECK(shot.kind == Kind::Drawn && covered(shot.image) < 0.02 && covered(shot.image) > 0, "through its far camera it is small: %f", covered(shot.image));

    CHECK(draw(renderer, dir.filePath("asset.usda"), 100).kind == Kind::TooLarge, "over the limit there is none");
    writeText(dir.filePath("broken.usda"), "not a layer");
    CHECK(draw(renderer, dir.filePath("broken.usda")).kind == Kind::Failed, "a broken file");
    writeText(dir.filePath("empty.usda"), "#usda 1.0\n");
    CHECK(draw(renderer, dir.filePath("empty.usda")).kind == Kind::Nothing, "an empty one");
    CHECK(draw(renderer, dir.filePath("cube.usda")).image == cube.image, "and the next is as before");

    // A stage that is open is neither shown with its edits nor touched.
    const PXR_NS::UsdStageRefPtr open = PXR_NS::UsdStage::Open(dir.filePath("cube.usda").toStdString());
    open->RemovePrim(SdfPath("/Cube"));
    const std::string edited = open->GetRootLayer()->GetIdentifier();
    CHECK(draw(renderer, dir.filePath("cube.usda")).image == cube.image && !open->GetPrimAtPath(SdfPath("/Cube")) &&
              open->GetRootLayer()->IsDirty() && !open->GetPrimAtPath(SdfPath("/__usdccThumbnailLight")),
          "an open stage has nothing to do with it: %s", edited.c_str());
}

USDCC_TEST(thumbnail_render_materials) {
    QTemporaryDir dir;
    ThumbnailRenderer renderer;
    writeText(dir.filePath("red.usda"), materialFile("(0.8, 0.05, 0.05)"));
    writeText(dir.filePath("green.usda"), materialFile("(0.05, 0.8, 0.05)"));
    if (!stormDraws(renderer, dir.filePath("red.usda"))) return;
    const QRgb red = draw(renderer, dir.filePath("red.usda")).image.pixel(128, 128);
    const QRgb green = draw(renderer, dir.filePath("green.usda")).image.pixel(128, 128);
    CHECK(qRed(red) > 2 * qGreen(red) && qAlpha(red) == 255, "red paint: %d %d %d", qRed(red), qGreen(red), qBlue(red));
    CHECK(qGreen(green) > 2 * qRed(green), "green paint: %d %d %d", qRed(green), qGreen(green), qBlue(green));
}

USDCC_TEST(thumbnail_render_formats) {
    ThumbnailRenderer renderer;
    const QString formats = QStringLiteral(USDCC_TEST_DATA_DIR) + "/formats/";
    bool first = true;
    for (const char* name : {"textured_cube.glb", "triangle.gltf", "textured_triangle.obj", "two_materials.fbx"}) {
        if (!mesh_import::canImport(name)) continue;
        if (first && !stormDraws(renderer, formats + name)) return;
        first = false;
        const ThumbnailResult result = draw(renderer, formats + name);
        CHECK(result.kind == Kind::Drawn && covered(result.image) > 0.05, "%s: %f %s", name, covered(result.image), result.why.c_str());
        QSet<QRgb> colors;
        for (int y = 0; y < result.image.height(); ++y) {
            for (int x = 0; x < result.image.width(); ++x) {
                if (qAlpha(result.image.pixel(x, y)) == 255) colors.insert(result.image.pixel(x, y));
            }
        }
        // Without its texture a flat side has one or two, as it has with an emission so bright that
        // all of it is white.
        if (QString(name).contains(QLatin1String("textured")) || QString(name).contains(QLatin1String("materials"))) {
            CHECK(colors.size() > 20, "%s has its texture: %d colors", name, int(colors.size()));
        }
    }
}

USDCC_TEST(thumbnail_render_stops) {
    QTemporaryDir dir;
    writeText(dir.filePath("cube.usda"), cubeFile());
    int done = 0;
    {
        ThumbnailRenderer renderer;
        for (int i = 0; i < 20; ++i) {
            renderer.render({.file = dir.filePath("cube.usda").toStdString(), .context = {}, .maxBytes = 0, .side = 64, .shape = {}, .hdri = {}, .prepare = {}},
                            [&done](const ThumbnailResult&) { ++done; });
        }
        CHECK(renderer.busy(), "it has work");
    }
    QCoreApplication::processEvents();
    CHECK(done == 0, "nothing arrives once it has gone: %d", done);
}

namespace {

using State = ThumbnailService::State;

// `version` stands for the file's time.
ThumbnailRequest requestFor(const QString& file, double version = 1000) {
    return {file, quint64(QFileInfo(file).size()), version, nullptr};
}

template <class Done>
bool waitUntil(Done done) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 120000) QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 20);
    return done();
}

State settled(const ThumbnailService& service, const ThumbnailRequest& file) {
    waitUntil([&] { return service.state(file) != State::Waiting; });
    return service.state(file);
}

State ask(ThumbnailService& service, const ThumbnailRequest& file) {
    service.want(&service, {file}, 64);
    return settled(service, file);
}

void create(const char* value) { usdcc::core::Settings::instance().setValue(kThumbnailsCreateKey, std::string(value)); }

// Why the service made none, as its last toast says, for a check that fails.
struct LastToast {
    struct Sink : usdcc::core::LogSink {
        void onRecord(const usdcc::core::LogRecord& record) override {
            if (record.toast && record.category == "usdcc.assets") message = record.message;
        }
        std::string message = "no toast";
    };
    LastToast() { usdcc::core::LogHub::instance().addSink(sink, false); }
    ~LastToast() { usdcc::core::LogHub::instance().removeSink(sink.get()); }
    LastToast(const LastToast&) = delete;
    LastToast& operator=(const LastToast&) = delete;
    std::shared_ptr<Sink> sink = std::make_shared<Sink>();
};

}  // namespace

USDCC_TEST(thumbnail_service_renders) {
    TestSettings settings;
    defineThumbnailSettings();
    QTemporaryDir dir;
    QTemporaryDir cacheDir;
    const QString cube = dir.filePath("cube.usda");
    writeText(cube, cubeFile());
    writeText(dir.filePath("red.usda"), materialFile("(0.8, 0.05, 0.05)"));
    writeText(dir.filePath("empty.usda"), "#usda 1.0\n");
    const auto kept = [&] { return ThumbnailCache(cacheDir.path()).contents().files; };
    {
        ThumbnailRenderer renderer;
        if (!stormDraws(renderer, cube)) {
            // The views get their icons, and the app goes on.
            create("local");
            ThumbnailService service(cacheDir.path());
            service.setHdri(smallHdri());
            CHECK(ask(service, requestFor(cube)) == State::None, "none where Storm can't draw");
            service.make({requestFor(cube)}, true);
            CHECK(settled(service, requestFor(cube)) == State::None && !service.isMaking(requestFor(cube)), "nor when it's asked for");
            return;
        }
    }

    ThumbnailService service(cacheDir.path());
    service.setHdri(smallHdri());
    CHECK(ask(service, requestFor(cube)) == State::None && kept() == 0, "under request a model isn't rendered by itself");
    service.make({requestFor(cube)}, true);
    CHECK(service.isMaking(requestFor(cube)) && service.state(requestFor(cube)) == State::Waiting, "Render Thumbnail does it");
    CHECK(settled(service, requestFor(cube)) == State::Ready && kept() == 1 && !service.isMaking(requestFor(cube)), "and it is kept");
    CHECK(service.image(requestFor(cube), 512).width() == 512, "at its full size: %d", service.image(requestFor(cube), 512).width());
    {
        ThumbnailService other(cacheDir.path());
        other.setHdri(smallHdri());
        CHECK(ask(other, requestFor(cube)) == State::Ready, "for the next usdcc");
    }

    create("local");
    CHECK(ask(service, requestFor(dir.filePath("red.usda"))) == State::Ready && kept() == 2, "under local by itself, a material too");
    CHECK(ask(service, requestFor(dir.filePath("empty.usda"))) == State::None, "one with nothing in it keeps its icon");

    // Again: in place of the one kept, which is told from it by its color.
    QImage blue(service.cache().fileFor(cube));
    blue.fill(Qt::blue);
    CHECK(blue.save(service.cache().fileFor(cube), "PNG"), "the kept one, changed by hand");
    ThumbnailService again(cacheDir.path());
    again.setHdri(smallHdri());
    const auto isBlue = [&] { return again.image(requestFor(cube), 64).pixelColor(32, 32) == QColor(Qt::blue); };
    CHECK(ask(again, requestFor(cube)) == State::Ready && isBlue(), "the kept one is shown");
    again.make({requestFor(cube)}, false);
    CHECK(waitUntil([&] { return !again.isMaking(requestFor(cube)); }) && isBlue(), "Render Missing Thumbnails leaves it");
    const LastToast toast;
    again.make({requestFor(cube)}, true);
    CHECK(waitUntil([&] { return !again.isMaking(requestFor(cube)); }), "Render Thumbnail ends");
    CHECK(!isBlue(), "and doesn't leave it: %s", toast.sink->message.c_str());

    create("never");
    again.make({requestFor(cube, 1001)}, true);
    CHECK(!again.isMaking(requestFor(cube, 1001)) && ask(again, requestFor(cube, 1001)) == State::None, "never makes none, asked or not");
}

USDCC_TEST(thumbnail_service_render_order) {
    TestSettings settings;
    defineThumbnailSettings();
    create("local");
    QTemporaryDir dir;
    QTemporaryDir cacheDir;
    std::vector<ThumbnailRequest> files;
    for (int i = 0; i < 8; ++i) {
        const QString file = dir.filePath(QStringLiteral("%1.usda").arg(i));
        writeText(file, cubeFile());
        files.push_back(requestFor(file));
    }
    {
        ThumbnailRenderer renderer;
        if (!stormDraws(renderer, files[0].path)) return;
    }
    ThumbnailService service(cacheDir.path());
    service.setHdri(smallHdri());
    QStringList order;
    QObject::connect(&service, &ThumbnailService::changed, &service, [&](const QString& path) {
        for (const ThumbnailRequest& file : files) {
            if (file.path == path && service.state(file) == State::Ready && !order.contains(path)) order << path;
        }
    });
    service.want(&service, files, 64);
    CHECK(waitUntil([&] { return !order.isEmpty(); }), "the first is there");
    // Scrolled on to the last two; the one before them is asked for.
    service.make({files[5]}, true);
    service.want(&service, {files[7], files[6]}, 64);
    // Of the others, those being looked for, drawn or kept at this moment still count as waiting.
    std::vector<ThumbnailRequest> dropped;
    std::copy_if(files.begin(), files.begin() + 5, std::back_inserter(dropped), [&](const ThumbnailRequest& file) { return service.state(file) == State::Unknown; });
    CHECK(waitUntil([&] { return service.state(files[6]) == State::Ready && service.state(files[7]) == State::Ready; }), "what is on screen comes");
    CHECK(order.indexOf(files[5].path) < order.indexOf(files[7].path) && order.indexOf(files[7].path) < order.indexOf(files[6].path),
          "the one asked for, then in the view's order: %s", qPrintable(order.join(' ')));
    for (const ThumbnailRequest& file : dropped) CHECK(service.state(file) == State::Unknown, "%s, scrolled away, isn't rendered", qPrintable(file.path));
}

// Scrolled on before the files are looked for: no event is handled in between.
USDCC_TEST(thumbnail_service_scrolled_away_while_looking) {
    TestSettings settings;
    defineThumbnailSettings();
    create("local");
    QTemporaryDir dir;
    QTemporaryDir cacheDir;
    std::vector<ThumbnailRequest> files;
    for (int i = 0; i < 5; ++i) {
        const QString file = dir.filePath(QStringLiteral("%1.usda").arg(i));
        writeText(file, cubeFile());
        files.push_back(requestFor(file));
    }
    {
        ThumbnailRenderer renderer;
        if (!stormDraws(renderer, files[0].path)) return;
    }
    ThumbnailService service(cacheDir.path());
    service.setHdri(smallHdri());
    // As many as are looked for at once.
    const std::vector<ThumbnailRequest> away(files.begin(), files.begin() + 4);
    service.want(&service, away, 64);
    service.want(&service, {files[4]}, 64);
    const auto noneWaits = [&] {
        return std::none_of(files.begin(), files.end(), [&](const ThumbnailRequest& file) { return service.state(file) == State::Waiting; });
    };
    CHECK(waitUntil(noneWaits), "all come to an end");
    CHECK(service.state(files[4]) == State::Ready, "what is on screen comes");
    for (const ThumbnailRequest& file : away) CHECK(service.state(file) == State::Unknown, "%s isn't rendered", qPrintable(file.path));
    CHECK(ask(service, files[0]) == State::Ready, "until a view wants it again");
}

namespace {

// A final render that goes on until it is cancelled.
class Endless : public usdcc::render::FinalRenderer {
public:
    std::string id() const override { return "test.endless"; }
    std::string name() const override { return "Endless"; }
    Capabilities capabilities() const override { return {true, true}; }
    std::vector<std::string> namespaces() const override { return {"endless"}; }
    std::vector<usdcc::render::RenderSettingField> settingsSchema() const override { return {}; }
    struct Handle : usdcc::render::RenderTaskHandle {
        void cancel() override {}
    };
    std::unique_ptr<usdcc::render::RenderTaskHandle> start(const usdcc::render::RenderTask&, usdcc::render::TaskCallbacks) override {
        return std::make_unique<Handle>();
    }
};

}  // namespace

USDCC_TEST(thumbnail_service_final_render_first) {
    namespace render = usdcc::render;
    TestSettings settings;
    defineThumbnailSettings();
    QTemporaryDir dir;
    QTemporaryDir cacheDir;
    const QString cube = dir.filePath("cube.usda");
    writeText(cube, cubeFile(cameraNamed("Shot")));
    {
        ThumbnailRenderer renderer;
        if (!stormDraws(renderer, cube)) return;
    }
    render::FinalRenderers::instance().add(std::make_shared<Endless>());
    const PXR_NS::UsdStageRefPtr stage = PXR_NS::UsdStage::CreateInMemory("shot.usda");
    stage->GetRootLayer()->TransferContent(PXR_NS::SdfLayer::FindOrOpen(cube.toStdString()));
    const PXR_NS::UsdPrim prim = stage->GetPrimAtPath(render::createRenderSettings(stage));
    render::setJobOption(prim, render::jobattr::renderer, PXR_NS::VtValue(std::string("test.endless")));
    render::setJobOption(prim, render::jobattr::output, PXR_NS::VtValue((dir.path() + "/<stage>").toStdString()));
    render::JobRequest request;
    request.stage = stage;
    std::string error;
    const render::RenderJobPtr job = render::makeRenderJob(request, &error);
    CHECK(job, "a job: %s", error.c_str());
    if (job) {
        render::RenderScheduler& scheduler = render::RenderScheduler::instance();
        scheduler.submit(job);
        CHECK(waitUntil([&] { return !scheduler.running().empty(); }), "a final render runs");
        ThumbnailService service(cacheDir.path());
        service.setHdri(smallHdri());
        service.make({requestFor(cube)}, true);
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 1000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        CHECK(service.isMaking(requestFor(cube)), "the thumbnail waits");
        scheduler.cancel(job->id);
        CHECK(settled(service, requestFor(cube)) == State::Ready, "and comes once the render has ended");
        scheduler.clearEnded();
    }
    render::FinalRenderers::instance().remove("test.endless");
}
