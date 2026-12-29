#include "selection_overlay.h"

#include "usdcc/core/log.h"
#include "usdcc/usd/prim_selection.h"

#include <pxr/base/gf/vec2i.h>
#include <pxr/base/gf/vec4d.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/imaging/glf/simpleLight.h>
#include <pxr/imaging/glf/simpleMaterial.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/imaging/hd/selection.h>
#include <pxr/imaging/hd/sceneIndexPluginRegistry.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hf/pluginDesc.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/timeCode.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/subset.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usdImaging/usdImagingGL/engine.h>
#include <pxr/usdImaging/usdImagingGL/renderParams.h>

#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace usdcc::usd {

namespace {
// The overlay's engine, with its selection tracker's own selection reachable: the faces of
// the selected GeomSubsets, which the tracker draws together with the scene's selection
// (prim_selection::subsetFaces()).
class MaskEngine final : public PXR_NS::UsdImagingGLEngine {
public:
    void setFaces(const std::map<PXR_NS::SdfPath, PXR_NS::VtIntArray>& faces) {
        auto selection = std::make_shared<PXR_NS::HdSelection>();
        for (const auto& [mesh, indices] : faces) {
            selection->AddElements(PXR_NS::HdSelection::HighlightModeSelect, mesh, indices);
        }
        _selTracker->SetSelection(selection);
    }
};

// Whether `prim` is a GeomSubset of a mesh's faces: the mask draws the mesh for it.
bool isFaceSubset(const PXR_NS::UsdPrim& prim) {
    const PXR_NS::UsdGeomSubset subset(prim);
    PXR_NS::TfToken elementType;
    return subset && subset.GetElementTypeAttr().Get(&elementType) && elementType == PXR_NS::UsdGeomTokens->face &&
           PXR_NS::UsdGeomMesh(prim.GetParent());
}

// An outline where the selection is hidden behind other geometry: faint, not left out
// (docs/done/VIEWPORT_SELECTION.md decision 3).
constexpr float kHiddenOpacity = 0.35f;
// How far behind the viewport's depth a selected pixel may be and still count as the
// one the viewport shows: the same surface drawn twice doesn't land on exactly the same
// depth, and a wire on a surface is a line over the triangles under it. Relative to the
// distance from the camera.
constexpr float kDepthTolerance = 0.003f;
// Wireframe's mask is drawn with its edges on the surface (DRAW_WIREFRAME_ON_SURFACE): a
// selected face is white, and Storm mixes this color into it along the edges, so a
// selected edge is grey (below 0.75) and an edge of anything else stays black.
const PXR_NS::GfVec4f kMaskWireColor(0.0f, 0.0f, 0.0f, 0.5f);

QOpenGLExtraFunctions* gl() { return QOpenGLContext::currentContext()->extraFunctions(); }

// Where the overlay making its engine wants the scene's filter (SelectionOverlay::makeEngine()),
// null at any other time. Main thread only.
SelectionSceneFilter::RefPtr* s_filterFor = nullptr;

// One triangle that covers the viewport, made from gl_VertexID: no vertex buffer.
constexpr const char* kFullScreenVertex = R"(#version 330 core
void main() {
    vec2 corner = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Pass 1. Which pixels are the selection's. Outline: "strong" = selected and visible (the
// overlay's depth is the viewport's, or the viewport's renderer says that it shows something
// selected there: `shown`), drawn at full strength; "weak" = selected at all,
// drawn faintly. Wireframe: strong = selected and visible, for the contour; weak = a
// selected edge that is visible. Per pixel, the horizontal distance to the nearest of
// each, within `radius` (radius + 1 = none), for pass 2 to finish into distances in 2D.
constexpr const char* kRowsFragment = R"(#version 330 core
uniform sampler2D maskColor;
uniform sampler2D maskDepth;
uniform sampler2D sceneDepth;
uniform sampler2D shown;
uniform int hasShown;
uniform int radius;
uniform int wireframe;
uniform float nearClip;
uniform float farClip;
uniform float tolerance;
layout(location = 0) out vec2 result;

float linearDepth(float depth) {
    float z = depth * 2.0 - 1.0;
    return 2.0 * nearClip * farClip / (farClip + nearClip - z * (farClip - nearClip));
}

void classify(ivec2 p, out bool strong, out bool weak) {
    float mask = texelFetch(maskColor, p, 0).r;
    bool selected = mask > 0.25;  // white, or grey on a selected edge
    strong = false;
    weak = selected && wireframe == 0;
    if (!selected) return;
    float overlay = linearDepth(texelFetch(maskDepth, p, 0).r);
    float scene = linearDepth(texelFetch(sceneDepth, p, 0).r);
    strong = overlay <= scene * (1.0 + tolerance);
    // Of another size: the pixel under this one's middle.
    if (!strong && hasShown != 0) {
        strong = texture(shown, (vec2(p) + 0.5) / vec2(textureSize(maskColor, 0))).r > 0.5;
    }
    if (wireframe != 0) weak = strong && mask < 0.75;
}

void main() {
    ivec2 size = textureSize(maskColor, 0);
    ivec2 p = ivec2(gl_FragCoord.xy);
    float none = float(radius + 1);
    float strongDistance = none;
    float weakDistance = none;
    for (int dx = -radius; dx <= radius; ++dx) {
        ivec2 q = ivec2(p.x + dx, p.y);
        if (q.x < 0 || q.x >= size.x) continue;
        bool strong, weak;
        classify(q, strong, weak);
        float d = abs(float(dx));
        if (strong) strongDistance = min(strongDistance, d);
        if (weak) weakDistance = min(weakDistance, d);
    }
    result = vec2(strongDistance, weakDistance);
}
)";

// Pass 2. The distance to the nearest strong and weak pixel, from pass 1's rows, and the
// line from those. Outline: a ring `width` wide outside the selection, faint where it
// only reaches hidden pixels. Wireframe: the same ring around the visible part only (the
// contour), and the visible edges inside it 1 pixel wide.
constexpr const char* kCompositeFragment = R"(#version 330 core
uniform sampler2D rows;
uniform sampler2D maskColor;
uniform int radius;
uniform int wireframe;
uniform float width;
uniform float hiddenOpacity;
uniform vec4 color;
uniform ivec2 origin;  // of the picture in the target
layout(location = 0) out vec4 fragColor;

void main() {
    ivec2 size = textureSize(rows, 0);
    ivec2 p = ivec2(gl_FragCoord.xy) - origin;
    float none = float(radius + 1);
    float strong2 = 1e9;
    float weak2 = 1e9;
    for (int dy = -radius; dy <= radius; ++dy) {
        ivec2 q = ivec2(p.x, p.y + dy);
        if (q.y < 0 || q.y >= size.y) continue;
        vec2 row = texelFetch(rows, q, 0).rg;
        float dy2 = float(dy * dy);
        if (row.x < none) strong2 = min(strong2, row.x * row.x + dy2);
        if (row.y < none) weak2 = min(weak2, row.y * row.y + dy2);
    }
    float strongDistance = sqrt(strong2);
    float weakDistance = sqrt(weak2);
    // The ring is outside the selection only: its own pixels keep their shading.
    float inside = texelFetch(maskColor, p, 0).r > 0.25 ? 1.0 : 0.0;
    float visible = clamp(width + 1.0 - strongDistance, 0.0, 1.0) * (1.0 - inside);
    float alpha;
    if (wireframe != 0) {
        float edge = clamp(1.0 - weakDistance, 0.0, 1.0);  // the edge pixel itself, not widened
        alpha = max(visible, edge);
    } else {
        float hidden = clamp(width + 1.0 - weakDistance, 0.0, 1.0) * hiddenOpacity * (1.0 - inside);
        alpha = max(visible, hidden);
    }
    if (alpha <= 0.0) discard;
    fragColor = vec4(color.rgb, color.a * alpha);
}
)";

unsigned int makeTexture(GLenum internalFormat, GLenum format, GLenum type, const QSize& size) {
    auto* f = gl();
    GLuint texture = 0;
    f->glGenTextures(1, &texture);
    f->glBindTexture(GL_TEXTURE_2D, texture);
    f->glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(internalFormat), size.width(), size.height(), 0, format, type,
                    nullptr);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    f->glBindTexture(GL_TEXTURE_2D, 0);
    return texture;
}

unsigned int makeFramebuffer(unsigned int color, unsigned int depthStencil) {
    auto* f = gl();
    GLuint fbo = 0;
    f->glGenFramebuffers(1, &fbo);
    f->glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    if (color) f->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    if (depthStencil) f->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, depthStencil, 0);
    if (f->glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        USDCC_LOG_WARNING("usdcc.viewport", "Selection overlay: a framebuffer is incomplete");
    }
    return fbo;
}
}  // namespace

SelectionOverlay::SelectionOverlay() = default;

SelectionOverlay::~SelectionOverlay() {
    m_engine.reset();
    m_filter = nullptr;
    releaseTargets();
    m_rowsProgram.reset();
    m_compositeProgram.reset();
    m_vao.reset();
}

SelectionSceneFilter::Scope SelectionOverlay::maskScope(const PXR_NS::UsdStageRefPtr& stage,
                                                        const std::vector<PXR_NS::SdfPath>& selection) {
    SelectionSceneFilter::Scope scope;
    if (!stage) return scope;
    for (const PXR_NS::SdfPath& path : selection) {
        const PXR_NS::UsdPrim prim = stage->GetPrimAtPath(path);
        if (!prim) continue;
        if (!prim.IsInstance() && !prim.IsInstanceProxy()) {
            scope.roots.insert(isFaceSubset(prim) ? path.GetParentPath() : path);
            continue;
        }
        // Its geometry is its prototype's, propagated: the outermost instance it is or is in.
        PXR_NS::UsdPrim outermost;
        for (PXR_NS::UsdPrim at = prim; at && !at.IsPseudoRoot(); at = at.GetParent()) {
            if (at.IsInstance()) outermost = at;
        }
        if (outermost) scope.prototypes.insert(outermost.GetPrototype().GetName());
    }
    // A selected prim with native instances under it.
    if (!scope.roots.empty()) {
        for (const PXR_NS::UsdPrim& prototype : stage->GetPrototypes()) {
            for (const PXR_NS::UsdPrim& instance : prototype.GetInstances()) {
                if (PXR_NS::SdfPathFindLongestPrefix(scope.roots, instance.GetPath()) != scope.roots.end()) {
                    scope.prototypes.insert(prototype.GetName());
                    break;
                }
            }
        }
    }
    return scope;
}

std::vector<PXR_NS::SdfPath> SelectionOverlay::renderRoots(const PXR_NS::UsdStageRefPtr& stage,
                                                           const std::vector<PXR_NS::SdfPath>& selection) {
    const SelectionSceneFilter::Scope scope = maskScope(stage, selection);
    std::vector<PXR_NS::SdfPath> roots(scope.roots.begin(), scope.roots.end());
    // All that the scene keeps of them: which instance is selected is told apart by the
    // selection itself, which the engine resolves per instance (renderMask()).
    if (!scope.prototypes.empty()) roots.push_back(SelectionSceneFilter::propagatedPrototypes());
    return roots;
}

void SelectionOverlay::ensureTargets(const QSize& size) {
    if (size == m_size && m_maskFbo) return;
    releaseTargets();
    m_size = size;
    m_maskColor = makeTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, size);
    m_maskDepth = makeTexture(GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, size);
    m_maskFbo = makeFramebuffer(m_maskColor, m_maskDepth);
    m_sceneDepth = makeTexture(GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, size);
    m_sceneDepthFbo = makeFramebuffer(0, m_sceneDepth);
    m_rows = makeTexture(GL_RG16F, GL_RG, GL_FLOAT, size);
    m_rowsFbo = makeFramebuffer(m_rows, 0);
}

void SelectionOverlay::releaseTargets() {
    if (!QOpenGLContext::currentContext()) return;
    auto* f = gl();
    for (unsigned int* fbo : {&m_maskFbo, &m_sceneDepthFbo, &m_rowsFbo}) {
        if (*fbo) f->glDeleteFramebuffers(1, fbo);
        *fbo = 0;
    }
    for (unsigned int* texture : {&m_maskColor, &m_maskDepth, &m_sceneDepth, &m_rows, &m_shown}) {
        if (*texture) f->glDeleteTextures(1, texture);
        *texture = 0;
    }
    m_shownPixels.reset();
    m_shownSize = {};
    m_size = {};
    m_maskKey.reset();
}

void SelectionOverlay::uploadShown(const std::shared_ptr<const SelectedPixels>& shown) {
    if (shown == m_shownPixels) return;
    m_shownPixels = shown;
    if (!shown) return;  // the texture stays for the next ones
    auto* f = gl();
    const QSize size(static_cast<int>(shown->width), static_cast<int>(shown->height));
    if (!m_shown || size != m_shownSize) {
        if (m_shown) f->glDeleteTextures(1, &m_shown);
        m_shown = makeTexture(GL_R8, GL_RED, GL_UNSIGNED_BYTE, size);
        m_shownSize = size;
    }
    f->glBindTexture(GL_TEXTURE_2D, m_shown);
    f->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);  // rows of single bytes
    f->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, size.width(), size.height(), GL_RED, GL_UNSIGNED_BYTE, shown->shown.data());
    f->glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    f->glBindTexture(GL_TEXTURE_2D, 0);
}

bool SelectionOverlay::ensurePrograms() {
    if (m_programsFailed) return false;
    if (m_rowsProgram) return true;
    auto build = [](const char* fragment) {
        auto program = std::make_unique<QOpenGLShaderProgram>();
        if (!program->addShaderFromSourceCode(QOpenGLShader::Vertex, kFullScreenVertex) ||
            !program->addShaderFromSourceCode(QOpenGLShader::Fragment, fragment) || !program->link()) {
            USDCC_LOG_WARNING("usdcc.viewport", "Selection overlay: a shader didn't build: {}", program->log().toStdString());
            return std::unique_ptr<QOpenGLShaderProgram>();
        }
        return program;
    };
    m_rowsProgram = build(kRowsFragment);
    m_compositeProgram = build(kCompositeFragment);
    m_vao = std::make_unique<QOpenGLVertexArrayObject>();
    if (!m_rowsProgram || !m_compositeProgram || !m_vao->create()) {
        m_programsFailed = true;  // logged once; the selection then shows no lines
        m_rowsProgram.reset();
        m_compositeProgram.reset();
        return false;
    }
    return true;
}

void SelectionOverlay::makeEngine() {
    // The one before first: its copy of the selection's geometry is freed before the next is made.
    m_engine.reset();
    m_filter = nullptr;

    // Hydra offers no way to put a scene index into a UsdImagingGLEngine's scene but the
    // registry every Storm render index asks, the viewports' too: the filter goes to the
    // engine made here, and to no other.
    static const PXR_NS::TfToken storm("HdStormRendererPlugin");
    static bool registered = false;
    if (!registered) {
        registered = true;
        PXR_NS::HfPluginDesc plugin;
        if (PXR_NS::HdRendererPluginRegistry::GetInstance().GetPluginDesc(storm, &plugin)) {
            PXR_NS::HdSceneIndexPluginRegistry::GetInstance().RegisterSceneIndexForRenderer(
                plugin.displayName,
                [](const std::string&, const PXR_NS::HdSceneIndexBaseRefPtr& input,
                   const PXR_NS::HdContainerDataSourceHandle&) -> PXR_NS::HdSceneIndexBaseRefPtr {
                    if (!s_filterFor) return input;
                    *s_filterFor = SelectionSceneFilter::New(input);
                    return *s_filterFor;
                },
                nullptr, 0, PXR_NS::HdSceneIndexPluginRegistry::InsertionOrderAtStart);
        }
    }
    struct Asking {
        explicit Asking(SelectionSceneFilter::RefPtr* filter) { s_filterFor = filter; }
        ~Asking() { s_filterFor = nullptr; }
    } asking(&m_filter);

    m_engine = std::make_unique<MaskEngine>();
    m_engine->SetRendererPlugin(storm);
#ifdef __APPLE__
    // Without an AOV Storm draws straight to the framebuffer, which Metal can't do with
    // OpenGL's: with one, Hydra composites its color and depth into it (docs/MACOS.md).
    m_engine->SetRendererAov(PXR_NS::HdAovTokens->color);
#endif
    // Selected white, over everything else drawn black (renderParams.overrideColor).
    m_engine->SetSelectionColor(PXR_NS::GfVec4f(1.0f, 1.0f, 1.0f, 1.0f));
    if (!m_filter) {
        static bool warned = false;
        if (!std::exchange(warned, true)) {
            USDCC_LOG_WARNING("usdcc.viewport",
                              "Selection overlay: Hydra made its scene without the selection's filter. It holds the "
                              "whole stage: selecting is slow and takes GPU memory on a large one.");
        }
    }
}

void SelectionOverlay::renderMask(const Frame& frame) {
    if (!m_engine || frame.stage != m_stage) {
        // A new stage needs a new engine: it populates from one stage only.
        makeEngine();
        m_stage = frame.stage;
        m_selection.clear();
        m_faces.clear();
        m_coverFor.reset();
    }

    auto* f = gl();
    f->glBindFramebuffer(GL_FRAMEBUFFER, m_maskFbo);
    f->glViewport(0, 0, frame.size.width(), frame.size.height());
    f->glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    f->glClearDepthf(1.0f);
    f->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    m_engine->SetRenderBufferSize(PXR_NS::GfVec2i(frame.size.width(), frame.size.height()));
    m_engine->SetRenderViewport(PXR_NS::GfVec4d(0, 0, frame.size.width(), frame.size.height()));
    m_engine->SetCameraState(frame.viewMatrix, frame.projMatrix);
    m_engine->SetLightingState(PXR_NS::GlfSimpleLightVector{}, PXR_NS::GlfSimpleMaterial(),
                               PXR_NS::GfVec4f(0.0f, 0.0f, 0.0f, 1.0f));

    // The viewport's geometry, or the lines don't sit on what it shows.
    PXR_NS::UsdImagingGLRenderParams params;
    params.frame = frame.params.frame;
    params.complexity = frame.params.complexity;
    params.showGuides = frame.params.showGuides;
    params.showProxy = frame.params.showProxy;
    params.showRender = frame.params.showRender;
    params.cullStyle = frame.params.cullStyle;
    // Wireframe: the faces too, for the contour, with the edges on them (kMaskWireColor).
    params.drawMode = frame.style == SelectionStyle::Wireframe ? PXR_NS::UsdImagingGLDrawMode::DRAW_WIREFRAME_ON_SURFACE
                                                               : PXR_NS::UsdImagingGLDrawMode::DRAW_SHADED_FLAT;
    params.wireframeColor = kMaskWireColor;
    params.enableLighting = false;
    params.enableSceneMaterials = false;
    params.enableSceneLights = false;
    params.highlight = true;
    params.overrideColor = PXR_NS::GfVec4f(0.0f, 0.0f, 0.0f, 1.0f);
    params.clearColor = PXR_NS::GfVec4f(0.0f, 0.0f, 0.0f, 0.0f);

    // Worked out again only when the selection or the stage's namespace changed. Hydra
    // gets the fewest paths that it highlights the same: it works each out on its own, and
    // takes minutes over every proxy of thousands of instances (#212).
    if (!m_coverFor || m_coverFor->first != frame.namespaceSerial || m_coverFor->second != frame.selection) {
        m_cover = prim_selection::highlightCover(frame.stage, frame.selection);
        m_scope = maskScope(frame.stage, m_cover);
        m_roots.assign(m_scope.roots.begin(), m_scope.roots.end());
        if (!m_scope.prototypes.empty()) m_roots.push_back(SelectionSceneFilter::propagatedPrototypes());
        m_coverFor.emplace(frame.namespaceSerial, frame.selection);
    }
    const std::vector<PXR_NS::SdfPath>& roots = m_roots;
    // Before PrepareBatch(): the engine then takes in only the geometry the mask draws.
    if (m_filter) m_filter->setScope(m_scope);
    m_engine->PrepareBatch(frame.stage->GetPseudoRoot(), params);
    // After PrepareBatch(): a selection set before the engine has populated from the stage
    // is lost, and the first frames would show none.
    if (m_cover != m_selection) {
        m_selection = m_cover;
        m_engine->SetSelected(PXR_NS::SdfPathVector(m_selection.begin(), m_selection.end()));
    }
    // A subset's faces, which the scene's selection doesn't mark: set only when they change.
    std::map<PXR_NS::SdfPath, PXR_NS::VtIntArray> faces = prim_selection::subsetFaces(frame.stage, m_cover, params.frame);
    if (faces != m_faces) {
        m_faces = std::move(faces);
        static_cast<MaskEngine&>(*m_engine).setFaces(m_faces);
    }
    if (!roots.empty()) m_engine->RenderBatch(PXR_NS::SdfPathVector(roots.begin(), roots.end()), params);
}

void SelectionOverlay::composite(const Frame& frame) {
    auto* f = gl();
    const int w = frame.size.width();
    const int h = frame.size.height();

    // The viewport's depth, as a texture: Hydra's composite left it in the target.
    f->glBindFramebuffer(GL_READ_FRAMEBUFFER, frame.targetFramebuffer);
    f->glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_sceneDepthFbo);
    const int x = frame.origin.x();
    const int y = frame.origin.y();
    f->glDisable(GL_SCISSOR_TEST);
    f->glBlitFramebuffer(x, y, x + w, y + h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);

    const bool usable = frame.shown && frame.shown->width > 0 && frame.shown->height > 0 &&
                        frame.shown->shown.size() == frame.shown->width * frame.shown->height;
    uploadShown(usable ? frame.shown : nullptr);

    const bool wireframe = frame.style == SelectionStyle::Wireframe;
    const float width = static_cast<float>(std::max(1.0, frame.width));
    // How far pass 1 and 2 look: as far as the ring reaches, and a pixel more for its edge.
    const int radius = static_cast<int>(std::ceil(width)) + 1;

    f->glDisable(GL_DEPTH_TEST);
    f->glDepthMask(GL_FALSE);
    f->glDisable(GL_BLEND);
    f->glDisable(GL_CULL_FACE);
    f->glViewport(0, 0, w, h);
    m_vao->bind();

    // Pass 1, into m_rows.
    f->glBindFramebuffer(GL_FRAMEBUFFER, m_rowsFbo);
    m_rowsProgram->bind();
    f->glActiveTexture(GL_TEXTURE0);
    f->glBindTexture(GL_TEXTURE_2D, m_maskColor);
    f->glActiveTexture(GL_TEXTURE1);
    f->glBindTexture(GL_TEXTURE_2D, m_maskDepth);
    f->glActiveTexture(GL_TEXTURE2);
    f->glBindTexture(GL_TEXTURE_2D, m_sceneDepth);
    // Without any, the mask in its place, unread: a sampler has to have a texture.
    f->glActiveTexture(GL_TEXTURE3);
    f->glBindTexture(GL_TEXTURE_2D, m_shownPixels ? m_shown : m_maskColor);
    m_rowsProgram->setUniformValue("shown", 3);
    m_rowsProgram->setUniformValue("hasShown", m_shownPixels ? 1 : 0);
    m_rowsProgram->setUniformValue("maskColor", 0);
    m_rowsProgram->setUniformValue("maskDepth", 1);
    m_rowsProgram->setUniformValue("sceneDepth", 2);
    m_rowsProgram->setUniformValue("radius", radius);
    m_rowsProgram->setUniformValue("wireframe", wireframe ? 1 : 0);
    m_rowsProgram->setUniformValue("nearClip", static_cast<float>(frame.nearClip));
    m_rowsProgram->setUniformValue("farClip", static_cast<float>(frame.farClip));
    m_rowsProgram->setUniformValue("tolerance", kDepthTolerance);
    f->glDrawArrays(GL_TRIANGLES, 0, 3);

    // Pass 2, blended onto the viewport's frame.
    f->glBindFramebuffer(GL_FRAMEBUFFER, frame.targetFramebuffer);
    f->glViewport(x, y, w, h);
    f->glEnable(GL_BLEND);
    // The colors only: the frame stays opaque, or a picture saved of it has wrong ones.
    f->glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    m_compositeProgram->bind();
    f->glActiveTexture(GL_TEXTURE0);
    f->glBindTexture(GL_TEXTURE_2D, m_rows);
    f->glActiveTexture(GL_TEXTURE1);
    f->glBindTexture(GL_TEXTURE_2D, m_maskColor);
    m_compositeProgram->setUniformValue("rows", 0);
    m_compositeProgram->setUniformValue("maskColor", 1);
    m_compositeProgram->setUniformValue("radius", radius);
    m_compositeProgram->setUniformValue("wireframe", wireframe ? 1 : 0);
    m_compositeProgram->setUniformValue("width", width);
    m_compositeProgram->setUniformValue("hiddenOpacity", kHiddenOpacity);
    m_compositeProgram->setUniformValue("color", frame.color);
    f->glUniform2i(m_compositeProgram->uniformLocation("origin"), x, y);
    f->glDrawArrays(GL_TRIANGLES, 0, 3);

    // Back to what the drawing after this (the gizmo) expects.
    m_compositeProgram->release();
    m_vao->release();
    for (GLenum unit : {GL_TEXTURE3, GL_TEXTURE2, GL_TEXTURE1, GL_TEXTURE0}) {
        f->glActiveTexture(unit);
        f->glBindTexture(GL_TEXTURE_2D, 0);
    }
    f->glDisable(GL_BLEND);
    f->glDepthMask(GL_TRUE);
    f->glEnable(GL_DEPTH_TEST);
}

SelectionOverlay::MaskKey SelectionOverlay::maskKey(const Frame& frame) {
    MaskKey key;
    key.stage = PXR_NS::UsdStagePtr(frame.stage);
    key.stageSerial = frame.stageSerial;
    key.selection = frame.selection;
    key.style = frame.style;
    key.viewMatrix = frame.viewMatrix;
    key.projMatrix = frame.projMatrix;
    key.size = frame.size;
    key.defaultTime = frame.params.frame.IsDefault();
    key.time = key.defaultTime ? 0.0 : frame.params.frame.GetValue();
    key.complexity = frame.params.complexity;
    key.showGuides = frame.params.showGuides;
    key.showProxy = frame.params.showProxy;
    key.showRender = frame.params.showRender;
    key.cullStyle = static_cast<int>(frame.params.cullStyle);
    return key;
}

void SelectionOverlay::draw(const Frame& frame) {
    if (!frame.stage || frame.selection.empty() || frame.size.isEmpty() || !QOpenGLContext::currentContext()) return;
    if (!ensurePrograms()) return;
    ensureTargets(frame.size);  // new ones forget the mask: nothing is drawn in them yet
    MaskKey key = maskKey(frame);
    if (!m_maskKey || *m_maskKey != key) {
        // Hydra throws as the viewport's own engine does (on a stale material cache, say), and
        // this runs outside the try around that one's Render(): caught here, the outline is
        // left out of this frame and the engine made afresh for the next, which draws the
        // mask again.
        try {
            renderMask(frame);
            m_failures = 0;
        } catch (const std::exception& error) {
            if (++m_failures == 1) {
                USDCC_LOG_WARNING("usdcc.viewport", "Hydra failed while drawing the selection outline: {}. Starting it afresh.",
                                  error.what());
            }
            m_engine.reset();
            m_filter = nullptr;
            m_stage.Reset();
            m_maskKey.reset();
            m_coverFor.reset();
            gl()->glBindFramebuffer(GL_FRAMEBUFFER, frame.targetFramebuffer);
            return;
        }
        m_maskKey = std::move(key);
    }
    composite(frame);
    gl()->glBindFramebuffer(GL_FRAMEBUFFER, frame.targetFramebuffer);
}

}  // namespace usdcc::usd
