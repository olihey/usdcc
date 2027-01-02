#include "viewport_layers.h"

#include "usdcc/core/log.h"
#include "usdcc/usd/renderer_settings.h"
#include "usdcc/usd/viewport_render_params.h"

#include <pxr/base/gf/vec2i.h>
#include <pxr/base/gf/vec4d.h>
#include <pxr/base/vt/value.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/tokens.h>

#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLFramebufferObject>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>

#include <algorithm>
#include <chrono>
#include <exception>
#include <thread>
#include <utility>

namespace usdcc::usd {

namespace {
// One triangle that covers the viewport, made from gl_VertexID: no vertex buffer.
constexpr const char* kFullScreenVertex = R"(#version 330 core
out vec2 uv;
void main() {
    vec2 corner = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    uv = corner;
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
)";

// A layer's picture is premultiplied by its alpha, so the opacity takes all four down.
constexpr const char* kBlendFragment = R"(#version 330 core
uniform sampler2D picture;
uniform float opacity;
in vec2 uv;
layout(location = 0) out vec4 fragColor;
void main() {
    fragColor = texture(picture, uv) * opacity;
}
)";

// Depth Tested: the same where the layer isn't behind what is already there. Both depths are
// compared as distances from the camera, as a line on a surface is a little behind or in front
// of it. The nearer one stays, for what is drawn after the layers.
constexpr const char* kDepthTestedFragment = R"(#version 330 core
uniform sampler2D picture;
uniform sampler2D pictureDepth;
uniform sampler2D targetDepth;
uniform float opacity;
uniform vec4 depthRows;  // of the projection: (z to z, 1 to z, z to w, 1 to w)
uniform float tolerance;
in vec2 uv;
layout(location = 0) out vec4 fragColor;

float distanceOf(float depth) {
    float z = depth * 2.0 - 1.0;
    return (depthRows.y - z * depthRows.w) / (depthRows.x - z * depthRows.z);
}

void main() {
    vec4 color = texture(picture, uv);
    if (color.a <= 0.0) discard;
    float mine = texture(pictureDepth, uv).r;
    float there = texture(targetDepth, uv).r;
    float distanceThere = distanceOf(there);
    if (mine > there && distanceOf(mine) > distanceThere + abs(distanceThere) * tolerance) discard;
    fragColor = color * opacity;
    gl_FragDepth = min(mine, there);
}
)";

// How far behind what is there a pixel may be and still count as on it, as a fraction of the
// distance: the selection overlay's.
constexpr float kDepthTolerance = 0.003f;
// Never behind: the layer is drawn everywhere, and leaves its depth where it's the nearer one.
constexpr float kAnyDepth = 1e30f;

// A framebuffer's depth as a texture, which a shader can read.
class DepthCopy {
public:
    DepthCopy() = default;
    ~DepthCopy() { release(); }
    DepthCopy(const DepthCopy&) = delete;
    DepthCopy& operator=(const DepthCopy&) = delete;

    // Takes `size` of it from `origin` on. Leaves another framebuffer bound.
    void take(unsigned int framebuffer, const QPoint& origin, const QSize& size) {
        auto* gl = QOpenGLContext::currentContext()->extraFunctions();
        if (size != m_size) {
            release();
            m_size = size;
            gl->glGenTextures(1, &m_texture);
            gl->glBindTexture(GL_TEXTURE_2D, m_texture);
            // The format of the framebuffers it's copied from, which a depth blit asks for.
            gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, size.width(), size.height(), 0, GL_DEPTH_STENCIL,
                             GL_UNSIGNED_INT_24_8, nullptr);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            gl->glGenFramebuffers(1, &m_framebuffer);
            gl->glBindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
            gl->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, m_texture, 0);
            const GLenum none = GL_NONE;
            gl->glDrawBuffers(1, &none);
            gl->glReadBuffer(GL_NONE);
        }
        gl->glDisable(GL_SCISSOR_TEST);
        gl->glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
        gl->glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_framebuffer);
        gl->glBlitFramebuffer(origin.x(), origin.y(), origin.x() + size.width(), origin.y() + size.height(), 0, 0,
                              size.width(), size.height(), GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    }
    unsigned int texture() const { return m_texture; }
    void release() {
        QOpenGLContext* context = QOpenGLContext::currentContext();
        if (context && m_framebuffer) context->extraFunctions()->glDeleteFramebuffers(1, &m_framebuffer);
        if (context && m_texture) context->functions()->glDeleteTextures(1, &m_texture);
        m_framebuffer = m_texture = 0;
        m_size = {};
    }

private:
    unsigned int m_framebuffer = 0;
    unsigned int m_texture = 0;
    QSize m_size;
};

// Clears the framebuffer bound now to nothing: transparent, and the depth far unless it's to
// stay.
void clearToNothing(const QSize& size, bool depthToo) {
    QOpenGLContext* context = QOpenGLContext::currentContext();
    if (!context) return;
    auto* gl = context->functions();
    gl->glViewport(0, 0, size.width(), size.height());
    gl->glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    gl->glClearDepthf(1.0f);
    gl->glClear(GL_COLOR_BUFFER_BIT | (depthToo ? GL_DEPTH_BUFFER_BIT : 0));
}
}  // namespace

struct ViewportLayers::Engine {
    std::string id;  // the layer's
    PXR_NS::TfToken renderer;
    std::unique_ptr<ViewportHydra> hydra;
    std::unique_ptr<QOpenGLFramebufferObject> framebuffer;
    RendererHalt halt = RendererHalt::None;
    bool settingsDue = true;
    RendererSettingValues settings;  // the layer's, as last handed over
    std::optional<PXR_NS::SdfPathVector> selected;  // the same
    KeptPicture picture;             // what the framebuffer has
    bool displayReferred = false;  // its color is 8-bit: no view transform
    bool redrawDue = false;        // the last frame found that out, after drawing with the other
    bool drawn = false;            // in the last frame
    bool ahead = false;            // drawMirrorLines() has dealt with it for the next draw()
    int failures = 0;              // in a row: reset by a frame that draws
};

struct ViewportLayers::Blender {
    QOpenGLShaderProgram over, depthTested;
    QOpenGLVertexArrayObject vao;
    DepthCopy layerDepth, targetDepth;  // for depthTested only
    bool ready = false;

    Blender() {
        ready = build(over, kBlendFragment) && build(depthTested, kDepthTestedFragment) && vao.create();
    }
    static bool build(QOpenGLShaderProgram& program, const char* fragment) {
        if (program.addShaderFromSourceCode(QOpenGLShader::Vertex, kFullScreenVertex) &&
            program.addShaderFromSourceCode(QOpenGLShader::Fragment, fragment) && program.link()) {
            return true;
        }
        USDCC_LOG_WARNING("usdcc.viewport", "A shader that blends a viewport's layers didn't build: {}",
                          program.log().toStdString());
        return false;
    }
};

const char* layerBlendName(LayerBlend blend) {
    switch (blend) {
        case LayerBlend::DepthTested: return "depthTested";
        case LayerBlend::Over: break;
    }
    return "over";
}

std::optional<LayerBlend> layerBlendFromName(const QString& name) {
    for (const LayerBlend blend : kLayerBlends) {
        if (name == QLatin1String(layerBlendName(blend))) return blend;
    }
    return std::nullopt;
}

QString layerBlendLabel(LayerBlend blend) {
    switch (blend) {
        case LayerBlend::DepthTested: return QStringLiteral("Depth Tested");
        case LayerBlend::Over: break;
    }
    return QStringLiteral("Over");
}

HudProgress rendererProgress(const ViewportHydra& hydra) {
    HudProgress progress;
    const PXR_NS::VtDictionary stats = hydra.renderStats();
    if (const auto it = stats.find("progressText"); it != stats.end() && it->second.IsHolding<std::string>())
        progress.text = QString::fromStdString(it->second.UncheckedGet<std::string>());
    if (const auto it = stats.find("percentDone"); it != stats.end()) {
        const PXR_NS::VtValue& value = it->second;
        if (value.IsHolding<double>())
            progress.percentDone = value.UncheckedGet<double>();
        else if (value.IsHolding<float>())
            progress.percentDone = value.UncheckedGet<float>();
        else if (value.IsHolding<int>())
            progress.percentDone = value.UncheckedGet<int>();
    }
    return progress;
}

bool KeptPicture::stands(const PictureOf& wanted, const ViewportHydra& hydra) const {
    return m_finished && m_of == wanted && hydra.isConverged();
}

void KeptPicture::drawn(PictureOf of, const ViewportHydra& hydra) {
    m_of = std::move(of);
    m_finished = hydra.isConverged();
}

void KeptPicture::drop() {
    m_of.reset();
    m_finished = false;
}

ViewportLayers::ViewportLayers(MakeEngine makeEngine) : m_makeEngine(std::move(makeEngine)) {
    if (!m_makeEngine) {
        m_makeEngine = [](const PXR_NS::TfToken& renderer) { return makeViewportHydra(renderer, "a viewport's layer"); };
    }
}

ViewportLayers::~ViewportLayers() = default;

ViewportLayers::Engine* ViewportLayers::engineFor(const ViewportLayer& layer, std::string* problem) {
    auto found = std::find_if(m_engines.begin(), m_engines.end(), [&](const auto& engine) { return engine->id == layer.id; });
    Engine* engine = nullptr;
    if (found == m_engines.end()) {
        engine = m_engines.emplace_back(std::make_unique<Engine>()).get();
        engine->id = layer.id;
        engine->renderer = layer.renderer;
    } else {
        engine = found->get();
    }
    if (engine->hydra) return engine;
    engine->hydra = m_makeEngine(layer.renderer);
    engine->halt = RendererHalt::None;
    engine->settingsDue = true;
    engine->displayReferred = false;
    engine->selected.reset();
    engine->picture.drop();
    // makeViewportHydra() gives Hydra's default for a renderer that can't be made.
    if (engine->hydra && engine->hydra->rendererId() == layer.renderer) {
        USDCC_LOG_INFO("usdcc.viewport", "Viewport layer: {}", viewportRendererDisplayName(layer.renderer));
        return engine;
    }
    engine->hydra.reset();
    *problem = "its renderer isn't available";
    return nullptr;
}

void ViewportLayers::render(Engine& engine, const ViewportLayer& layer, const Frame& frame) {
    ViewportHydra& hydra = *engine.hydra;
    if (engine.settingsDue || engine.settings != layer.settings) {
        engine.settingsDue = false;
        engine.settings = layer.settings;
        engine.picture.drop();
        // The dome light lights the layer, and its map stays out of the picture: it would cover
        // what is under it (docs/in-progress/VIEWPORT_LAYERS.md §4).
        hydra.setRendererSetting(PXR_NS::HdRenderSettingsTokens->domeLightCameraVisibility, PXR_NS::VtValue(false));
        for (const auto& [key, value] : rendererSettingValuesWith(layer.renderer, layer.settings)) {
            if (key != PXR_NS::HdRenderSettingsTokens->domeLightCameraVisibility && hydra.rendererSetting(key) != value) {
                hydra.setRendererSetting(key, value);
            }
        }
    }
    QSize size = frame.size;
    if (layer.renderScale) {
        const auto [width, height] = scaledBufferSize(frame.fullSize.width(), frame.fullSize.height(), *layer.renderScale);
        size = QSize(width, height);
    }
    const bool drawsModes = HydraViewportWindow::rendererDrawsShadingModes(layer.renderer);
    const ShadingMode shading = drawsModes ? layer.shading : ShadingMode::SmoothShaded;
    PXR_NS::UsdImagingGLRenderParams params = frame.params;
    params.drawMode = drawModeFor(shading);
    params.highlight = false;
    if (engine.displayReferred) params.colorCorrectionMode = PXR_NS::HdxColorCorrectionTokens->disabled;

    PictureOf wanted;
    wanted.stageSerial = frame.stageSerial;
    wanted.params = params;
    wanted.view = frame.view;
    wanted.projection = frame.projection;
    wanted.lens = frame.lens;
    wanted.shutter = frame.shutter;
    wanted.lights = frame.lights;
    wanted.material = frame.material;
    wanted.ambient = frame.ambient;
    wanted.size = size;
    wanted.renderPass = HydraViewportWindow::renderPassIn(frame.stage, layer.renderPass);
    wanted.shading = shading;
    wanted.mirrorLinesApart = frame.mirrorLinesTaken && hydra.tellsMirrorLines();
    if (!engine.redrawDue && engine.picture.stands(wanted, hydra)) return;
    // A picture that only refines isn't waited for again.
    const bool waits = layer.waitForPicture && m_running && !engine.picture.isOf(wanted);
    engine.picture.drop();  // whatever happens to it below

    hydra.requestColorAov();
    if (engine.selected != frame.selected) {
        engine.selected = frame.selected;
        hydra.setSelected(frame.selected);
    }
    hydra.setRenderBufferSize(PXR_NS::GfVec2i(size.width(), size.height()));
    hydra.setRenderViewport(PXR_NS::GfVec4d(0, 0, size.width(), size.height()));
    hydra.setCameraState(frame.view, frame.projection);
    hydra.setCameraLens(frame.lens);
    hydra.setCameraShutter(frame.shutter);
    hydra.setLightingState(frame.lights, frame.material, frame.ambient);
    hydra.setRenderPass(wanted.renderPass);
    hydra.setMirrorLinesApart(wanted.mirrorLinesApart);

    if (QOpenGLContext::currentContext()) {
        if (!engine.framebuffer || engine.framebuffer->size() != size) {
            engine.framebuffer.reset();
            QOpenGLFramebufferObjectFormat format;
            format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
            format.setInternalTextureFormat(GL_RGBA8);
            engine.framebuffer = std::make_unique<QOpenGLFramebufferObject>(size, format);
        }
    }
    engine.redrawDue = false;
    const PXR_NS::UsdPrim root = frame.stage->GetPseudoRoot();
    const auto drawOnce = [&]() {
        if (engine.framebuffer) engine.framebuffer->bind();
        clearToNothing(size, true);
        if (shading == ShadingMode::HiddenLine) {
            renderHiddenLineSurfaces(hydra, root, params, frame.view, frame.projection);
            if (engine.framebuffer) engine.framebuffer->bind();
            clearToNothing(size, false);
        }
        hydra.render(root, params);
    };
    drawOnce();
    if (waits) {
        // Drawn again until it's done: a frame pass finds out about its buffers only as it draws,
        // and a renderer may start on what changed only when it's asked again. Each pause is a
        // tenth of the time so far, so that drawing doesn't take the time the renderer needs.
        using Clock = std::chrono::steady_clock;
        const Clock::time_point start = Clock::now();
        const HudProgress soFar = rendererProgress(hydra);
        const bool refines = soFar.percentDone || !soFar.text.isEmpty();
        const Clock::duration longest = refines ? m_longestWaitRefining : m_longestWaitWhole;
        for (Clock::duration waited{}; !hydra.isConverged() && waited < longest; waited = Clock::now() - start) {
            std::this_thread::sleep_for(std::clamp<Clock::duration>(waited / 10, std::chrono::milliseconds(1), std::chrono::milliseconds(20)));
            drawOnce();
        }
    }
    engine.picture.drawn(std::move(wanted), hydra);
    const PXR_NS::HdFormat format = hydra.colorBufferFormat();
    if (format == PXR_NS::HdFormatInvalid || isDisplayReferred(format) == engine.displayReferred) return;
    engine.displayReferred = !engine.displayReferred;
    engine.redrawDue = true;
}

void ViewportLayers::blend(Engine& engine, const ViewportLayer& layer, const Frame& frame) {
    if (!engine.framebuffer) return;
    if (!m_blender) m_blender = std::make_unique<Blender>();
    if (!m_blender->ready) return;
    auto* gl = QOpenGLContext::currentContext()->extraFunctions();
    const bool depthTested = layer.blend == LayerBlend::DepthTested;
    const bool withDepth = depthTested || frame.alone;
    QOpenGLShaderProgram& program = withDepth ? m_blender->depthTested : m_blender->over;
    if (withDepth) {
        // The target's again for each layer: the last one may have left its own there.
        m_blender->layerDepth.take(engine.framebuffer->handle(), QPoint(), engine.framebuffer->size());
        m_blender->targetDepth.take(frame.target, frame.targetOrigin, frame.targetSize);
        gl->glActiveTexture(GL_TEXTURE1);
        gl->glBindTexture(GL_TEXTURE_2D, m_blender->layerDepth.texture());
        gl->glActiveTexture(GL_TEXTURE2);
        gl->glBindTexture(GL_TEXTURE_2D, m_blender->targetDepth.texture());
    }
    gl->glBindFramebuffer(GL_FRAMEBUFFER, frame.target);
    gl->glViewport(frame.targetOrigin.x(), frame.targetOrigin.y(), frame.targetSize.width(), frame.targetSize.height());
    GLint depthFunction = GL_LESS;
    gl->glGetIntegerv(GL_DEPTH_FUNC, &depthFunction);
    if (withDepth) {
        // The shader tests, and writes the depth: GL writes none with its own test off.
        gl->glEnable(GL_DEPTH_TEST);
        gl->glDepthFunc(GL_ALWAYS);
        gl->glDepthMask(GL_TRUE);
    } else {
        gl->glDisable(GL_DEPTH_TEST);
        gl->glDepthMask(GL_FALSE);
    }
    gl->glDisable(GL_CULL_FACE);
    gl->glDisable(GL_SCISSOR_TEST);
    gl->glEnable(GL_BLEND);
    gl->glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    gl->glActiveTexture(GL_TEXTURE0);
    gl->glBindTexture(GL_TEXTURE_2D, engine.framebuffer->texture());
    // Only a picture of another size (a resolution, a render scale) needs more than the nearest;
    // one more than twice as large its mipmaps too, or pixels would be skipped.
    const QSize drawn = engine.framebuffer->size();
    const GLint filter = drawn == frame.targetSize ? GL_NEAREST : GL_LINEAR;
    const bool mipmaps = drawn.width() > frame.targetSize.width() * 2 || drawn.height() > frame.targetSize.height() * 2;
    if (mipmaps) gl->glGenerateMipmap(GL_TEXTURE_2D);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mipmaps ? GL_LINEAR_MIPMAP_LINEAR : filter);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    program.bind();
    program.setUniformValue("picture", 0);
    program.setUniformValue("opacity", static_cast<float>(std::clamp(layer.opacity, 0.0, 1.0)));
    if (withDepth) {
        const PXR_NS::GfMatrix4d& p = frame.projection;
        program.setUniformValue("pictureDepth", 1);
        program.setUniformValue("targetDepth", 2);
        program.setUniformValue("depthRows", static_cast<float>(p[2][2]), static_cast<float>(p[3][2]),
                                static_cast<float>(p[2][3]), static_cast<float>(p[3][3]));
        program.setUniformValue("tolerance", depthTested ? kDepthTolerance : kAnyDepth);
    }
    m_blender->vao.bind();
    gl->glDrawArrays(GL_TRIANGLES, 0, 3);
    // Back to what the drawing after this (the grid) expects.
    m_blender->vao.release();
    program.release();
    if (withDepth) {
        for (const GLenum unit : {GL_TEXTURE2, GL_TEXTURE1}) {
            gl->glActiveTexture(unit);
            gl->glBindTexture(GL_TEXTURE_2D, 0);
        }
        gl->glActiveTexture(GL_TEXTURE0);
    }
    gl->glBindTexture(GL_TEXTURE_2D, 0);
    gl->glDepthFunc(static_cast<GLenum>(depthFunction));
    gl->glDisable(GL_BLEND);
    gl->glDepthMask(GL_TRUE);
    gl->glEnable(GL_DEPTH_TEST);
}

void ViewportLayers::sceneChanges(const PXR_NS::UsdImagingGLRenderParams& params) {
    if (!m_lastParams || (m_lastParams->complexity == params.complexity && m_lastParams->cullStyle == params.cullStyle &&
                          m_lastParams->enableSceneMaterials == params.enableSceneMaterials &&
                          m_lastParams->enableSceneLights == params.enableSceneLights)) {
        return;
    }
    for (const std::unique_ptr<Engine>& engine : m_engines) {
        if (engine->hydra) engine->hydra->leaveSharedScene();
    }
}

void ViewportLayers::keepOnly(const std::vector<ViewportLayer>& layers) {
    std::erase_if(m_engines, [&](const std::unique_ptr<Engine>& engine) {
        return std::none_of(layers.begin(), layers.end(), [&](const ViewportLayer& layer) {
            return layer.enabled && layer.id == engine->id && layer.renderer == engine->renderer;
        });
    });
    if (m_engines.empty()) m_blender.reset();
    const bool depths = m_alone || std::any_of(layers.begin(), layers.end(), [](const ViewportLayer& layer) {
                            return layer.enabled && layer.blend == LayerBlend::DepthTested;
                        });
    if (m_blender && !depths) {
        m_blender->layerDepth.release();
        m_blender->targetDepth.release();
    }
}

bool ViewportLayers::tryRender(const ViewportLayer& layer, const Frame& frame, std::vector<Failure>& failures) {
    std::string problem;
    Engine* const engine = engineFor(layer, &problem);
    if (!engine) {
        failures.push_back({layer.id, problem});
        return false;
    }
    try {
        render(*engine, layer, frame);
        engine->failures = 0;
        return true;
    } catch (const std::exception& error) {
        // As the viewport's own engine: a stale material cache is gone with a fresh start.
        // One that fails right after it too is given up.
        engine->hydra.reset();
        engine->picture.drop();
        if (++engine->failures == 1) {
            USDCC_LOG_WARNING("usdcc.viewport", "Hydra failed while drawing the layer {}: {}. Starting it afresh.",
                              viewportRendererDisplayName(layer.renderer), error.what());
        } else {
            failures.push_back({layer.id, error.what()});
        }
        return false;
    }
}

std::vector<MirrorLinesLayer> ViewportLayers::drawMirrorLines(const std::vector<ViewportLayer>& layers, const Frame& frame) {
    m_failuresAhead.clear();
    for (const std::unique_ptr<Engine>& engine : m_engines) engine->ahead = false;
    std::vector<MirrorLinesLayer> lines;
    if (!frame.mirrorLinesTaken || !frame.stage || frame.size.isEmpty()) return lines;
    keepOnly(layers);
    for (const ViewportLayer& layer : layers) {
        if (!layer.enabled) continue;
        std::string problem;
        Engine* const engine = engineFor(layer, &problem);
        // draw() finds the same about one that can't be made.
        if (!engine || !engine->hydra->tellsMirrorLines()) continue;
        engine->ahead = true;
        if (!tryRender(layer, frame, m_failuresAhead)) continue;
        if (std::shared_ptr<const MirrorLines> found = engine->hydra->mirrorLines()) {
            lines.push_back({std::move(found), static_cast<float>(std::clamp(layer.opacity, 0.0, 1.0))});
        }
    }
    return lines;
}

std::vector<ViewportLayers::Failure> ViewportLayers::draw(const std::vector<ViewportLayer>& layers, const Frame& frame) {
    std::vector<Failure> failures = std::exchange(m_failuresAhead, {});
    // Before any is made: one of those that go may have the renderer another one needs, of which
    // there can be only one (exclusive_renderers.h).
    keepOnly(layers);
    if (std::none_of(layers.begin(), layers.end(), [](const ViewportLayer& layer) { return layer.enabled; })) return failures;
    for (const std::unique_ptr<Engine>& engine : m_engines) engine->drawn = false;
    if (!frame.stage || frame.size.isEmpty()) return failures;
    m_lastParams = frame.params;
    m_alone = frame.alone;

    for (const ViewportLayer& layer : layers) {
        if (!layer.enabled) continue;
        const auto found = std::find_if(m_engines.begin(), m_engines.end(),
                                        [&](const std::unique_ptr<Engine>& engine) { return engine->id == layer.id; });
        const bool ahead = found != m_engines.end() && std::exchange((*found)->ahead, false);
        // One that failed ahead has no engine, and gets one with the next frame.
        if (ahead ? !(*found)->hydra : !tryRender(layer, frame, failures)) continue;
        std::string problem;
        Engine* const engine = engineFor(layer, &problem);
        engine->drawn = true;
        blend(*engine, layer, frame);
    }
    if (QOpenGLContext* context = QOpenGLContext::currentContext()) {
        context->functions()->glBindFramebuffer(GL_FRAMEBUFFER, frame.target);
        context->functions()->glViewport(frame.targetOrigin.x(), frame.targetOrigin.y(), frame.targetSize.width(),
                                         frame.targetSize.height());
    }
    return failures;
}

std::optional<ViewportHydra::Hit> ViewportLayers::pick(const std::vector<ViewportLayer>& layers, const Under& under,
                                                       const PXR_NS::GfMatrix4d& view, const PXR_NS::GfMatrix4d& projection,
                                                       const PXR_NS::UsdStageRefPtr& stage,
                                                       const PXR_NS::UsdImagingGLRenderParams& params) {
    if (!stage) return under.hit;
    std::optional<ViewportHydra::Hit> nearest = under.hit;
    const auto distance = [&view](const ViewportHydra::Hit& hit) { return -view.Transform(hit.point)[2]; };
    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
        const auto found = std::find_if(m_engines.begin(), m_engines.end(),
                                        [&](const std::unique_ptr<Engine>& engine) { return engine->id == layer->id; });
        if (!layer->enabled || found == m_engines.end() || !(*found)->drawn || !(*found)->hydra) continue;
        if (under.hit && HydraViewportWindow::renderPassIn(stage, layer->renderPass) == under.renderPass) continue;
        const ShadingMode shading =
            HydraViewportWindow::rendererDrawsShadingModes(layer->renderer) ? layer->shading : ShadingMode::SmoothShaded;
        PXR_NS::UsdImagingGLRenderParams picked = params;
        picked.drawMode = drawModeFor(shading);
        // Its surfaces, which hide what is behind them.
        if (shading == ShadingMode::HiddenLine) picked.drawMode = PXR_NS::UsdImagingGLDrawMode::DRAW_GEOM_ONLY;
        try {
            const std::optional<ViewportHydra::Hit> hit = (*found)->hydra->pick(view, projection, stage->GetPseudoRoot(), picked);
            if (!hit) continue;
            // As near by the depth's own rounding: two layers with the same surface.
            if (!nearest || distance(*hit) < distance(*nearest) * (1.0 - 1e-4)) nearest = hit;
        } catch (const std::exception& error) {
            (*found)->hydra.reset();
            (*found)->picture.drop();
            USDCC_LOG_WARNING("usdcc.viewport", "Hydra failed while picking in the layer {}: {}. Starting it afresh.",
                              viewportRendererDisplayName(layer->renderer), error.what());
        }
    }
    return nearest;
}

std::optional<HudProgress> ViewportLayers::progress(const std::string& id) const {
    for (const std::unique_ptr<Engine>& engine : m_engines) {
        if (engine->id != id || !engine->hydra || !engine->drawn || engine->hydra->isConverged()) continue;
        return rendererProgress(*engine->hydra);
    }
    return std::nullopt;
}

bool ViewportLayers::isConverged() const {
    if (!m_running) return true;
    return std::all_of(m_engines.begin(), m_engines.end(), [](const std::unique_ptr<Engine>& engine) {
        if (!engine->hydra) return false;  // to be started afresh
        return !engine->drawn || (!engine->redrawDue && engine->picture.finished() && engine->hydra->isConverged());
    });
}

void ViewportLayers::setRunning(bool running) {
    m_running = running;
    for (const std::unique_ptr<Engine>& engine : m_engines) {
        if (!engine->hydra || running == (engine->halt == RendererHalt::None)) continue;
        if (running) {
            if (!resumeRenderer(*engine->hydra, engine->halt)) {
                USDCC_LOG_WARNING("usdcc.viewport", "Could not resume the viewport layer's renderer {}",
                                  viewportRendererDisplayName(engine->renderer));
            }
            engine->halt = RendererHalt::None;
        } else {
            engine->halt = haltRenderer(*engine->hydra);
        }
    }
}

void ViewportLayers::releaseStage() {
    for (const std::unique_ptr<Engine>& engine : m_engines) {
        if (engine->hydra) engine->hydra->releaseStage();
        engine->picture.drop();
        engine->drawn = false;
    }
}

PXR_NS::HdCommandDescriptors ViewportLayers::rendererCommands(const std::string& id) const {
    for (const std::unique_ptr<Engine>& engine : m_engines) {
        if (engine->id == id && engine->hydra) return engine->hydra->rendererCommands();
    }
    return {};
}

bool ViewportLayers::runRendererCommand(const std::string& id, const PXR_NS::TfToken& name, const PXR_NS::HdCommandArgs& args) {
    for (const std::unique_ptr<Engine>& engine : m_engines) {
        if (engine->id != id || !engine->hydra) continue;
        const bool ran = engine->hydra->runRendererCommand(name, args);
        engine->picture.drop();
        return ran;
    }
    return false;
}

void ViewportLayers::settingsChanged() {
    for (const std::unique_ptr<Engine>& engine : m_engines) engine->settingsDue = true;
}

}  // namespace usdcc::usd
