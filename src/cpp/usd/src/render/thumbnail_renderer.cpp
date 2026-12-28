#include "usdcc/usd/render/thumbnail_renderer.h"

#include "usdcc/core/log.h"
#include "usdcc/usd/render/hydra_final_renderer.h"
#include "usdcc/usd/tf_diagnostic_bridge.h"
#include "usdcc/usd/thumbnail_scene.h"

#include <pxr/base/gf/range2f.h>
#include <pxr/base/gf/rect2i.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/errorMark.h>
#include <pxr/imaging/cameraUtil/framing.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/tokens.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/usdImaging/usdImagingGL/engine.h>
#include <pxr/usdImaging/usdImagingGL/renderParams.h>

#include <QMetaObject>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <utility>

namespace usdcc::render {

namespace {

// Storm draws in one go, but loads what it found in the first frame in the next one or two.
constexpr int kLeastFrames = 3;
constexpr int kMostFrames = 50;

QImage imageOf(const FloatImage& pixels) {
    QImage image(pixels.width, pixels.height, QImage::Format_ARGB32);
    const auto byte = [](float value) { return int(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f)); };
    for (int y = 0; y < pixels.height; ++y) {
        const float* from = pixels.row(y);
        auto* to = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < pixels.width; ++x, from += 4) {
            // An edge is mixed with the background's black.
            const float share = from[3] > 0.0f ? 1.0f / std::min(from[3], 1.0f) : 0.0f;
            to[x] = qRgba(byte(from[0] * share), byte(from[1] * share), byte(from[2] * share), byte(from[3]));
        }
    }
    return image;
}

bool isBlank(const FloatImage& pixels) {
    for (int y = 0; y < pixels.height; ++y) {
        const float* row = pixels.row(y);
        for (int x = 0; x < pixels.width; ++x) {
            if (row[x * 4 + 3] > 0.0f) return false;
        }
    }
    return true;
}

}  // namespace

class ThumbnailRenderer::Thread : public QThread {
public:
    struct Work {
        ThumbnailJob job;
        std::function<void(const ThumbnailResult&)> done;
    };

    explicit Thread(ThumbnailRenderer* owner) : m_owner(owner) {
        setObjectName(QStringLiteral("usdcc thumbnails"));
#ifndef __APPLE__
        // Storm draws with OpenGL, and Qt makes a surface on the UI thread only. On macOS it draws
        // with Metal and needs neither.
        QSurfaceFormat format = QSurfaceFormat::defaultFormat();
        if (format.version() < std::pair(4, 5)) {
            // A program that asks for none of its own gets what the app does (startup.cpp).
            format.setVersion(4, 5);
            format.setProfile(QSurfaceFormat::CompatibilityProfile);
            format.setOption(QSurfaceFormat::DeprecatedFunctions);
        }
        m_surface.setFormat(format);
        m_surface.create();
        m_context = std::make_unique<QOpenGLContext>();
        m_context->setFormat(format);
        if (!m_context->create()) m_context.reset();
        if (m_context) m_context->moveToThread(this);
#endif
    }

    ~Thread() override {
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_all();
        wait();
    }

    void add(Work work) {
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_work.push_back(std::move(work));
        }
        m_wake.notify_all();
    }

protected:
    void run() override {
        const bool current = m_context && m_context->makeCurrent(&m_surface);
        while (std::optional<Work> work = next()) {
            ThumbnailResult result;
            try {
                result = draw(work->job, current);
            } catch (const std::exception& error) {
                result = {ThumbnailResult::Kind::Failed, {}, error.what()};
            }
            QMetaObject::invokeMethod(
                m_owner,
                [owner = m_owner, done = std::move(work->done), made = std::move(result)] {
                    --owner->m_unfinished;
                    done(made);
                },
                Qt::QueuedConnection);
        }
        m_shape = {};
        if (current) m_context->doneCurrent();
        m_context.reset();
    }

private:
    std::optional<Work> next() {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_wake.wait(lock, [this] { return m_stop || !m_work.empty(); });
        if (m_stop) return {};
        Work work = std::move(m_work.front());
        m_work.pop_front();
        return work;
    }

    // Why Storm can't draw here; empty when it can. Looked at once.
    const std::string& problem(bool current) {
        if (!m_problem) {
#ifdef __APPLE__
            (void)current;
            m_problem = PXR_NS::Hgi::IsSupported() ? "" : "Storm has no Metal here";
#else
            m_problem = !current ? "there is no OpenGL here" : PXR_NS::Hgi::IsSupported() ? ""
                                                                                          : "Storm needs a newer OpenGL than there is here";
#endif
            if (!m_problem->empty()) USDCC_LOG_INFO("usdcc.assets", "No thumbnails of models and materials are made: {}", *m_problem);
        }
        return *m_problem;
    }

    // The layer a material's shape is read into, kept for the next one.
    std::string shapeLayer(const std::string& file) {
        if (m_shapeFile != file) {
            m_shape = usdcc::usd::openPrivateStage(file);
            m_shape.stage.Reset();
            m_shapeFile = file;
        }
        return m_shape.layers.empty() ? std::string() : m_shape.layers.front()->GetIdentifier();
    }

    ThumbnailResult draw(const ThumbnailJob& job, bool current) {
        using Kind = ThumbnailResult::Kind;
        PXR_NS::TfErrorMark errors;
        struct Clear {
            ~Clear() { mark.Clear(); }
            PXR_NS::TfErrorMark& mark;
        } const clear{errors};
        // What is wrong with a file someone looks past isn't the Log's business.
        const usdcc::usd::QuietDiagnostics quiet;

        if (const std::string& why = problem(current); !why.empty()) return {Kind::Unavailable, {}, why};
        const usdcc::usd::PrivateStage file = usdcc::usd::openPrivateStage(job.file, job.context, job.maxBytes);
        if (!file.stage) return {file.tooLarge ? Kind::TooLarge : Kind::Failed, {}, file.error};
        if (job.prepare) job.prepare(file);
        const usdcc::usd::ThumbnailScene scene = usdcc::usd::makeThumbnailScene(file, shapeLayer(job.shape), job.hdri);
        if (!scene.stage) return {Kind::Nothing, {}, scene.why};
        if (m_stop) return {};

        const int side = job.side;
        PXR_NS::UsdImagingGLEngine::Parameters parameters;
        parameters.rendererPluginId = PXR_NS::TfToken("HdStormRendererPlugin");
        PXR_NS::UsdImagingGLEngine engine(parameters);
        engine.SetEnablePresentation(false);
        engine.SetRendererAov(PXR_NS::HdAovTokens->color);
        engine.SetRenderBufferSize(PXR_NS::GfVec2i(side, side));
        engine.SetFraming(PXR_NS::CameraUtilFraming(PXR_NS::GfRange2f(PXR_NS::GfVec2f(0.0f), PXR_NS::GfVec2f(float(side))),
                                                    PXR_NS::GfRect2i(PXR_NS::GfVec2i(0), side, side)));
        engine.SetCameraState(scene.view.view, scene.view.projection);
        engine.SetRendererSetting(PXR_NS::HdRenderSettingsTokens->domeLightCameraVisibility, PXR_NS::VtValue(false));

        PXR_NS::UsdImagingGLRenderParams params;
        params.frame = scene.time;
        params.enableLighting = true;
        params.showProxy = scene.proxies;
        params.showRender = true;
        params.clearColor = PXR_NS::GfVec4f(0.0f);
        params.colorCorrectionMode = PXR_NS::HdxColorCorrectionTokens->sRGB;
        params.cullStyle = PXR_NS::UsdImagingGLCullStyle::CULL_STYLE_NOTHING;
        for (int frame = 0; frame < kLeastFrames || (!engine.IsConverged() && frame < kMostFrames); ++frame) {
            if (m_stop) return {};
            engine.Render(scene.stage->GetPseudoRoot(), params);
        }
        PXR_NS::HdRenderBuffer* buffer = engine.GetAovRenderBuffer(PXR_NS::HdAovTokens->color);
        if (!buffer) return {Kind::Failed, {}, "Storm gave no picture"};
        buffer->Resolve();
        FloatImage pixels;
        if (!readRenderBuffer(*buffer, PixelRect{0, 0, side, side}, &pixels)) return {Kind::Failed, {}, "Storm's picture can't be read"};
        if (isBlank(pixels)) return {Kind::Nothing, {}, "there is nothing to see in it"};
        return {Kind::Drawn, imageOf(pixels), {}};
    }

    ThumbnailRenderer* m_owner;
    QOffscreenSurface m_surface;
    std::unique_ptr<QOpenGLContext> m_context;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::deque<Work> m_work;
    std::atomic<bool> m_stop{false};
    // The render thread's own.
    std::optional<std::string> m_problem;
    std::string m_shapeFile;
    usdcc::usd::PrivateStage m_shape;
};

ThumbnailRenderer::ThumbnailRenderer(QObject* parent) : QObject(parent) {}

ThumbnailRenderer::~ThumbnailRenderer() = default;

void ThumbnailRenderer::render(ThumbnailJob job, std::function<void(const ThumbnailResult&)> done) {
    if (!m_thread) {
        m_thread = std::make_unique<Thread>(this);
        // The views and the renders someone waits for go first.
        m_thread->start(QThread::LowPriority);
    }
    ++m_unfinished;
    m_thread->add({std::move(job), std::move(done)});
}

}  // namespace usdcc::render
