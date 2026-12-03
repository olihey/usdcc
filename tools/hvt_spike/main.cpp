// Phase 0 of docs/HYDRA_VIEWPORT_TOOLBOX.md (issue #187), aimed at route B: HVT driving the
// viewport in place of UsdImagingGLEngine. Each check prints PASS or FAIL; images go to the
// output directory given as the first argument (default: the current one).
//
// 1. Storm through an HVT frame pass, presented into a Qt OpenGL framebuffer object made as
//    HydraViewportWindow makes its own (RGBA8, depth and stencil), with the GL context the
//    app asks for. On macOS Storm is Metal and the present is Metal to OpenGL.
//    Colour and depth must both arrive: the grid and the gizmos depth-test against it.
// 2. Picking through FramePass::Pick(): prim path and hit point at a pixel.
// 3. Another render delegate (Embree, standing in for Cycles or Arnold) presented the same way.
// 4. A Storm wireframe pass layered over the Embree pass's colour and depth.

#include <hvt/engine/framePass.h>
#include <hvt/engine/renderBufferManager.h>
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
#include <pxr/imaging/glf/simpleLight.h>
#include <pxr/imaging/glf/simpleMaterial.h>
#include <pxr/imaging/hd/driver.h>
#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/pickTask.h>
#include <pxr/imaging/hdx/task.h>
#include <pxr/imaging/hdx/tokens.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/cube.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/sphere.h>
#include <pxr/usd/usdGeom/xformCommonAPI.h>

#include <QDir>
#include <QGuiApplication>
#include <QImage>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions>
#include <QSurfaceFormat>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>

PXR_NAMESPACE_USING_DIRECTIVE

namespace {

constexpr int kWidth = 512;
constexpr int kHeight = 512;
constexpr double kNear = 1.0;
constexpr double kFar = 100.0;
const GfVec4f kBackground(0.2f, 0.2f, 0.25f, 1.0f);

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++g_failures;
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
GfFrustum makeFrustum() {
    GfFrustum frustum;
    frustum.SetPerspective(45.0, 1.0, kNear, kFar);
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

void setView(hvt::FramePass& pass, const GfFrustum& frustum) {
    hvt::FramePassParams& params = pass.params();
    params.renderBufferSize = GfVec2i(kWidth, kHeight);
    params.viewInfo.framing = hvt::ViewParams::GetDefaultFraming(kWidth, kHeight);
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

class Target {
public:
    Target() {
        QOpenGLFramebufferObjectFormat format;
        format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
        format.setInternalTextureFormat(0x8058 /* GL_RGBA8 */);
        m_fbo = std::make_unique<QOpenGLFramebufferObject>(QSize(kWidth, kHeight), format);
    }
    // As HydraViewportWindow does before Hydra composites: Storm's present blends over our
    // colour and depth-tests against our depth.
    void bindAndClear() {
        m_fbo->bind();
        auto* gl = QOpenGLContext::currentContext()->functions();
        gl->glViewport(0, 0, kWidth, kHeight);
        gl->glClearColor(kBackground[0], kBackground[1], kBackground[2], 1.0f);
        gl->glClearDepthf(1.0f);
        gl->glClear(0x00004000 | 0x00000100);  // GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT
    }
    uint32_t handle() const { return m_fbo->handle(); }
    QImage color() { return m_fbo->toImage(); }
    float depth(int x, int y) {
        float value = -1.0f;
        m_fbo->bind();
        QOpenGLContext::currentContext()->functions()->glReadPixels(x, kHeight - 1 - y, 1, 1, 0x1902 /* GL_DEPTH_COMPONENT */,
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

// The background as the present leaves it: sRGB-encoded by Storm's colour correction or not,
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
// pass's colorizeSelectionTask is never enabled (HVT colours the selection that way for other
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

    UsdStageRefPtr stage = makeStage();
    const GfFrustum frustum = makeFrustum();
    const GfVec2i centre(kWidth / 2, kHeight / 2);
    const GfVec2i sphereCentre = pixelOf(frustum, GfVec3d(2.5, 0.0, 0.0));
    Target target;

    // 1. Storm, presented into our framebuffer.
    Pass storm = makePass("HdStormRendererPlugin", &driver, stage, "/stormPass");
    check(storm.framePass != nullptr, "Storm: a frame pass is made");
    if (!storm.framePass) return 1;
    setView(*storm.framePass, frustum);
    presentTo(*storm.framePass, target);
    const auto stormStart = std::chrono::steady_clock::now();
    const int stormFrames = renderInto(target, true, 5.0, [&] { storm.framePass->Render(); },
                                       [&] { return enabledTasksConverged(*storm.framePass); });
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
            const int frames = renderInto(target, true, 30.0, [&] { embree.framePass->Render(); },
                                          [&] { return embree.framePass->IsConverged(); });
            std::printf("      Embree: %d frames, %.1f ms, converged: %s\n", frames,
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
                        embree.framePass->IsConverged() ? "yes" : "no");
            printUnconverged("Embree", *embree.framePass);
            target.color().save(out.filePath("3_embree.png"));
            checkFrame("Embree", target, frustum, GfVec3d(0.0, 0.0, 1.0));
            const QImage embreeImage = target.color();

            // 4. Storm's wireframe over Embree's colour and depth, as overlays over Cycles would be.
            Pass wire = makePass("HdStormRendererPlugin", &driver, stage, "/wirePass");
            setView(*wire.framePass, frustum);
            hvt::FramePassParams& wireParams = wire.framePass->params();
            wireParams.collection = HdRprimCollection(HdTokens->geometry, HdReprSelector(HdReprTokens->wire));
            wireParams.clearBackgroundColor = false;
            wireParams.clearBackgroundDepth = false;  // draws over Embree's depth
            wireParams.colorspace = HdxColorCorrectionTokens->disabled;
            embree.framePass->params().enablePresentation = false;
            presentTo(*wire.framePass, target);
            renderInto(target, true, 30.0,
                       [&] {
                           embree.framePass->Render();
                           const hvt::RenderBufferBindings inputs =
                               embree.framePass->GetRenderBufferBindingsForNextPass({HdAovTokens->color, HdAovTokens->depth});
                           wire.framePass->Render(wire.framePass->GetRenderTasks(inputs));
                       },
                       [&] { return embree.framePass->IsConverged() && wire.framePass->IsConverged(); });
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

        // Ambient occlusion, before colour correction, as HVT's how-to 05 adds it.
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

    std::printf("%s: %d check(s) failed\n", g_failures ? "FAILED" : "PASSED", g_failures);
    // The context stays current: the passes, render indices and Hgi declared after it are
    // destroyed on return and free their GL resources in it.
    return g_failures ? 1 : 0;
}
