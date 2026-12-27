// Phase 0 of docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md (issue #187), aimed at route B: HVT driving
// the viewport in place of UsdImagingGLEngine. Each check prints PASS or FAIL; images go to the
// output directory given as the first argument (default: the current one).
//
// 1. Storm through an HVT frame pass, presented into a Qt OpenGL framebuffer object made as
//    HydraViewportWindow makes its own (RGBA8, depth and stencil), with the GL context the
//    app asks for. On macOS Storm is Metal and the present is Metal to OpenGL.
//    Color and depth must both arrive: the grid and the gizmos depth-test against it.
// 2. Picking through FramePass::Pick(): prim path and hit point at a pixel.
// 3. Another render delegate (Embree, standing in for Cycles or Arnold) presented the same way.
// 4. A Storm wireframe pass layered over the Embree pass's color and depth.
// 5. Ambient occlusion, FXAA and the outline.
// 6. A real window on screen: drawn as HydraViewportWindow draws its own (frame pass into a
//    framebuffer object, blitted to the window, swapped), then grabbed by its handle. Resized.
// 7. Several viewports. a) The app's way: each its own window, GL context (one share
//    group), Hgi and render index; one frees its pass without drawing, the others go on
//    (the HgiGL garbage hazard of hydra_viewport_window.cpp). b) Route B's shared
//    population: one context made current on several windows, one Hgi, one render index,
//    one frame pass per window.
// 8. A large stage, timed through an HVT frame pass and through UsdImagingGLEngine.
// 9. A renderer as a layer over Storm (docs/in-progress/VIEWPORT_LAYERS.md, phase 0): a framebuffer
//    of its own, cleared to transparent, blended over Storm's. Says whether its background is
//    transparent, without lights and with a dome light, and whether its depth is right.
//
// A second argument picks sections by name: basic (1-5), window, multi, shared, large, layers;
// default all. A third gives the large stage's cubes per side (default 40: 64,000 cubes). A
// fourth names the layers' renderer by its plugin id (default Embree's): its plugins go on
// PXR_PLUGINPATH_NAME, or, where they need a library loaded first (Arnold's core), in
// HVT_SPIKE_PLUGINS, with that library in HVT_SPIKE_PRELOAD.
// Hydra's errors are counted per section: a section that raised any fails.

#include <hvt/engine/framePass.h>
#include <hvt/engine/renderBufferManager.h>
#include <hvt/engine/taskCreationHelpers.h>
#include <hvt/engine/taskManager.h>
#include <hvt/engine/viewportEngine.h>
#include <hvt/tasks/fxaaTask.h>
#include <hvt/tasks/outline/outlineManager.h>
#include <hvt/tasks/resources.h>
#include <hvt/tasks/ssaoTask.h>

#include <pxr/base/gf/frustum.h>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/plug/registry.h>
#include <pxr/base/tf/diagnosticMgr.h>
#include <pxr/base/tf/error.h>
#include <pxr/base/tf/warning.h>
#include <pxr/imaging/glf/simpleLight.h>
#include <pxr/imaging/glf/simpleMaterial.h>
#include <pxr/imaging/hd/driver.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/pickTask.h>
#include <pxr/imaging/hdx/task.h>
#include <pxr/imaging/hdsi/domeLightCameraVisibilitySceneIndex.h>
#include <pxr/imaging/hdx/tokens.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/cube.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/sphere.h>
#include <pxr/usd/usdGeom/xformCommonAPI.h>
#include <pxr/usd/usdLux/distantLight.h>
#include <pxr/usd/usdLux/domeLight.h>
#include <pxr/usd/sdf/attributeSpec.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usdImaging/usdImagingGL/engine.h>
#include <pxr/usdImaging/usdImagingGL/renderParams.h>

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLExtraFunctions>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QPixmap>
#include <QScreen>
#include <QSurfaceFormat>
#include <QWindow>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <dlfcn.h>
#endif

PXR_NAMESPACE_USING_DIRECTIVE

namespace {

constexpr int kWidth = 512;
constexpr int kHeight = 512;
constexpr double kNear = 1.0;
constexpr double kFar = 100.0;
constexpr double kPi = 3.14159265358979323846;
const GfVec4f kBackground(0.2f, 0.2f, 0.25f, 1.0f);

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    std::fflush(stdout);
    if (!ok) ++g_failures;
}

// Every error Hydra raises (TF_RUNTIME_ERROR, TF_CODING_ERROR, failed TF_VERIFY: HgiGL's GL
// error checks among them), counted, so a section can check it raised none. The first few
// still go to stderr.
class ErrorLog : public TfDiagnosticMgr::Delegate {
public:
    void IssueError(const TfError& error) override { note(error.GetCommentary()); }
    void IssueFatalError(const TfCallContext&, const std::string& message) override { note(message); }
    void IssueStatus(const TfStatus&) override {}
    void IssueWarning(const TfWarning&) override {}
    int count() const { return m_count; }
    std::string last() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_last;
    }

private:
    void note(const std::string& message) {
        const int n = ++m_count;
        std::lock_guard<std::mutex> lock(m_mutex);
        m_last = message;
        if (n <= 5) std::fprintf(stderr, "Hydra error: %s\n", message.c_str());
    }
    std::atomic<int> m_count{0};
    mutable std::mutex m_mutex;
    std::string m_last;
};
ErrorLog g_errors;

// Checks that Hydra raised no error since `before` (a g_errors.count()).
void checkNoErrors(const char* section, int before) {
    const int raised = g_errors.count() - before;
    check(raised == 0, std::string(section) + ": no Hydra errors" +
                           (raised ? " (" + std::to_string(raised) + ", the last: " + g_errors.last() + ")" : ""));
}

double msSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// A 2 x 2 x 2 cube at the origin, a sphere of radius 1 at x = 2.5; both front faces at z = 1.
UsdStageRefPtr makeStage() {
    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    UsdGeomSetStageUpAxis(stage, UsdGeomTokens->y);
    UsdGeomCube cube = UsdGeomCube::Define(stage, SdfPath("/World/Cube"));
    cube.CreateSizeAttr(VtValue(2.0));
    cube.CreateDisplayColorAttr(VtValue(VtVec3fArray{GfVec3f(0.8f, 0.2f, 0.2f)}));
    UsdGeomSphere sphere = UsdGeomSphere::Define(stage, SdfPath("/World/Sphere"));
    sphere.CreateRadiusAttr(VtValue(1.0));
    sphere.CreateDisplayColorAttr(VtValue(VtVec3fArray{GfVec3f(0.2f, 0.3f, 0.9f)}));
    UsdGeomXformCommonAPI(sphere).SetTranslate(GfVec3d(2.5, 0.0, 0.0));
    return stage;
}

// Looking down -z from z = 10, so the front faces are 9 away.
GfFrustum makeFrustum(double aspect = 1.0) {
    GfFrustum frustum;
    frustum.SetPerspective(45.0, aspect, kNear, kFar);
    frustum.SetPosition(GfVec3d(0.0, 0.0, 10.0));
    return frustum;
}

// The window pixel (top-left origin) a world point lands on.
GfVec2i pixelOf(const GfFrustum& frustum, const GfVec3d& point) {
    const GfVec3d ndc = (frustum.ComputeViewMatrix() * frustum.ComputeProjectionMatrix()).Transform(point);
    return GfVec2i(static_cast<int>((ndc[0] * 0.5 + 0.5) * kWidth), static_cast<int>((0.5 - ndc[1] * 0.5) * kHeight));
}

// A depth buffer value back to the distance in front of the eye.
double eyeDepth(float depth) {
    const double ndc = 2.0 * depth - 1.0;
    return 2.0 * kNear * kFar / (kFar + kNear - ndc * (kFar - kNear));
}

struct Pass {
    hvt::RenderIndexProxyPtr renderIndex;
    HdSceneIndexBaseRefPtr sceneIndex;
    hvt::FramePassPtr framePass;
};

Pass makePass(const std::string& renderer, HdDriver* driver, UsdStageRefPtr stage, const char* uid) {
    Pass pass;
    hvt::RendererDescriptor renderDesc;
    renderDesc.hgiDriver = driver;
    renderDesc.rendererName = renderer;
    hvt::ViewportEngine::CreateRenderer(pass.renderIndex, renderDesc);
    if (!pass.renderIndex || !pass.renderIndex->RenderIndex()) return pass;
    pass.sceneIndex = hvt::ViewportEngine::CreateUSDSceneIndex(stage);
    pass.renderIndex->RenderIndex()->InsertSceneIndex(pass.sceneIndex, SdfPath::AbsoluteRootPath());
    hvt::FramePassDescriptor passDesc;
    passDesc.renderIndex = pass.renderIndex->RenderIndex();
    passDesc.uid = SdfPath(uid);
    pass.framePass = hvt::ViewportEngine::CreateFramePass(passDesc);
    return pass;
}

void setView(hvt::FramePass& pass, const GfFrustum& frustum, int width = kWidth, int height = kHeight) {
    hvt::FramePassParams& params = pass.params();
    params.renderBufferSize = GfVec2i(width, height);
    params.viewInfo.framing = hvt::ViewParams::GetDefaultFraming(width, height);
    params.viewInfo.viewMatrix = frustum.ComputeViewMatrix();
    params.viewInfo.projectionMatrix = frustum.ComputeProjectionMatrix();
    params.viewInfo.cameraPosition = frustum.GetPosition();
    GlfSimpleLight light;
    light.SetPosition(GfVec4f(0.0f, 0.0f, 10.0f, 1.0f));
    light.SetDiffuse(GfVec4f(1.0f));
    light.SetSpecular(GfVec4f(0.0f));
    params.viewInfo.lights = {light};
    params.viewInfo.material = GlfSimpleMaterial();
    params.viewInfo.ambient = GfVec4f(0.15f, 0.15f, 0.15f, 1.0f);
    params.colorspace = HdxColorCorrectionTokens->sRGB;
    params.backgroundColor = kBackground;
    // Off by default in HVT. Storm fills its depth anyway; a ray tracer such as Embree writes
    // depth only where a ray hits, so without the clear the background keeps whatever the
    // buffer held (zeros on Windows, which put the background in front of everything).
    params.clearBackgroundDepth = true;
    params.backgroundDepth = 1.0f;
    params.enableSelection = false;
}

// A framebuffer object of the current context, made as HydraViewportWindow makes its own.
class Target {
public:
    explicit Target(QSize size = QSize(kWidth, kHeight)) {
        QOpenGLFramebufferObjectFormat format;
        format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
        format.setInternalTextureFormat(0x8058 /* GL_RGBA8 */);
        m_fbo = std::make_unique<QOpenGLFramebufferObject>(size, format);
    }
    // As HydraViewportWindow does before Hydra composites: Storm's present blends over our
    // color and depth-tests against our depth.
    void bindAndClear() {
        m_fbo->bind();
        auto* gl = QOpenGLContext::currentContext()->functions();
        gl->glViewport(0, 0, m_fbo->width(), m_fbo->height());
        gl->glClearColor(kBackground[0], kBackground[1], kBackground[2], 1.0f);
        gl->glClearDepthf(1.0f);
        gl->glClear(0x00004000 | 0x00000100);  // GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT
    }
    uint32_t handle() const { return m_fbo->handle(); }
    QOpenGLFramebufferObject* fbo() const { return m_fbo.get(); }
    QSize size() const { return m_fbo->size(); }
    QImage color() { return m_fbo->toImage(); }
    float depth(int x, int y) {
        float value = -1.0f;
        m_fbo->bind();
        QOpenGLContext::currentContext()->functions()->glReadPixels(x, m_fbo->height() - 1 - y, 1, 1, 0x1902 /* GL_DEPTH_COMPONENT */,
                                                                    0x1406 /* GL_FLOAT */, &value);
        QOpenGLFramebufferObject::bindDefault();
        return value;
    }

private:
    std::unique_ptr<QOpenGLFramebufferObject> m_fbo;
};

// Renders until converged (at least twice, for at most `maxSeconds`), presenting into
// `target` each time unless `present` is false. Returns the frames drawn.
int renderInto(Target& target, bool present, double maxSeconds, const std::function<void()>& render,
               const std::function<bool()>& converged) {
    int frames = 0;
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < maxSeconds) {
        if (present) target.bindAndClear();
        render();
        ++frames;
        if (frames >= 2 && converged()) break;
    }
    QOpenGLContext::currentContext()->functions()->glFinish();
    QOpenGLFramebufferObject::bindDefault();
    return frames;
}

void presentTo(hvt::FramePass& pass, const Target& target) {
    pass.GetRenderBufferManager()->SetPresentationOutput(HgiTokens->OpenGL, VtValue(target.handle()));
}

int colorDistance(QRgb a, const QColor& b) {
    return std::abs(qRed(a) - b.red()) + std::abs(qGreen(a) - b.green()) + std::abs(qBlue(a) - b.blue());
}

// The background as the present leaves it: sRGB-encoded by Storm's color correction or not,
// depending on the delegate, so taken from a corner the scene doesn't reach.
QColor cornerColor(const QImage& image) { return QColor(image.pixel(4, 4)); }

// `point` is a point on the cube's surface, seen through `frustum`: it must be drawn, and the
// framebuffer's depth there must be its distance in front of the eye.
void checkFrame(const char* name, Target& target, const GfFrustum& frustum, const GfVec3d& point) {
    const GfVec2i centre = pixelOf(frustum, point);
    const double expected = -frustum.ComputeViewMatrix().Transform(point)[2];
    const QImage image = target.color();
    const QColor background = cornerColor(image);
    check(colorDistance(image.pixel(centre[0], centre[1]), background) > 30,
          std::string(name) + ": the cube is drawn (colour differs from the corner)");
    const float centreDepth = target.depth(centre[0], centre[1]);
    const float cornerDepth = target.depth(4, 4);
    char buffer[200];
    std::snprintf(buffer, sizeof buffer, "%s: depth on the cube is its distance (%.3f away, %.3f expected; raw %.6f)",
                  name, eyeDepth(centreDepth), expected, centreDepth);
    check(centreDepth > 0.0f && centreDepth < 1.0f && std::abs(eyeDepth(centreDepth) - expected) < 0.1, buffer);
    std::snprintf(buffer, sizeof buffer, "%s: depth at a corner is the far plane (raw %.6f)", name, cornerDepth);
    check(cornerDepth > 0.99999f, buffer);
}

// Which of a pass's tasks say they haven't converged: FramePass::IsConverged() is all of them.
void printUnconverged(const char* name, hvt::FramePass& pass) {
    const hvt::TaskManagerPtr& manager = pass.GetTaskManager();
    SdfPathVector all, enabled;
    manager->GetTaskPaths(hvt::TaskFlagsBits::kExecutableBit, false, all);
    manager->GetTaskPaths(hvt::TaskFlagsBits::kExecutableBit, true, enabled);
    std::string tasks;
    for (const SdfPath& path : all) {
        const auto hdx = std::dynamic_pointer_cast<HdxTask>(manager->GetTask(path));
        if (hdx && !hdx->IsConverged()) {
            const bool on = std::find(enabled.begin(), enabled.end(), path) != enabled.end();
            tasks += " " + path.GetString() + (on ? "" : " (disabled)");
        }
    }
    std::printf("      %s: not converged:%s\n", name, tasks.empty() ? " none" : tasks.c_str());
}

// FramePass::IsConverged() without the disabled tasks. HVT's own asks them too, and a Storm
// pass's colorizeSelectionTask is never enabled (HVT colors the selection that way for other
// delegates only), never runs, and never says it has converged.
bool enabledTasksConverged(hvt::FramePass& pass) {
    const hvt::TaskManagerPtr& manager = pass.GetTaskManager();
    SdfPathVector enabled;
    manager->GetTaskPaths(hvt::TaskFlagsBits::kExecutableBit, true, enabled);
    for (const SdfPath& path : enabled) {
        const auto hdx = std::dynamic_pointer_cast<HdxTask>(manager->GetTask(path));
        if (hdx && !hdx->IsConverged()) return false;
    }
    return true;
}

// Renders a pass into `target` until its enabled tasks have converged; its image.
QImage renderImage(Target& target, hvt::FramePass& pass) {
    presentTo(pass, target);
    renderInto(target, true, 5.0, [&] { pass.Render(); }, [&] { return enabledTasksConverged(pass); });
    return target.color();
}

// How many pixels of `b` differ from `a` by more than `threshold` (sum over R, G and B), how
// many of those are darker in `b`, and the box they lie in.
struct Difference {
    int changed = 0;
    int darker = 0;
    QRect box;
};

Difference compare(const QImage& a, const QImage& b, int threshold) {
    Difference d;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x) {
            const QRgb pa = a.pixel(x, y), pb = b.pixel(x, y);
            if (colorDistance(pb, QColor(pa)) <= threshold) continue;
            ++d.changed;
            if (qGray(pb) < qGray(pa)) ++d.darker;
            d.box = d.box.united(QRect(x, y, 1, 1));
        }
    return d;
}

std::string describe(const Difference& d) {
    char buffer[160];
    std::snprintf(buffer, sizeof buffer, "%d pixels changed (%.2f%%), %d darker, in x %d-%d, y %d-%d", d.changed,
                  100.0 * d.changed / (kWidth * kHeight), d.darker, d.box.left(), d.box.right(), d.box.top(),
                  d.box.bottom());
    return buffer;
}

struct PickResult {
    SdfPath path;
    GfVec3d point;
};

PickResult pickAt(hvt::FramePass& pass, const GfFrustum& frustum, const GfVec2i& pixel) {
    const GfVec2d ndc(2.0 * (pixel[0] + 0.5) / kWidth - 1.0, 1.0 - 2.0 * (pixel[1] + 0.5) / kHeight);
    const GfFrustum narrowed = frustum.ComputeNarrowedFrustum(ndc, GfVec2d(1.0 / kWidth, 1.0 / kHeight));
    HdxPickTaskContextParams params = pass.GetDefaultPickParams();
    params.viewMatrix = narrowed.ComputeViewMatrix();
    params.projectionMatrix = narrowed.ComputeProjectionMatrix();
    params.pickTarget = HdxPickTokens->pickPrimsAndInstances;
    params.resolveMode = HdxPickTokens->resolveNearestToCenter;
    HdxPickHitVector hits;
    params.outHits = &hits;
    pass.Pick(params);
    if (hits.empty()) return {};
    return {hits.front().objectId, hits.front().worldSpaceHitPoint};
}

// Frees a pass in the order its parts depend on each other: the frame pass uses the render
// index, which holds the scene index.
void release(Pass& pass) {
    pass.framePass.reset();
    pass.sceneIndex = nullptr;
    pass.renderIndex.reset();
}

// --- Windows on screen -------------------------------------------------------------------

void pumpEvents(double ms) {
    const auto start = std::chrono::steady_clock::now();
    while (msSince(start) < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
}

// A viewport's kind of window: a QWindow with an OpenGL surface, shown and exposed.
std::unique_ptr<QWindow> makeWindow(const QString& title, int x, QSize size) {
    auto window = std::make_unique<QWindow>();
    window->setSurfaceType(QSurface::OpenGLSurface);
    window->setTitle(title);
    window->setGeometry(QRect(QPoint(80 + x, 80), size));
    window->show();
    const auto start = std::chrono::steady_clock::now();
    while (!window->isExposed() && msSince(start) < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    pumpEvents(100);
    return window;
}

// The window's size in device pixels, which the framebuffer has to match.
QSize pixelSize(const QWindow& window) {
    const qreal ratio = window.devicePixelRatio();
    return QSize(qRound(window.width() * ratio), qRound(window.height() * ratio));
}

// As HydraViewportWindow ends a frame: the framebuffer Hydra drew into, blitted to the
// window's own, then swapped. The context must be current on the window. Returns the centre
// pixel of the window's framebuffer, read back after the blit and before the swap.
QColor showInWindow(QOpenGLContext& context, QWindow& window, Target& target) {
    const QRect rect(QPoint(0, 0), target.size());
    QOpenGLFramebufferObject::blitFramebuffer(nullptr, rect, target.fbo(), rect);
    QOpenGLFramebufferObject::bindDefault();
    unsigned char pixel[4] = {0, 0, 0, 0};
    context.functions()->glReadPixels(rect.width() / 2, rect.height() / 2, 1, 1, 0x1908 /* GL_RGBA */,
                                      0x1401 /* GL_UNSIGNED_BYTE */, pixel);
    context.swapBuffers(&window);
    return QColor(pixel[0], pixel[1], pixel[2]);
}

// What the window shows on screen, grabbed by its handle (never a screen region).
QImage grabWindow(QWindow& window) {
    pumpEvents(150);
    return window.screen()->grabWindow(window.winId()).toImage();
}

QColor centreOf(const QImage& image) { return QColor(image.pixel(image.width() / 2, image.height() / 2)); }

// The centre of `image` is drawn: it differs from its corner.
bool centreDrawn(const QImage& image) {
    if (image.isNull()) return false;
    const QColor corner(image.pixel(4, 4));
    return colorDistance(image.pixel(image.width() / 2, image.height() / 2), corner) > 30;
}

// The window's framebuffer has the frame: its centre as read back by showInWindow().
void checkWindowFramebuffer(const std::string& what, const QColor& windowCentre, const QImage& drawn) {
    check(colorDistance(windowCentre.rgb(), centreOf(drawn)) <= 30 && centreDrawn(drawn), what);
}

// The screen grab shows the frame, where the platform gives one: under WSLg (XWayland) a
// GL window grabs all black, whatever it shows.
void checkScreenGrab(const std::string& what, const QImage& shown, const QImage& drawn) {
    const bool empty = shown.isNull() || (qGray(shown.pixel(4, 4)) == 0 && qGray(centreOf(shown).rgb()) == 0 &&
                                          qGray(shown.pixel(shown.width() - 5, shown.height() - 5)) == 0);
    if (empty) {
        std::printf("SKIP  %s: the screen grab is empty on this platform\n", what.c_str());
        return;
    }
    check(centreDrawn(shown) && colorDistance(centreOf(shown).rgb(), centreOf(drawn)) <= 30, what);
}

// A viewport as the app makes one: its own window, context (in the share group), Hgi,
// framebuffer and frame pass.
struct Viewport {
    std::unique_ptr<QWindow> window;
    std::unique_ptr<QOpenGLContext> context;
    HgiUniquePtr hgi;
    std::unique_ptr<HdDriver> driver;
    std::unique_ptr<Target> target;
    Pass pass;
    GfFrustum frustum;
    QColor windowCentre;  // of its last frame, read from the window's framebuffer
};

bool makeViewportPass(Viewport& v, UsdStageRefPtr stage, const char* uid) {
    v.pass = makePass("HdStormRendererPlugin", v.driver.get(), stage, uid);
    if (!v.pass.framePass) return false;
    setView(*v.pass.framePass, v.frustum, v.target->size().width(), v.target->size().height());
    presentTo(*v.pass.framePass, *v.target);
    return true;
}

// Leaves the viewport's context current on its window.
bool openViewport(Viewport& v, const QString& title, int x, QOpenGLContext* shareWith, UsdStageRefPtr stage,
                  const char* uid, const GfFrustum& frustum) {
    v.window = makeWindow(title, x, QSize(320, 320));
    v.context = std::make_unique<QOpenGLContext>();
    v.context->setShareContext(shareWith);
    if (!v.context->create() || !v.context->makeCurrent(v.window.get())) return false;
    v.hgi = Hgi::CreatePlatformDefaultHgi();
    v.driver = std::make_unique<HdDriver>(HdDriver{HgiTokens->renderDriver, VtValue(v.hgi.get())});
    v.target = std::make_unique<Target>(pixelSize(*v.window));
    v.frustum = frustum;
    return makeViewportPass(v, stage, uid);
}

// Draws a frame into the viewport's framebuffer and shows it in its window; the frame.
QImage drawViewport(Viewport& v) {
    v.context->makeCurrent(v.window.get());
    renderInto(*v.target, true, 5.0, [&] { v.pass.framePass->Render(); }, [&] { return enabledTasksConverged(*v.pass.framePass); });
    v.windowCentre = showInWindow(*v.context, *v.window, *v.target);
    return v.target->color();
}

// Everything of the viewport's GL freed in its own context, as the app does.
void closeViewport(Viewport& v) {
    if (v.context && v.window) v.context->makeCurrent(v.window.get());
    release(v.pass);
    v.target.reset();
    v.driver.reset();
    v.hgi.reset();
    if (v.context) v.context->doneCurrent();
    v.context.reset();
    v.window.reset();
}

// A camera looking at the origin from `distance` away, `degrees` around the up axis.
GfFrustum orbitFrustum(double degrees, double distance, double height, double aspect, double farPlane = kFar) {
    const double radians = degrees * kPi / 180.0;
    GfFrustum frustum;
    frustum.SetPerspective(45.0, aspect, kNear, farPlane);
    GfMatrix4d lookAt;
    lookAt.SetLookAt(GfVec3d(distance * std::sin(radians), height, distance * std::cos(radians)), GfVec3d(0.0),
                     GfVec3d(0.0, 1.0, 0.0));
    frustum.SetPositionAndRotationFromMatrix(lookAt.GetInverse());
    return frustum;
}

// 6. One window on screen, drawn as the viewport draws, then resized.
void runWindow(QOpenGLContext& shareWith, const QDir& out) {
    const int errorsBefore = g_errors.count();
    UsdStageRefPtr stage = makeStage();
    Viewport v;
    v.window = makeWindow("hvt_spike: window", 0, QSize(kWidth, kHeight));
    check(v.window->isExposed(), "Window: shown and exposed");
    v.context = std::make_unique<QOpenGLContext>();
    v.context->setShareContext(&shareWith);
    if (!v.context->create() || !v.context->makeCurrent(v.window.get())) {
        check(false, "Window: a GL context current on the window");
        return;
    }
    check(QOpenGLContext::areSharing(v.context.get(), &shareWith), "Window: its context shares with the others'");
    v.hgi = Hgi::CreatePlatformDefaultHgi();
    v.driver = std::make_unique<HdDriver>(HdDriver{HgiTokens->renderDriver, VtValue(v.hgi.get())});

    const auto drawAndCheck = [&](const char* name) {
        const QSize px = pixelSize(*v.window);
        v.context->makeCurrent(v.window.get());
        v.target = std::make_unique<Target>(px);
        v.frustum = makeFrustum(double(px.width()) / px.height());
        if (!v.pass.framePass) {
            makeViewportPass(v, stage, "/windowPass");
        } else {
            setView(*v.pass.framePass, v.frustum, px.width(), px.height());
            presentTo(*v.pass.framePass, *v.target);
        }
        const QImage drawn = drawViewport(v);
        const float depth = v.target->depth(px.width() / 2, px.height() / 2);
        const QImage shown = grabWindow(*v.window);
        drawn.save(out.filePath(QString("6_window_%1_drawn.png").arg(name)));
        shown.save(out.filePath(QString("6_window_%1_shown.png").arg(name)));
        char buffer[240];
        std::snprintf(buffer, sizeof buffer, "Window %s: %dx%d device pixels (ratio %.2f), grabbed %dx%d", name,
                      px.width(), px.height(), v.window->devicePixelRatio(), shown.width(), shown.height());
        std::printf("      %s\n", buffer);
        check(centreDrawn(drawn), std::string("Window ") + name + ": the cube is drawn into the framebuffer");
        checkWindowFramebuffer(std::string("Window ") + name + ": the window's own framebuffer has it (read back before the swap)",
                               v.windowCentre, drawn);
        checkScreenGrab(std::string("Window ") + name + ": the window shows it on screen (grabbed by its handle)", shown,
                        drawn);
        std::snprintf(buffer, sizeof buffer, "Window %s: depth on the cube is its distance (%.3f away, 9.000 expected)",
                      name, eyeDepth(depth));
        check(std::abs(eyeDepth(depth) - 9.0) < 0.1, buffer);
    };
    drawAndCheck("first");
    // Resized, as a docked panel is: a new framebuffer and render size, the pass kept.
    v.window->resize(700, 420);
    pumpEvents(300);
    drawAndCheck("resized");
    closeViewport(v);
    checkNoErrors("Window", errorsBefore);
}

// 7a. Three viewports the app's way, each with its own context in one share group, its own
// Hgi and render index. Then the hazard of hydra_viewport_window.cpp's comment: one frees
// its pass (queueing GL garbage in HgiGL's shared lists) without drawing a frame to collect
// it, and the others go on drawing and collect it in their contexts.
void runMulti(QOpenGLContext& shareWith, const QDir& out) {
    const int errorsBefore = g_errors.count();
    UsdStageRefPtr stage = makeStage();
    std::vector<Viewport> views(3);
    const char* uids[] = {"/viewA", "/viewB", "/viewC"};
    bool opened = true;
    for (int i = 0; i < 3; ++i) {
        opened &= openViewport(views[i], QString("hvt_spike: viewport %1").arg(char('A' + i)), 340 * i, &shareWith, stage,
                               uids[i], orbitFrustum(-40.0 + 40.0 * i, 9.0, 3.0, 1.0));
    }
    check(opened, "Viewports: three, each with its own context, Hgi and render index");
    if (!opened) {
        for (Viewport& v : views) closeViewport(v);
        return;
    }
    const auto drawRounds = [&](int rounds, const std::vector<int>& which) {
        std::vector<QImage> last(3);
        for (int round = 0; round < rounds; ++round) {
            for (int i : which) last[i] = drawViewport(views[i]);
        }
        return last;
    };
    std::vector<QImage> images = drawRounds(5, {0, 1, 2});
    for (int i = 0; i < 3; ++i) {
        images[i].save(out.filePath(QString("7a_view%1.png").arg(char('A' + i))));
        check(centreDrawn(images[i]), std::string("Viewports: ") + char('A' + i) + " draws the cube, taking turns");
    }
    check(images[0] != images[2], "Viewports: A and C each draw their own camera");

    // B frees its pass without drawing; A and C draw on and collect its garbage.
    views[1].context->makeCurrent(views[1].window.get());
    release(views[1].pass);
    views[1].context->doneCurrent();
    images = drawRounds(5, {0, 2});
    check(centreDrawn(images[0]) && centreDrawn(images[2]),
          "Viewports: A and C draw on after B freed its pass without drawing");
    views[1].context->makeCurrent(views[1].window.get());
    const bool remade = makeViewportPass(views[1], stage, "/viewB2");
    images = drawRounds(5, {0, 1, 2});
    check(remade && centreDrawn(images[0]) && centreDrawn(images[1]) && centreDrawn(images[2]),
          "Viewports: B comes back with a new pass, all three draw");

    // C closes entirely (context and all); A and B go on.
    closeViewport(views[2]);
    images = drawRounds(5, {0, 1});
    check(centreDrawn(images[0]) && centreDrawn(images[1]), "Viewports: A and B draw on after C closed");
    checkWindowFramebuffer("Viewports: A's window framebuffer has its frame", views[0].windowCentre, images[0]);
    const QImage shownA = grabWindow(*views[0].window);
    shownA.save(out.filePath("7a_viewA_shown.png"));
    checkScreenGrab("Viewports: A's window shows its frame on screen", shownA, images[0]);
    closeViewport(views[0]);
    closeViewport(views[1]);
    checkNoErrors("Viewports", errorsBefore);
}

// 7b. Route B's shared population: one context made current on two windows in turn, one
// Hgi, one render index, a frame pass per window with its own camera.
void runShared(QOpenGLContext& shareWith, const QDir& out) {
    const int errorsBefore = g_errors.count();
    UsdStageRefPtr stage = makeStage();
    std::unique_ptr<QWindow> windows[2] = {makeWindow("hvt_spike: shared A", 0, QSize(320, 320)),
                                           makeWindow("hvt_spike: shared B", 340, QSize(320, 320))};
    QOpenGLContext context;
    context.setShareContext(&shareWith);
    if (!context.create() || !context.makeCurrent(windows[0].get())) {
        check(false, "Shared: a context current on the first window");
        return;
    }
    {
        HgiUniquePtr hgi = Hgi::CreatePlatformDefaultHgi();
        HdDriver driver{HgiTokens->renderDriver, VtValue(hgi.get())};
        std::unique_ptr<Target> targets[2];
        for (int i = 0; i < 2; ++i) targets[i] = std::make_unique<Target>(pixelSize(*windows[i]));

        // The first view populates the render index; the second only adds a frame pass on it.
        const auto populateStart = std::chrono::steady_clock::now();
        Pass first = makePass("HdStormRendererPlugin", &driver, stage, "/sharedA");
        hvt::FramePassDescriptor desc;
        desc.renderIndex = first.renderIndex->RenderIndex();
        desc.uid = SdfPath("/sharedB");
        hvt::FramePassPtr second = hvt::ViewportEngine::CreateFramePass(desc);
        hvt::FramePass* passes[2] = {first.framePass.get(), second.get()};
        for (int i = 0; i < 2; ++i) {
            setView(*passes[i], orbitFrustum(-35.0 + 70.0 * i, 9.0, 3.0, 1.0), targets[i]->size().width(),
                    targets[i]->size().height());
            presentTo(*passes[i], *targets[i]);
        }
        QImage images[2];
        QColor windowCentres[2];
        double firstFrameMs[2] = {0.0, 0.0};
        for (int round = 0; round < 5; ++round) {
            for (int i = 0; i < 2; ++i) {
                context.makeCurrent(windows[i].get());
                const auto start = std::chrono::steady_clock::now();
                renderInto(*targets[i], true, 5.0, [&] { passes[i]->Render(); }, [&] { return enabledTasksConverged(*passes[i]); });
                if (round == 0) firstFrameMs[i] = i == 0 ? msSince(populateStart) : msSince(start);
                windowCentres[i] = showInWindow(context, *windows[i], *targets[i]);
                images[i] = targets[i]->color();
            }
        }
        std::printf("      Shared: first view %.1f ms with population, second view %.1f ms on the same render index\n",
                    firstFrameMs[0], firstFrameMs[1]);
        for (int i = 0; i < 2; ++i) {
            images[i].save(out.filePath(QString("7b_shared%1.png").arg(char('A' + i))));
            check(centreDrawn(images[i]), std::string("Shared: view ") + char('A' + i) +
                                              " draws from the one render index, in its own window");
        }
        check(images[0] != images[1], "Shared: each view has its own camera");
        for (int i = 0; i < 2; ++i) {
            checkWindowFramebuffer(std::string("Shared: window ") + char('A' + i) + "'s framebuffer has its frame",
                                   windowCentres[i], images[i]);
        }
        const QImage shownB = grabWindow(*windows[1]);
        shownB.save(out.filePath("7b_sharedB_shown.png"));
        checkScreenGrab("Shared: the second window shows its frame on screen", shownB, images[1]);

        context.makeCurrent(windows[0].get());
        second.reset();
        release(first);
        targets[0].reset();
        targets[1].reset();
    }
    context.doneCurrent();
    checkNoErrors("Shared", errorsBefore);
}

// 8. n x n x n cubes, 2.5 apart, centred on the origin.
// Written as specs in one change block (the Usd API can't be used inside one), so the stage
// composes once.
UsdStageRefPtr makeLargeStage(int n) {
    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    UsdGeomSetStageUpAxis(stage, UsdGeomTokens->y);
    const SdfLayerHandle layer = stage->GetRootLayer();
    const double offset = (n - 1) * 2.5 / 2.0;
    const VtTokenArray xformOpOrder{TfToken("xformOp:translate")};
    SdfChangeBlock block;
    const SdfPrimSpecHandle world = SdfPrimSpec::New(layer->GetPseudoRoot(), "World", SdfSpecifierDef, "Xform");
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j)
            for (int k = 0; k < n; ++k) {
                const SdfPrimSpecHandle cube = SdfPrimSpec::New(
                    world, "C_" + std::to_string(i) + "_" + std::to_string(j) + "_" + std::to_string(k), SdfSpecifierDef, "Cube");
                SdfAttributeSpec::New(cube, "size", SdfValueTypeNames->Double)->SetDefaultValue(VtValue(1.0));
                SdfAttributeSpec::New(cube, "primvars:displayColor", SdfValueTypeNames->Color3fArray)
                    ->SetDefaultValue(VtValue(VtVec3fArray{GfVec3f(float(i) / n, float(j) / n, 0.5f + 0.5f * float(k) / n)}));
                SdfAttributeSpec::New(cube, "xformOp:translate", SdfValueTypeNames->Double3)
                    ->SetDefaultValue(VtValue(GfVec3d(i * 2.5 - offset, j * 2.5 - offset, k * 2.5 - offset)));
                SdfAttributeSpec::New(cube, "xformOpOrder", SdfValueTypeNames->TokenArray, SdfVariabilityUniform)
                    ->SetDefaultValue(VtValue(xformOpOrder));
            }
    return stage;
}

struct Timing {
    double firstFrameMs = 0.0;  // population, sync and the first frame
    double frameMs = 0.0;       // average over orbiting frames after that
    QImage image;
};

void printTiming(const char* name, const Timing& t) {
    std::printf("      %s: first frame %.0f ms (with population), then %.2f ms a frame (%.0f fps)\n", name,
                t.firstFrameMs, t.frameMs, t.frameMs > 0.0 ? 1000.0 / t.frameMs : 0.0);
}

// The large stage through an HVT frame pass and through UsdImagingGLEngine, in the same
// context and framebuffer: the first frame (population included), then frames with the
// camera orbiting, each finished on the GPU (glFinish) before the next.
void runLarge(HdDriver& driver, Target& target, int n, const QDir& out) {
    const int errorsBefore = g_errors.count();
    auto start = std::chrono::steady_clock::now();
    UsdStageRefPtr stage = makeLargeStage(n);
    std::printf("      Large: %d cubes made in %.0f ms\n", n * n * n, msSince(start));
    const double distance = n * 2.5 * 1.9;
    const double farPlane = distance * 3.0;
    const int frames = 30;
    auto* gl = QOpenGLContext::currentContext()->functions();

    // One light for both, outside the grid (setView's is inside it).
    GlfSimpleLight light;
    light.SetPosition(GfVec4f(0.0f, float(distance), float(distance), 1.0f));
    light.SetDiffuse(GfVec4f(1.0f));
    light.SetSpecular(GfVec4f(0.0f));

    Timing hvtTiming;
    {
        start = std::chrono::steady_clock::now();
        Pass pass = makePass("HdStormRendererPlugin", &driver, stage, "/largePass");
        const auto view = [&](double degrees) {
            setView(*pass.framePass, orbitFrustum(degrees, distance, distance * 0.4, 1.0, farPlane));
            pass.framePass->params().viewInfo.lights = {light};
        };
        view(30.0);
        presentTo(*pass.framePass, target);
        target.bindAndClear();
        pass.framePass->Render();
        gl->glFinish();
        hvtTiming.firstFrameMs = msSince(start);
        // Until Storm says it's done (it may need a frame more), not timed.
        renderInto(target, true, 10.0, [&] { pass.framePass->Render(); }, [&] { return enabledTasksConverged(*pass.framePass); });
        start = std::chrono::steady_clock::now();
        for (int f = 0; f < frames; ++f) {
            view(30.0 + f);
            target.bindAndClear();
            pass.framePass->Render();
            gl->glFinish();
        }
        hvtTiming.frameMs = msSince(start) / frames;
        QOpenGLFramebufferObject::bindDefault();
        hvtTiming.image = target.color();
        release(pass);
    }
    printTiming("Large, HVT frame pass", hvtTiming);

    Timing engineTiming;
    {
        // As the viewport makes its engine: Storm, no driver given (the engine's own Hgi).
        UsdImagingGLEngine::Parameters parameters;
        parameters.rendererPluginId = TfToken("HdStormRendererPlugin");
        start = std::chrono::steady_clock::now();
        auto engine = std::make_unique<UsdImagingGLEngine>(parameters);
        // As the viewport asks for it (requestColorAov()): without it the engine on Metal
        // presents nothing into the framebuffer.
        engine->SetRendererAov(HdAovTokens->color);
        UsdImagingGLRenderParams params;
        params.clearColor = kBackground;
        params.colorCorrectionMode = HdxColorCorrectionTokens->sRGB;
        const auto renderEngine = [&](double degrees) {
            const GfFrustum frustum = orbitFrustum(degrees, distance, distance * 0.4, 1.0, farPlane);
            target.bindAndClear();
            engine->SetRenderViewport(GfVec4d(0, 0, kWidth, kHeight));
            engine->SetCameraState(frustum.ComputeViewMatrix(), frustum.ComputeProjectionMatrix());
            engine->SetLightingState({light}, GlfSimpleMaterial(), GfVec4f(0.15f, 0.15f, 0.15f, 1.0f));
            engine->Render(stage->GetPseudoRoot(), params);
            gl->glFinish();
        };
        renderEngine(30.0);
        engineTiming.firstFrameMs = msSince(start);
        for (int f = 0; f < 10 && !engine->IsConverged(); ++f) renderEngine(30.0);
        start = std::chrono::steady_clock::now();
        for (int f = 0; f < frames; ++f) renderEngine(30.0 + f);
        engineTiming.frameMs = msSince(start) / frames;
        QOpenGLFramebufferObject::bindDefault();
        engineTiming.image = target.color();
        engine.reset();
    }
    printTiming("Large, UsdImagingGLEngine", engineTiming);

    hvtTiming.image.save(out.filePath("8_large_hvt.png"));
    engineTiming.image.save(out.filePath("8_large_engine.png"));
    check(centreDrawn(hvtTiming.image), "Large: the HVT pass draws the cubes");
    check(centreDrawn(engineTiming.image), "Large: the engine draws the cubes");
    // Not a benchmark: a gross difference is what would matter for route B.
    check(hvtTiming.frameMs < engineTiming.frameMs * 2.0 + 1.0,
          "Large: an HVT frame takes no more than about twice the engine's");
    checkNoErrors("Large", errorsBefore);
}

// Sections 1 to 5, in the offscreen context's framebuffer.
void runBasic(HdDriver& driver, Target& target, const QDir& out) {
    UsdStageRefPtr stage = makeStage();
    const GfFrustum frustum = makeFrustum();
    const GfVec2i centre(kWidth / 2, kHeight / 2);
    const GfVec2i sphereCentre = pixelOf(frustum, GfVec3d(2.5, 0.0, 0.0));

    // 1. Storm, presented into our framebuffer.
    Pass storm = makePass("HdStormRendererPlugin", &driver, stage, "/stormPass");
    check(storm.framePass != nullptr, "Storm: a frame pass is made");
    if (!storm.framePass) return;
    setView(*storm.framePass, frustum);
    presentTo(*storm.framePass, target);
    const auto stormStart = std::chrono::steady_clock::now();
    const int stormFrames = renderInto(target, true, 5.0, [&] { storm.framePass->Render(); }, [&] { return enabledTasksConverged(*storm.framePass); });
    std::printf("      Storm: %d frames, %.1f ms (the first frame includes Storm's start-up)\n", stormFrames,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stormStart).count());
    check(enabledTasksConverged(*storm.framePass) && stormFrames <= 3,
          "Storm: converged by its enabled tasks after " + std::to_string(stormFrames) + " frames");
    std::printf("      Storm: FramePass::IsConverged() says %s\n", storm.framePass->IsConverged() ? "yes" : "no");
    printUnconverged("Storm", *storm.framePass);
    target.color().save(out.filePath("1_storm.png"));
    checkFrame("Storm", target, frustum, GfVec3d(0.0, 0.0, 1.0));
    {
        const QImage image = target.color();
        check(colorDistance(image.pixel(sphereCentre[0], sphereCentre[1]), cornerColor(image)) > 30,
              "Storm: the sphere is drawn where it projects");
    }

    // 2. Picking.
    {
        const PickResult cube = pickAt(*storm.framePass, frustum, centre);
        char buffer[200];
        std::snprintf(buffer, sizeof buffer, "Pick at the centre: %s at (%.3f, %.3f, %.3f), /World/Cube at z = 1 expected",
                      cube.path.GetText(), cube.point[0], cube.point[1], cube.point[2]);
        check(cube.path == SdfPath("/World/Cube") && std::abs(cube.point[2] - 1.0) < 0.01, buffer);
        const PickResult sphere = pickAt(*storm.framePass, frustum, sphereCentre);
        std::snprintf(buffer, sizeof buffer, "Pick on the sphere: %s at (%.3f, %.3f, %.3f)", sphere.path.GetText(),
                      sphere.point[0], sphere.point[1], sphere.point[2]);
        check(sphere.path == SdfPath("/World/Sphere"), buffer);
        const PickResult none = pickAt(*storm.framePass, frustum, GfVec2i(4, 4));
        check(none.path.IsEmpty(), std::string("Pick on the background: nothing (") + none.path.GetString() + ")");
    }

    // 3. Embree, presented the same way.
    const bool haveEmbree =
        static_cast<bool>(HdRendererPluginRegistry::GetInstance().GetOrCreateRendererPlugin(TfToken("HdEmbreeRendererPlugin")));
    if (!haveEmbree) {
        std::printf("SKIP  Embree isn't in this OpenUSD build\n");
    } else {
        Pass embree = makePass("HdEmbreeRendererPlugin", &driver, stage, "/embreePass");
        check(embree.framePass != nullptr, "Embree: a frame pass is made");
        if (embree.framePass) {
            setView(*embree.framePass, frustum);
            presentTo(*embree.framePass, target);
            const auto start = std::chrono::steady_clock::now();
            const int frames = renderInto(target, true, 30.0, [&] { embree.framePass->Render(); }, [&] { return embree.framePass->IsConverged(); });
            std::printf("      Embree: %d frames, %.1f ms, converged: %s\n", frames,
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
                        embree.framePass->IsConverged() ? "yes" : "no");
            printUnconverged("Embree", *embree.framePass);
            target.color().save(out.filePath("3_embree.png"));
            checkFrame("Embree", target, frustum, GfVec3d(0.0, 0.0, 1.0));
            const QImage embreeImage = target.color();

            // 4. Storm's wireframe over Embree's color and depth, as overlays over Cycles would be.
            Pass wire = makePass("HdStormRendererPlugin", &driver, stage, "/wirePass");
            setView(*wire.framePass, frustum);
            hvt::FramePassParams& wireParams = wire.framePass->params();
            wireParams.collection = HdRprimCollection(HdTokens->geometry, HdReprSelector(HdReprTokens->wire));
            wireParams.clearBackgroundColor = false;
            wireParams.clearBackgroundDepth = false;  // draws over Embree's depth
            wireParams.colorspace = HdxColorCorrectionTokens->disabled;
            embree.framePass->params().enablePresentation = false;
            presentTo(*wire.framePass, target);
            renderInto(target, true, 30.0, [&] {
                           embree.framePass->Render();
                           const hvt::RenderBufferBindings inputs =
                               embree.framePass->GetRenderBufferBindingsForNextPass({HdAovTokens->color, HdAovTokens->depth});
                           wire.framePass->Render(wire.framePass->GetRenderTasks(inputs)); }, [&] { return embree.framePass->IsConverged() && wire.framePass->IsConverged(); });
            const QImage layered = target.color();
            layered.save(out.filePath("4_storm_wire_over_embree.png"));
            checkFrame("Storm over Embree", target, frustum, GfVec3d(0.0, 0.0, 1.0));
            int changed = 0;
            for (int y = 0; y < kHeight; ++y)
                for (int x = 0; x < kWidth; ++x)
                    if (colorDistance(layered.pixel(x, y), QColor(embreeImage.pixel(x, y))) > 60) ++changed;
            const double share = 100.0 * changed / (kWidth * kHeight);
            char buffer[200];
            std::snprintf(buffer, sizeof buffer,
                          "Storm over Embree: the wireframe adds lines without replacing Embree's image (%.2f%% of pixels changed)",
                          share);
            check(changed > 0 && share < 15.0, buffer);
        }
    }

    // 5. Ambient occlusion, FXAA and the outline, each in a Storm pass of its own, compared with
    //    the same pass without it. A ground under the cube and the sphere, seen from above, so
    //    there are contact shadows for the occlusion to find.
    {
        UsdStageRefPtr effectsStage = makeStage();
        UsdGeomCube ground = UsdGeomCube::Define(effectsStage, SdfPath("/World/Ground"));
        ground.CreateSizeAttr(VtValue(1.0));
        ground.CreateDisplayColorAttr(VtValue(VtVec3fArray{GfVec3f(0.7f, 0.7f, 0.7f)}));
        UsdGeomXformCommonAPI(ground).SetTranslate(GfVec3d(1.0, -1.05, 0.0));
        UsdGeomXformCommonAPI(ground).SetScale(GfVec3f(10.0f, 0.1f, 6.0f));
        GfFrustum above;
        above.SetPerspective(45.0, 1.0, kNear, kFar);
        GfMatrix4d lookAt;
        lookAt.SetLookAt(GfVec3d(1.0, 5.0, 8.0), GfVec3d(1.0, -0.5, 0.0), GfVec3d(0.0, 1.0, 0.0));
        above.SetPositionAndRotationFromMatrix(lookAt.GetInverse());

        const auto makeEffectsPass = [&](const char* uid) {
            Pass pass = makePass("HdStormRendererPlugin", &driver, effectsStage, uid);
            setView(*pass.framePass, above);
            return pass;
        };

        Pass plain = makeEffectsPass("/plainPass");
        const QImage plainImage = renderImage(target, *plain.framePass);
        plainImage.save(out.filePath("5_plain.png"));
        const QRgb plainCorner = plainImage.pixel(4, 4);

        // Ambient occlusion, before color correction, as HVT's how-to 05 adds it.
        Pass ssao = makeEffectsPass("/ssaoPass");
        {
            hvt::FramePass* pass = ssao.framePass.get();
            auto fnCommit = [pass](hvt::TaskManager::GetTaskValueFn const& fnGetValue,
                                   hvt::TaskManager::SetTaskValueFn const& fnSetValue) {
                hvt::SSAOTaskParams params = fnGetValue(HdTokens->params).Get<hvt::SSAOTaskParams>();
                const HdxRenderTaskParams& renderParams = pass->params().renderParams;
                params.view.cameraID = renderParams.camera;
                params.view.framing = renderParams.framing;
                params.view.overrideWindowPolicy = renderParams.overrideWindowPolicy;
                params.ao.isEnabled = true;
                params.ao.amount = 1.5f;
                params.ao.sampleRadius = 0.6f;  // scene units
                fnSetValue(HdTokens->params, VtValue(params));
            };
            const SdfPath colorCorrection =
                pass->GetTaskManager()->GetTaskPath(HdxPrimitiveTokens->colorCorrectionTask);
            pass->GetTaskManager()->AddTask<hvt::SSAOTask>(hvt::SSAOTask::GetToken(), hvt::SSAOTaskParams(), fnCommit,
                                                           colorCorrection,
                                                           hvt::TaskManager::InsertionOrder::insertBefore);
        }
        const QImage ssaoImage = renderImage(target, *ssao.framePass);
        ssaoImage.save(out.filePath("5_ssao.png"));
        const Difference ssaoDiff = compare(plainImage, ssaoImage, 12);
        check(ssaoDiff.changed > 200 && ssaoDiff.darker > ssaoDiff.changed * 9 / 10 &&
                  ssaoImage.pixel(4, 4) == plainCorner,
              "SSAO: darkens the image where things meet, background untouched: " + describe(ssaoDiff));
        checkFrame("SSAO", target, above, GfVec3d(0.0, 1.0, 0.0));

        // FXAA, just before the present, as how-to 06 adds it (upstream skips that how-to on Metal).
        Pass fxaa = makeEffectsPass("/fxaaPass");
        {
            hvt::FramePass* pass = fxaa.framePass.get();
            auto fnCommit = [pass](hvt::TaskManager::GetTaskValueFn const& fnGetValue,
                                   hvt::TaskManager::SetTaskValueFn const& fnSetValue) {
                const CameraUtilFraming& framing = pass->params().renderParams.framing;
                hvt::FXAATaskParams params = fnGetValue(HdTokens->params).Get<hvt::FXAATaskParams>();
                params.pixelToUV =
                    GfVec2f(1.0f / framing.dataWindow.GetWidth(), 1.0f / framing.dataWindow.GetHeight());
                fnSetValue(HdTokens->params, VtValue(params));
            };
            const SdfPath present = pass->GetTaskManager()->GetTaskPath(HdxPrimitiveTokens->presentTask);
            pass->GetTaskManager()->AddTask<hvt::FXAATask>(TfToken("fxaaTask"), hvt::FXAATaskParams(), fnCommit, present,
                                                           hvt::TaskManager::InsertionOrder::insertBefore);
        }
        const QImage fxaaImage = renderImage(target, *fxaa.framePass);
        fxaaImage.save(out.filePath("5_fxaa.png"));
        const Difference fxaaDiff = compare(plainImage, fxaaImage, 12);
        check(fxaaDiff.changed > 100 && fxaaDiff.changed < kWidth * kHeight / 10 && fxaaImage.pixel(4, 4) == plainCorner,
              "FXAA: changes edge pixels only: " + describe(fxaaDiff));
        checkFrame("FXAA", target, above, GfVec3d(0.0, 1.0, 0.0));

        // The outline manager with the cube selected.
        Pass outlined = makeEffectsPass("/outlinePass");
        hvt::Outline::OutlineManager outline;
        // Before the present: without a position Install() appends the tasks after it, and the
        // outline is drawn into a buffer that has already gone to our framebuffer.
        outline.Install(*outlined.framePass,
                        outlined.framePass->GetTaskManager()->GetTaskPath(HdxPrimitiveTokens->presentTask),
                        hvt::TaskManager::InsertionOrder::insertBefore);
        {
            hvt::Outline::OutlineStyle style;
            style.selectedColor = GfVec4f(1.0f, 0.65f, 0.0f, 1.0f);
            outline.SetStyle(style);
            hvt::Outline::OutlineInputs inputs;
            inputs.selectedPaths = {SdfPath("/World/Cube")};
            outline.SetInputs(inputs);
        }
        const QImage outlineImage = renderImage(target, *outlined.framePass);
        outlineImage.save(out.filePath("5_outline.png"));
        const Difference outlineDiff = compare(plainImage, outlineImage, 30);
        const GfVec2i cubeTop = pixelOf(above, GfVec3d(0.0, 1.0, 0.0));
        const GfVec2i sphereTop = pixelOf(above, GfVec3d(2.5, 1.0, 0.0));
        check(outlineDiff.changed > 100 && outlineDiff.box.right() < sphereTop[0] &&
                  colorDistance(outlineImage.pixel(cubeTop[0], cubeTop[1]), QColor(plainImage.pixel(cubeTop[0], cubeTop[1]))) <= 30,
              "Outline: lines around the cube only, its inside and the sphere untouched: " + describe(outlineDiff));
        checkFrame("Outline", target, above, GfVec3d(0.0, 1.0, 0.0));
    }
}

// --- Layers ------------------------------------------------------------------------------

// What a framebuffer holds, as it is: QImage would undo the premultiplied alpha.
struct Pixels {
    int width = 0;
    int height = 0;
    std::vector<unsigned char> rgba;  // the bottom row first
    std::vector<float> depth;
};

Pixels readPixels(const Target& target) {
    Pixels pixels;
    pixels.width = target.size().width();
    pixels.height = target.size().height();
    const size_t count = static_cast<size_t>(pixels.width) * static_cast<size_t>(pixels.height);
    pixels.rgba.resize(count * 4);
    pixels.depth.resize(count);
    target.fbo()->bind();
    auto* gl = QOpenGLContext::currentContext()->functions();
    gl->glPixelStorei(0x0D05 /* GL_PACK_ALIGNMENT */, 1);
    gl->glReadPixels(0, 0, pixels.width, pixels.height, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, pixels.rgba.data());
    gl->glReadPixels(0, 0, pixels.width, pixels.height, 0x1902 /* GL_DEPTH_COMPONENT */, 0x1406 /* GL_FLOAT */, pixels.depth.data());
    QOpenGLFramebufferObject::bindDefault();
    return pixels;
}

// Whether every pixel within 6 of (x, y) is background in `reference` (Storm's picture of the
// same scene), or every one is geometry: antialiased edges, and a sphere tessellated otherwise,
// are neither.
bool allAround(const Pixels& reference, int x, int y, bool background) {
    for (int dy = -6; dy <= 6; ++dy) {
        for (int dx = -6; dx <= 6; ++dx) {
            const int px = std::clamp(x + dx, 0, reference.width - 1), py = std::clamp(y + dy, 0, reference.height - 1);
            const float depth = reference.depth[static_cast<size_t>(py) * static_cast<size_t>(reference.width) + static_cast<size_t>(px)];
            if ((depth >= 0.99999f) != background) return false;
        }
    }
    return true;
}

// Blends a layer's picture over the framebuffer bound now, by its premultiplied alpha.
class LayerBlend {
public:
    LayerBlend() {
        m_program.addShaderFromSourceCode(QOpenGLShader::Vertex, R"(#version 330 core
out vec2 uv;
void main() {
    vec2 corner = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    uv = corner;
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
})");
        m_program.addShaderFromSourceCode(QOpenGLShader::Fragment, R"(#version 330 core
in vec2 uv;
uniform sampler2D layer;
out vec4 color;
void main() { color = texture(layer, uv); })");
        m_program.link();
        m_vao.create();
    }
    void over(const Target& layer) {
        auto* gl = QOpenGLContext::currentContext()->functions();
        gl->glDisable(0x0B71 /* GL_DEPTH_TEST */);
        gl->glEnable(0x0BE2 /* GL_BLEND */);
        gl->glBlendFunc(1 /* GL_ONE */, 0x0303 /* GL_ONE_MINUS_SRC_ALPHA */);
        gl->glActiveTexture(0x84C0 /* GL_TEXTURE0 */);
        gl->glBindTexture(0x0DE1 /* GL_TEXTURE_2D */, layer.fbo()->texture());
        m_program.bind();
        m_program.setUniformValue("layer", 0);
        m_vao.bind();
        gl->glDrawArrays(4 /* GL_TRIANGLES */, 0, 3);
        m_vao.release();
        m_program.release();
        gl->glBindTexture(0x0DE1, 0);
        gl->glDisable(0x0BE2);
        gl->glEnable(0x0B71);
    }

private:
    QOpenGLShaderProgram m_program;
    QOpenGLVertexArrayObject m_vao;
};

// The dome light's map: a copy in the output folder, as Arnold writes a .tx beside it.
std::string g_domeMap;

enum class LayerLight {
    None,
    Distant,
    Dome,
    HiddenDome,
    ArnoldHiddenDome
};

const char* lightName(LayerLight light) {
    switch (light) {
        case LayerLight::None: return "no light in the stage";
        case LayerLight::Distant: return "a distant light";
        case LayerLight::Dome: return "a dome light";
        case LayerLight::HiddenDome: return "a dome light, hidden from the camera";
        case LayerLight::ArnoldHiddenDome: return "a dome light, hidden by Arnold's own attribute";
    }
    return "";
}

UsdStageRefPtr makeLayerStage(LayerLight light) {
    UsdStageRefPtr stage = makeStage();
    if (light == LayerLight::Distant) UsdLuxDistantLight::Define(stage, SdfPath("/World/Sun")).CreateIntensityAttr(VtValue(3.0f));
    if (light == LayerLight::Dome || light == LayerLight::HiddenDome || light == LayerLight::ArnoldHiddenDome) {
        UsdLuxDomeLight dome = UsdLuxDomeLight::Define(stage, SdfPath("/World/Dome"));
        dome.CreateIntensityAttr(VtValue(1.0f));
        // A map: Storm draws a dome light behind the scene only with one.
        dome.CreateTextureFileAttr(VtValue(SdfAssetPath(g_domeMap)));
        if (light == LayerLight::ArnoldHiddenDome) {
            UsdGeomPrimvarsAPI(dome).CreatePrimvar(TfToken("arnold:camera"), SdfValueTypeNames->Float, UsdGeomTokens->constant).Set(0.0f);
        }
    }
    return stage;
}

// The dome light hidden as usdcc's viewport does it: the delegate's setting, and a scene index.
Pass makeLayerPass(const std::string& renderer, HdDriver& driver, const UsdStageRefPtr& stage, bool hideDome, const char* uid) {
    Pass pass = makePass(renderer, &driver, stage, uid);
    if (!pass.framePass) return pass;
    HdRenderIndex* const index = pass.renderIndex->RenderIndex();
    if (hvt::IsStormRenderDelegate(index)) {
        // As usdcc's viewport (viewport_hydra.cpp, createFramePass()): HVT leaves this task out.
        SdfPathVector renderTasks;
        pass.framePass->GetTaskManager()->GetTaskPaths(hvt::TaskFlagsBits::kRenderTaskBit, false, renderTasks);
        hvt::FramePass* const framePass = pass.framePass.get();
        hvt::CreateSkyDomeTask(framePass->GetTaskManager(), framePass->GetRenderBufferManager(), [framePass]() -> const hvt::BasicLayerParams* { return &framePass->params(); }, renderTasks.front(), hvt::TaskManager::InsertionOrder::insertBefore);
    }
    if (hideDome) {
        index->GetRenderDelegate()->SetRenderSetting(HdRenderSettingsTokens->domeLightCameraVisibility, VtValue(false));
        index->RemoveSceneIndex(pass.sceneIndex);
        const HdsiDomeLightCameraVisibilitySceneIndexRefPtr visibility = HdsiDomeLightCameraVisibilitySceneIndex::New(pass.sceneIndex);
        visibility->SetDomeLightCameraVisibility(false);
        pass.sceneIndex = visibility;
        index->InsertSceneIndex(pass.sceneIndex, SdfPath::AbsoluteRootPath());
    }
    return pass;
}

void setLayerView(hvt::FramePass& pass, const GfFrustum& frustum, QSize size) {
    setView(pass, frustum, size.width(), size.height());
    pass.params().backgroundColor = GfVec4f(0.0f);
}

struct LayerTimes {
    double first = 0.0;
    double longest = 0.0;  // of the renders after the first
    double total = 0.0;
    int frames = 0;
    bool converged = false;
};

// Renders a layer into its framebuffer, cleared to transparent and far, until it has converged,
// or for `maxSeconds` after its first render, which may start the renderer up: whether a pixel is
// covered is known long before.
LayerTimes renderLayer(Target& target, hvt::FramePass& pass, double maxSeconds) {
    presentTo(pass, target);
    LayerTimes times;
    auto start = std::chrono::steady_clock::now();
    while (times.frames < 2 || msSince(start) < maxSeconds * 1000.0) {
        target.fbo()->bind();
        auto* gl = QOpenGLContext::currentContext()->functions();
        gl->glViewport(0, 0, target.size().width(), target.size().height());
        gl->glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        gl->glClearDepthf(1.0f);
        gl->glClear(0x00004000 | 0x00000100);  // GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT
        const auto frame = std::chrono::steady_clock::now();
        pass.Render();
        const double ms = msSince(frame);
        (times.frames == 0 ? times.first : times.longest) = times.frames == 0 ? ms : std::max(times.longest, ms);
        if (++times.frames == 1) start = std::chrono::steady_clock::now();
        times.converged = times.frames >= 2 && enabledTasksConverged(pass);
        if (times.converged) break;
        // As a viewport's next update: a renderer with threads of its own gets the time between.
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    QOpenGLContext::currentContext()->functions()->glFinish();
    times.total = msSince(start);
    QOpenGLFramebufferObject::bindDefault();
    return times;
}

// The renderer's own depth buffer at the middle, on the cube, and in a corner: OpenUSD's Metal
// present makes a depth of exactly 0 the far plane, which hides a renderer that writes 0.
std::string rawDepths(hvt::FramePass& pass) {
    HdRenderBuffer* const buffer = pass.GetRenderBuffer(HdAovTokens->depth);
    if (!buffer) return "none";
    if (HdGetComponentFormat(buffer->GetFormat()) != HdFormatFloat32) return "not float";
    buffer->Resolve();
    const auto* values = static_cast<const float*>(buffer->Map());
    if (!values) return "can't be read";
    const size_t width = buffer->GetWidth(), height = buffer->GetHeight(), step = HdGetComponentCount(buffer->GetFormat());
    char text[80];
    std::snprintf(text, sizeof text, "%.6f on the cube, %.6f in a corner",
                  static_cast<double>(values[(height / 2 * width + width / 2) * step]), static_cast<double>(values[(4 * width + 4) * step]));
    buffer->Unmap();
    return text;
}

// What the layer has where Storm draws nothing, and where it draws the cube and the sphere.
struct LayerFacts {
    int backgroundAlphaMin = 255, backgroundAlphaMax = 0;
    int backgroundColorMax = 0;
    int geometryAlphaMin = 255;
    float backgroundDepthMin = 1.0f;
    double depthErrorMedian = 0.0, depthErrorMax = 0.0;  // in the scene's units, 9 away
};

LayerFacts factsOf(const Pixels& layer, const Pixels& reference) {
    LayerFacts facts;
    std::vector<double> errors;
    for (int y = 0; y < layer.height; ++y) {
        for (int x = 0; x < layer.width; ++x) {
            const size_t i = static_cast<size_t>(y) * static_cast<size_t>(layer.width) + static_cast<size_t>(x);
            const unsigned char* p = &layer.rgba[i * 4];
            if (allAround(reference, x, y, true)) {
                facts.backgroundAlphaMin = std::min<int>(facts.backgroundAlphaMin, p[3]);
                facts.backgroundAlphaMax = std::max<int>(facts.backgroundAlphaMax, p[3]);
                facts.backgroundColorMax = std::max({facts.backgroundColorMax, int(p[0]), int(p[1]), int(p[2])});
                facts.backgroundDepthMin = std::min(facts.backgroundDepthMin, layer.depth[i]);
            } else if (allAround(reference, x, y, false)) {
                facts.geometryAlphaMin = std::min<int>(facts.geometryAlphaMin, p[3]);
                errors.push_back(std::abs(eyeDepth(layer.depth[i]) - eyeDepth(reference.depth[i])));
            }
        }
    }
    if (!errors.empty()) {
        std::sort(errors.begin(), errors.end());
        facts.depthErrorMedian = errors[errors.size() / 2];
        facts.depthErrorMax = errors.back();
    }
    return facts;
}

// The base under the layers: a green slab that fills most of the picture.
UsdStageRefPtr makeBaseStage() {
    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    UsdGeomSetStageUpAxis(stage, UsdGeomTokens->y);
    UsdGeomCube slab = UsdGeomCube::Define(stage, SdfPath("/World/Slab"));
    slab.CreateSizeAttr(VtValue(7.0));
    slab.CreateDisplayColorAttr(VtValue(VtVec3fArray{GfVec3f(0.2f, 0.6f, 0.3f)}));
    UsdGeomXformCommonAPI(slab).SetTranslate(GfVec3d(0.0, 0.0, -6.0));
    return stage;
}

void runLayers(HdDriver& driver, const std::string& renderer, const QDir& out) {
    std::printf("Layers: %s over Storm\n", renderer.c_str());
    const int errorsBefore = g_errors.count();
    HfPluginDesc description;
    if (!HdRendererPluginRegistry::GetInstance().GetPluginDesc(TfToken(renderer), &description)) {
        std::printf("SKIP  no plugin %s\n", renderer.c_str());
        return;
    }
    const std::string name = description.displayName;
    const QString map = out.absoluteFilePath(QString("9_dome_%1.hdr").arg(QString::fromStdString(renderer)));
    if (!QFile::exists(map)) QFile::copy(HVT_SPIKE_DOME, map);
    g_domeMap = map.toStdString();
    const QSize size(kWidth, kHeight);
    const GfFrustum frustum = makeFrustum();
    LayerBlend blend;

    Target baseTarget;
    Pass base = makePass("HdStormRendererPlugin", &driver, makeBaseStage(), "/basePass");
    setView(*base.framePass, frustum);
    renderImage(baseTarget, *base.framePass);
    const Pixels basePixels = readPixels(baseTarget);

    int number = 0;
    std::vector<LayerLight> lights = {LayerLight::None, LayerLight::Distant, LayerLight::Dome, LayerLight::HiddenDome};
    if (renderer == "HdArnoldRendererPlugin") lights.push_back(LayerLight::ArnoldHiddenDome);
    for (const LayerLight light : lights) {
        ++number;
        const UsdStageRefPtr stage = makeLayerStage(light);
        Target referenceTarget;
        Pass reference = makePass("HdStormRendererPlugin", &driver, makeStage(), "/referencePass");
        setLayerView(*reference.framePass, frustum, size);
        renderLayer(referenceTarget, *reference.framePass, 5.0);
        const Pixels referencePixels = readPixels(referenceTarget);

        Pass layer = makeLayerPass(renderer, driver, stage, light == LayerLight::HiddenDome, "/layerPass");
        if (!layer.framePass) {
            check(false, name + ": a frame pass is made");
            return;
        }
        setLayerView(*layer.framePass, frustum, size);
        Target layerTarget;
        const LayerTimes times = renderLayer(layerTarget, *layer.framePass, 4.0);
        const Pixels pixels = readPixels(layerTarget);
        const LayerFacts facts = factsOf(pixels, referencePixels);
        std::printf(
            "FACT  %s, %s: background alpha %d-%d, color up to %d, depth from %.6f; geometry alpha from %d, depth off by "
            "%.4f (median), %.4f (most)\n",
            name.c_str(), lightName(light), facts.backgroundAlphaMin, facts.backgroundAlphaMax, facts.backgroundColorMax,
            facts.backgroundDepthMin, facts.geometryAlphaMin, facts.depthErrorMedian, facts.depthErrorMax);
        std::printf("      its own depth buffer: %s (%.6f expected on the cube)\n", rawDepths(*layer.framePass).c_str(),
                    static_cast<double>(referencePixels.depth[static_cast<size_t>(kHeight / 2 * kWidth + kWidth / 2)]));
        std::printf("      render(): %.0f ms the first, %.0f ms the longest after; %d in %.1f s, %s\n", times.first, times.longest,
                    times.frames, times.total / 1000.0, times.converged ? "converged" : "not converged");

        // Over the base: its own picture wherever the layer has nothing.
        renderImage(baseTarget, *base.framePass);
        baseTarget.fbo()->bind();
        blend.over(layerTarget);
        QOpenGLFramebufferObject::bindDefault();
        const Pixels blended = readPixels(baseTarget);
        size_t under = 0, changed = 0;
        for (int y = 0; y < blended.height; ++y) {
            for (int x = 0; x < blended.width; ++x) {
                if (!allAround(referencePixels, x, y, true)) continue;
                const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(blended.width) + static_cast<size_t>(x)) * 4;
                ++under;
                if (!std::equal(&blended.rgba[i], &blended.rgba[i] + 4, &basePixels.rgba[i])) ++changed;
            }
        }
        const std::string result = name + ", " + lightName(light) + ": the base shows unchanged around the geometry (" +
                                   std::to_string(changed) + " of " + std::to_string(under) + " pixels changed)";
        // A dome light the camera sees is meant to cover the base.
        if (light == LayerLight::Dome) {
            std::printf("      %s\n", result.c_str());
        } else {
            check(changed == 0, result);
        }
        baseTarget.color().save(out.filePath(QString("9_%1_%2.png").arg(QString::fromStdString(renderer)).arg(number)));
        release(layer);
        release(reference);
    }

    // The two side by side as a viewport has them: resized, the base gone and made anew under a
    // living layer, then the layer gone first.
    const QSize small(400, 300);
    const GfFrustum smallFrustum = makeFrustum(4.0 / 3.0);
    Pass layer = makeLayerPass(renderer, driver, makeLayerStage(LayerLight::None), false, "/layerPass");
    setLayerView(*layer.framePass, frustum, size);
    Target layerTarget;
    renderLayer(layerTarget, *layer.framePass, 2.0);
    const auto coverage = [](const Pixels& pixels) {
        size_t covered = 0;
        for (size_t i = 3; i < pixels.rgba.size(); i += 4) covered += pixels.rgba[i] > 127;
        return static_cast<double>(covered) / static_cast<double>(pixels.rgba.size() / 4);
    };
    Target smallTarget(small);
    setLayerView(*layer.framePass, smallFrustum, small);
    renderLayer(smallTarget, *layer.framePass, 3.0);
    smallTarget.color().save(out.filePath(QString("9_%1_resized.png").arg(QString::fromStdString(renderer))));
    const double resized = coverage(readPixels(smallTarget));
    release(base);
    renderLayer(smallTarget, *layer.framePass, 3.0);
    const double alone = coverage(readPixels(smallTarget));
    std::printf("      covered: %.3f after a resize, %.3f after the base has gone\n", resized, alone);
    check(resized > 0.03 && std::abs(resized - alone) < 0.01, name + ": draws after a resize, and after the base has gone");
    base = makePass("HdStormRendererPlugin", &driver, makeBaseStage(), "/basePass");
    setView(*base.framePass, frustum);
    release(layer);
    renderImage(baseTarget, *base.framePass);
    check(readPixels(baseTarget).rgba == basePixels.rgba, name + ": a base made anew draws the same with the layer gone");
    release(base);
    checkNoErrors("Layers", errorsBefore);
}

// Plugins that need a library loaded before them, as usdcc loads Arnold's core
// (arnold_runtime.cpp).
void registerLayerPlugins() {
#ifndef _WIN32
    if (const char* library = std::getenv("HVT_SPIKE_PRELOAD")) {
        if (!dlopen(library, RTLD_NOW | RTLD_GLOBAL)) std::printf("      %s\n", dlerror());
    }
#endif
    if (const char* plugins = std::getenv("HVT_SPIKE_PLUGINS")) PlugRegistry::GetInstance().RegisterPlugins(std::string(plugins));
}

}  // namespace

int main(int argc, char** argv) {
    QSurfaceFormat format;
#ifdef __APPLE__
    format.setVersion(4, 1);
    format.setProfile(QSurfaceFormat::CoreProfile);
#else
    format.setVersion(4, 5);
    format.setProfile(QSurfaceFormat::CompatibilityProfile);
    // As the app (startup.cpp): without it Qt asks for a forward-compatible context, which
    // Mesa answers with a Core profile, and Storm draws nothing (docs/LINUX_WSL.md).
    format.setOption(QSurfaceFormat::DeprecatedFunctions);
#endif
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    QSurfaceFormat::setDefaultFormat(format);
    QGuiApplication app(argc, argv);
    // Before any task asks: the tasks keep the paths they first get.
    hvt::SetResourceDirectory(HVT_SPIKE_RESOURCES);
    const QDir out(argc > 1 ? QString::fromLocal8Bit(argv[1]) : QDir::currentPath());
    const std::string sections = argc > 2 ? argv[2] : "basic,window,multi,shared,large,layers";
    const auto want = [&](const char* name) { return sections.find(name) != std::string::npos; };
    const int largeSide = argc > 3 ? std::max(1, std::atoi(argv[3])) : 40;
    TfDiagnosticMgr::GetInstance().AddDelegate(&g_errors);
    registerLayerPlugins();

    QOpenGLContext context;
    QOffscreenSurface surface;
    surface.create();
    if (!context.create() || !context.makeCurrent(&surface)) {
        std::printf("FAIL  no OpenGL context\n");
        return 2;
    }
    const QSurfaceFormat::OpenGLContextProfile profile = context.format().profile();
    std::printf("OpenGL %d.%d %s profile, %s; GL_VERSION %s\n", context.format().majorVersion(),
                context.format().minorVersion(),
                profile == QSurfaceFormat::CompatibilityProfile ? "compatibility"
                : profile == QSurfaceFormat::CoreProfile        ? "core"
                                                                : "no",
                reinterpret_cast<const char*>(context.functions()->glGetString(0x1F01 /* GL_RENDERER */)),
                reinterpret_cast<const char*>(context.functions()->glGetString(0x1F02 /* GL_VERSION */)));

    HgiUniquePtr hgi = Hgi::CreatePlatformDefaultHgi();
    if (!hgi || !hgi->IsBackendSupported()) {
        std::printf("FAIL  no Hgi\n");
        return 2;
    }
    std::printf("Hgi: %s\n", hgi->GetAPIName().GetText());
    HdDriver driver{HgiTokens->renderDriver, VtValue(hgi.get())};

    Target target;
    if (want("basic")) {
        const int errorsBefore = g_errors.count();
        runBasic(driver, target, out);
        checkNoErrors("Basic", errorsBefore);
    }
    if (want("window")) {
        runWindow(context, out);
        context.makeCurrent(&surface);
    }
    if (want("multi")) {
        runMulti(context, out);
        context.makeCurrent(&surface);
    }
    if (want("shared")) {
        runShared(context, out);
        context.makeCurrent(&surface);
    }
    if (want("large")) runLarge(driver, target, largeSide, out);
    if (want("layers")) runLayers(driver, argc > 4 ? argv[4] : "HdEmbreeRendererPlugin", out);
    std::printf("%s: %d check(s) failed\n", g_failures ? "FAILED" : "PASSED", g_failures);
    // The context stays current: the passes, render indices and Hgi declared after it are
    // destroyed on return and free their GL resources in it.
    return g_failures ? 1 : 0;
}
