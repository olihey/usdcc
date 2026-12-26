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
#include <exception>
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
    bool displayReferred = false;  // its color is 8-bit: no view transform
    bool redrawDue = false;        // the last frame found that out, after drawing with the other
    bool drawn = false;            // in the last frame
    int failures = 0;              // in a row: reset by a frame that draws
};

struct ViewportLayers::Blender {
    QOpenGLShaderProgram program;
    QOpenGLVertexArrayObject vao;
    bool ready = false;

    Blender() {
        ready = program.addShaderFromSourceCode(QOpenGLShader::Vertex, kFullScreenVertex) &&
                program.addShaderFromSourceCode(QOpenGLShader::Fragment, kBlendFragment) && program.link() && vao.create();
        if (!ready) {
            USDCC_LOG_WARNING("usdcc.viewport", "The shader that blends a viewport's layers didn't build: {}",
                              program.log().toStdString());
        }
    }
};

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
    if (engine.settingsDue) {
        engine.settingsDue = false;
        // The dome light lights the layer, and its map stays out of the picture: it would cover
        // what is under it (docs/in-progress/VIEWPORT_LAYERS.md §4).
        hydra.setRendererSetting(PXR_NS::HdRenderSettingsTokens->domeLightCameraVisibility, PXR_NS::VtValue(false));
        for (const auto& [key, value] : rendererSettingDefaults(layer.renderer)) {
            if (key != PXR_NS::HdRenderSettingsTokens->domeLightCameraVisibility && hydra.rendererSetting(key) != value) {
                hydra.setRendererSetting(key, value);
            }
        }
    }
    const int width = frame.size.width(), height = frame.size.height();
    hydra.requestColorAov();
    hydra.setSelected(frame.selected);
    hydra.setRenderBufferSize(PXR_NS::GfVec2i(width, height));
    hydra.setRenderViewport(PXR_NS::GfVec4d(0, 0, width, height));
    hydra.setCameraState(frame.view, frame.projection);
    hydra.setCameraLens(frame.lens);
    hydra.setLightingState(frame.lights, frame.material, frame.ambient);
    hydra.setRenderPass(frame.renderPass);

    const bool drawsModes = HydraViewportWindow::rendererDrawsShadingModes(layer.renderer);
    const ShadingMode shading = drawsModes ? layer.shading : ShadingMode::SmoothShaded;
    PXR_NS::UsdImagingGLRenderParams params = frame.params;
    params.drawMode = drawModeFor(shading);
    params.highlight = false;
    if (engine.displayReferred) params.colorCorrectionMode = PXR_NS::HdxColorCorrectionTokens->disabled;

    if (QOpenGLContext::currentContext()) {
        if (!engine.framebuffer || engine.framebuffer->size() != frame.size) {
            engine.framebuffer.reset();
            QOpenGLFramebufferObjectFormat format;
            format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
            format.setInternalTextureFormat(GL_RGBA8);
            engine.framebuffer = std::make_unique<QOpenGLFramebufferObject>(frame.size, format);
        }
        engine.framebuffer->bind();
        clearToNothing(frame.size, true);
    }
    engine.redrawDue = false;
    const PXR_NS::UsdPrim root = frame.stage->GetPseudoRoot();
    if (shading == ShadingMode::HiddenLine) {
        renderHiddenLineSurfaces(hydra, root, params, frame.view, frame.projection);
        if (engine.framebuffer) engine.framebuffer->bind();
        clearToNothing(frame.size, false);
    }
    hydra.render(root, params);
    const PXR_NS::HdFormat format = hydra.colorBufferFormat();
    if (format == PXR_NS::HdFormatInvalid || isDisplayReferred(format) == engine.displayReferred) return;
    engine.displayReferred = !engine.displayReferred;
    engine.redrawDue = true;
}

void ViewportLayers::blend(const Engine& engine, double opacity, const Frame& frame) {
    if (!engine.framebuffer) return;
    if (!m_blender) m_blender = std::make_unique<Blender>();
    if (!m_blender->ready) return;
    auto* gl = QOpenGLContext::currentContext()->extraFunctions();
    gl->glBindFramebuffer(GL_FRAMEBUFFER, frame.target);
    gl->glViewport(0, 0, frame.targetSize.width(), frame.targetSize.height());
    gl->glDisable(GL_DEPTH_TEST);
    gl->glDepthMask(GL_FALSE);
    gl->glDisable(GL_CULL_FACE);
    gl->glDisable(GL_SCISSOR_TEST);
    gl->glEnable(GL_BLEND);
    gl->glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    gl->glActiveTexture(GL_TEXTURE0);
    gl->glBindTexture(GL_TEXTURE_2D, engine.framebuffer->texture());
    // Only a render scale below 100 % needs more than the nearest.
    const GLint filter = frame.size == frame.targetSize ? GL_NEAREST : GL_LINEAR;
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    m_blender->program.bind();
    m_blender->program.setUniformValue("picture", 0);
    m_blender->program.setUniformValue("opacity", static_cast<float>(std::clamp(opacity, 0.0, 1.0)));
    m_blender->vao.bind();
    gl->glDrawArrays(GL_TRIANGLES, 0, 3);
    // Back to what the drawing after this (the grid) expects.
    m_blender->vao.release();
    m_blender->program.release();
    gl->glBindTexture(GL_TEXTURE_2D, 0);
    gl->glDisable(GL_BLEND);
    gl->glDepthMask(GL_TRUE);
    gl->glEnable(GL_DEPTH_TEST);
}

void ViewportLayers::keepOnly(const std::vector<ViewportLayer>& layers) {
    std::erase_if(m_engines, [&](const std::unique_ptr<Engine>& engine) {
        return std::none_of(layers.begin(), layers.end(), [&](const ViewportLayer& layer) {
            return layer.enabled && layer.id == engine->id && layer.renderer == engine->renderer;
        });
    });
    if (m_engines.empty()) m_blender.reset();
}

std::vector<ViewportLayers::Failure> ViewportLayers::draw(const std::vector<ViewportLayer>& layers, const Frame& frame) {
    std::vector<Failure> failures;
    // Before any is made: one of those that go may have the renderer another one needs, of which
    // there can be only one (exclusive_renderers.h).
    keepOnly(layers);
    if (std::none_of(layers.begin(), layers.end(), [](const ViewportLayer& layer) { return layer.enabled; })) return failures;
    for (const std::unique_ptr<Engine>& engine : m_engines) engine->drawn = false;
    if (!frame.stage || frame.size.isEmpty()) return failures;

    for (const ViewportLayer& layer : layers) {
        if (!layer.enabled) continue;
        std::string problem;
        Engine* const engine = engineFor(layer, &problem);
        if (!engine) {
            failures.push_back({layer.id, problem});
            continue;
        }
        try {
            render(*engine, layer, frame);
            engine->failures = 0;
            engine->drawn = true;
            blend(*engine, layer.opacity, frame);
        } catch (const std::exception& error) {
            // As the viewport's own engine: a stale material cache is gone with a fresh start.
            // One that fails right after it too is given up.
            engine->hydra.reset();
            if (++engine->failures == 1) {
                USDCC_LOG_WARNING("usdcc.viewport", "Hydra failed while drawing the layer {}: {}. Starting it afresh.",
                                  viewportRendererDisplayName(layer.renderer), error.what());
            } else {
                failures.push_back({layer.id, error.what()});
            }
        }
    }
    if (QOpenGLContext* context = QOpenGLContext::currentContext()) {
        context->functions()->glBindFramebuffer(GL_FRAMEBUFFER, frame.target);
        context->functions()->glViewport(0, 0, frame.targetSize.width(), frame.targetSize.height());
    }
    return failures;
}

bool ViewportLayers::isConverged() const {
    if (!m_running) return true;
    return std::all_of(m_engines.begin(), m_engines.end(), [](const std::unique_ptr<Engine>& engine) {
        if (!engine->hydra) return false;  // to be started afresh
        return !engine->drawn || (!engine->redrawDue && engine->hydra->isConverged());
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
        engine->drawn = false;
    }
}

void ViewportLayers::settingsChanged() {
    for (const std::unique_ptr<Engine>& engine : m_engines) engine->settingsDue = true;
}

}  // namespace usdcc::usd
