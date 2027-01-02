#pragma once

#include "usdcc/core/export.h"

#include "usdcc/core/signal.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/navigation.h"
#include "usdcc/usd/camera_framing.h"
#include "usdcc/usd/orbit_camera.h"
#include "usdcc/usd/primvar_colors.h"
#include "usdcc/usd/primvar_visualizers.h"
#include "usdcc/usd/renderer_settings.h"
#include "usdcc/usd/share/presence.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/viewport_hud.h"

#include <pxr/base/gf/camera.h>
#include <pxr/base/gf/frustum.h>
#include <pxr/base/gf/range3d.h>
#include <pxr/base/gf/ray.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/tf/token.h>
#include <pxr/imaging/hd/command.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>
#include <pxr/usd/usd/timeCode.h>

#include <QColor>
#include <QElapsedTimer>
#include <QPoint>
#include <QPointer>
#include <QImage>
#include <QRect>
#include <QString>
#include <QWindow>

#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

class QDragMoveEvent;
class QDropEvent;
class QMimeData;
class QOpenGLContext;
class QTimer;
class QOpenGLFramebufferObject;

// A plain `namespace PXR_NS { class UsdImagingGLRenderParams; }` here would declare
// a phantom, unrelated class: PXR_NS (aliased to `pxr`) merely re-exposes the
// real, internally-versioned namespace via a using-directive (see pxr/pxr.h)
// rather than being that namespace itself, so a forward declaration must open
// the real namespace with these macros instead — exactly how USD's own
// headers (e.g. usd/common.h) forward-declare classes.
PXR_NAMESPACE_OPEN_SCOPE
class GfVec4f;
class GlfSimpleLight;
class GlfSimpleMaterial;
class UsdImagingGLRenderParams;
PXR_NAMESPACE_CLOSE_SCOPE

namespace usdcc::usd {

namespace prim_clipboard {
enum class Command;
}  // namespace prim_clipboard

class SelectionOverlay;
class ViewportHydra;
class ViewportLayers;
struct MirrorLinesLayer;
enum class RendererHalt;
class ViewportOverlayRenderer;
class PhysicsOverlay;
class ViewportVisualizers;
class LightGizmos;
class CameraGizmos;
struct PrimGizmo;
struct GizmoView;

// How the viewport draws what's selected (docs/done/VIEWPORT_SELECTION.md).
enum class SelectionStyle {
    Solid,      // filled with the selection color
    Outline,    // a line around the selection's silhouette
    Wireframe,  // the selection's edges
};

// How the viewport shades the stage (docs/done/VIEWPORT_DISPLAY.md §3.1). Only Storm draws
// them; any other renderer is always Smooth Shaded.
enum class ShadingMode {
    SmoothShaded,       // DRAW_SHADED_SMOOTH
    FlatShaded,         // DRAW_SHADED_FLAT
    WireframeOnShaded,  // DRAW_WIREFRAME_ON_SURFACE
    Wireframe,          // DRAW_WIREFRAME
    HiddenLine,         // the edges in front only: a depth pass, then DRAW_WIREFRAME
};

// How finely subdivision surfaces are refined (params.complexity 1.0-1.3).
enum class Complexity {
    Low,
    Medium,
    High,
    VeryHigh
};

// How a layer's picture goes over what is under it (docs/in-progress/VIEWPORT_LAYERS.md §3).
enum class LayerBlend {
    Over,        // all of it
    DepthTested  // only where it's nearer, or as near
};
inline constexpr LayerBlend kLayerBlends[] = {LayerBlend::Over, LayerBlend::DepthTested};
// "over", "depthTested": for sessions and scripts. And "Over", "Depth Tested" to show.
USDCC_USD_UI_API const char* layerBlendName(LayerBlend blend);
USDCC_USD_UI_API std::optional<LayerBlend> layerBlendFromName(const QString& name);
USDCC_USD_UI_API QString layerBlendLabel(LayerBlend blend);

// A renderer drawn over the viewport's own (docs/in-progress/VIEWPORT_LAYERS.md §4): the same
// stage, time, camera, lights and view transform, in a delegate and a shading of its own. A
// dome light's map is never in its picture, which would cover what is under it.
struct ViewportLayer {
    std::string id;    // its own in the viewport
    std::string name;  // shown; the renderer's name if empty
    bool enabled = true;
    PXR_NS::TfToken renderer;        // the delegate's plugin id
    RendererSettingValues settings;  // only what differs from Settings > Renderers
    ShadingMode shading = ShadingMode::SmoothShaded;  // Storm only, as the viewport's
    PXR_NS::SdfPath renderPass;  // the RenderPass prim it's drawn as; empty: the full scene
    LayerBlend blend = LayerBlend::Over;
    double opacity = 1.0;  // 0-1
    std::optional<int> renderScale;  // one of kRenderScales, of the viewport's resolution or size; none: the viewport's
    // A frame in which something moved is shown once this renderer has drawn it too, or after the
    // longest wait there is for it (ViewportLayers::kLongestWaitWhole). Without it, one that works
    // in the background shows its last picture until it has the next, over a base that has moved
    // on.
    bool waitForPicture = false;
    bool operator==(const ViewportLayer&) const = default;
};

// Which of the stage's lights or cameras are drawn as gizmos (docs/done/VIEWPORT_LIGHTS.md §5):
// none, only those that are selected (or under a selected prim), or all of them.
enum class GizmoDisplay {
    Off,
    Selected,
    On
};

// Renders a USD stage via Hydra directly into a native QWindow surface, with
// its own QOpenGLContext calling swapBuffers() itself — rather than
// QOpenGLWidget's approach of rendering into an offscreen FBO that Qt then
// composites into the widget backing store. See docs/PLAN.md milestone M3
// (§6 item 12): the QOpenGLWidget version produced corrupted pixel output
// (correct geometry/camera, wrong per-pixel color) sharing a GL context with
// Hydra's Storm/Embree render delegates that way; embedding via QWindow,
// wrapped into the widget tree with QWidget::createWindowContainer(), avoids
// that Qt-widget-compositor layer entirely, matching how usdview and other
// Hydra-in-Qt integrations typically embed the viewport.
//
// Also owns the M5 editing tools (Select/Move/Rotate/Scale — see
// docs/PLAN.md milestone M5): the active tool gets first refusal on left
// mouse events (to pick a prim or grab a gizmo handle), and only when it
// declines does the existing orbit-camera handling kick in, so gizmo
// interaction never fights with camera navigation.
class USDCC_USD_UI_API HydraViewportWindow : public QWindow {
    Q_OBJECT

public:
    explicit HydraViewportWindow(QWindow* parent = nullptr);
    ~HydraViewportWindow() override;

    void setStage(const PXR_NS::UsdStageRefPtr& stage);

    // The time the stage is drawn, picked and its gizmos placed at: its panel hands on
    // Stage::timeCode() (docs/done/ANIMATION.md §4.1). Default until then, as for a preview,
    // whose stage has no timeline. Draws a new frame when it changed.
    void setTime(PXR_NS::UsdTimeCode time);
    PXR_NS::UsdTimeCode time() const { return m_time; }
    // The time of the last frame drawn with a stage: what grabFrame() shows (a playblast
    // waits for it, docs/done/ANIMATION.md phase 5).
    PXR_NS::UsdTimeCode renderedTime() const { return m_renderedTime; }
    // Whether the last frame was the renderer's last word: a progressive one has more to do
    // until it's converged. Not while a change waits for its frame.
    bool isConverged() const { return !m_converging && !m_frameDue; }
    // The resolution gate (docs/done/VIEWPORT_CAMERA.md §4): the image's size, nothing for Fill
    // Viewport (or Render Settings on a stage without them); and where the gate is in the
    // window, in logical pixels: the whole window without a resolution.
    std::optional<Resolution> gateResolution() const;
    // `like` (its clipping, apertures' shape and the rest) set to see what the orbit camera
    // sees in the gate: what Copy View to Camera and Drive write.
    PXR_NS::GfCamera orbitViewAsCamera(const PXR_NS::GfCamera& like) const;
    // Drive or Locked: done with a drag now (for a drag that ends some other way).
    bool isDriving() const { return m_driving; }
    ViewRect gate() const;
    // The part of the window Hydra renders, in the window's pixels: the gate, on whole ones, or
    // all of it (Fill Viewport, or DisplayOptions::renderOutsideGate). Around it there is only
    // the background, and nothing to pick.
    PixelRect renderedPixels() const;

    // Whether firstFrameRendered() has already fired for the current stage.
    bool hasRenderedFirstFrame() const { return m_firstFrameRendered; }
    // The last frame drawn, at the window's size in pixels, or the picture's while
    // setRendersPicture() is on; null before the first. For a
    // session's preview where the screen can't be captured (docs/done/SESSIONS.md §6.2). A
    // change still waiting for its frame (setSelectedPaths(), setDisplayOptions(), a camera
    // move) is drawn first, so the picture is the viewport's as it is now.
    QImage grabFrame();
    // The same without what is around renderedPixels(): the gate alone where only that is
    // rendered; or the picture, while setRendersPicture() is on.
    QImage grabRendered();
    // For a playblast (docs/done/VIEWPORT_CAMERA.md §4): while on, and with a resolution, each
    // frame is the gate alone at exactly that size, the grid and the overlays included. The
    // window shows it scaled to where the gate is, and the mouse goes by the window as ever.
    void setRendersPicture(bool on);
    // How many frames the window has set out to draw while on screen: each one presented,
    // unless there's no GL (tests, offscreen) or the engine failed. A burst of changes before
    // the next frame (requestUpdate()) is one. For tests that count redraws.
    int framesStarted() const { return m_framesStarted; }
    // Something drawn changed: a frame at the next update (requestUpdate()), one for a whole
    // burst of changes. Until it's drawn, grabFrame() draws it first and isConverged() is
    // false. What the viewport's own setters call; its panel calls it for the stage's edits.
    void scheduleFrame();

    // Valid once the GL context has initialized; rendererPluginsChanged()
    // fires at that point.
    std::vector<PXR_NS::TfToken> rendererPlugins() const;
    QString rendererDisplayName(const PXR_NS::TfToken& pluginId) const;
    PXR_NS::TfToken currentRendererPlugin() const;
    // Before the first frame, the renderer it starts with.
    void setRendererPlugin(const PXR_NS::TfToken& pluginId);
    // The renderer it starts with when setRendererPlugin() named none: Storm unless set.
    // Unlike setRendererPlugin(), currentRendererPlugin() doesn't say it before the first
    // frame. One that can't run gives Storm.
    void setDefaultRendererPlugin(const PXR_NS::TfToken& pluginId);

    // The layers drawn over the renderer's picture, the first at the bottom. None at first. Not
    // drawn in preview mode, nor over an AOV other than color, which shows the renderer's data.
    // One that can't be drawn is switched off, with a notification.
    void setLayers(const std::vector<ViewportLayer>& layers);
    const std::vector<ViewportLayer>& layers() const { return m_layers; }
    // Null for an id none of them has.
    const ViewportLayer* layer(const std::string& id) const;
    // Adds one on top and returns its id. A Storm layer starts in Hidden Line: its surfaces
    // would hide what is under them, which its edges don't.
    std::string addLayer(const PXR_NS::TfToken& renderer, const std::string& name = {}, LayerBlend blend = LayerBlend::Over);
    // These are false for an id none of them has.
    bool editLayer(const std::string& id, const std::function<void(ViewportLayer&)>& change);
    bool removeLayer(const std::string& id);
    // To place `index` from the bottom, or the nearest there is.
    bool moveLayer(const std::string& id, int index);
    // With another renderer, which has none of the old one's settings.
    bool setLayerRenderer(const std::string& id, const PXR_NS::TfToken& renderer);
    // Its name, or the renderer's: its id where it isn't installed.
    QString layerTitle(const ViewportLayer& layer) const;
    // Whether the viewport's own renderer, under the layers, is drawn. Without its picture they lie
    // over the background, and it doesn't work meanwhile. Always true without layers, so that
    // taking the last one away never leaves an empty viewport. An AOV other than color is shown
    // whatever this is.
    bool isBaseShown() const { return m_baseShown; }
    void setBaseShown(bool shown);
    // Settings > Renderers has other values: the layers' renderers take them.
    void layerSettingsChanged();

    // The AOVs the renderer has (renderer_settings.h), color first; none before the first
    // frame unless setRendererPlugin() named a renderer.
    std::vector<PXR_NS::TfToken> rendererAovs() const;
    // The one the viewport shows: the display options', or color if the renderer doesn't have it.
    PXR_NS::TfToken shownAov() const;

    // The render delegate's own settings (renderer_settings.h), for `pluginId`'s
    // delegate: handed to the engine while it's that renderer, and again whenever it
    // gets a new delegate of it (a new engine, a switch back), which starts from its
    // defaults. Only values that differ from the delegate's are set, so a progressive
    // renderer restarts only for a real change.
    void setRendererSettings(const PXR_NS::TfToken& pluginId, const RendererSettingValues& values);
    const RendererSettingValues& rendererSettings() const { return m_rendererSettings; }
    // The current delegate's commands ("Reload Shaders", ...), or with the id of one of the
    // layers() its delegate's; none before the first frame, nor for a layer that is off.
    PXR_NS::HdCommandDescriptors rendererCommands(const std::string& layer = {}) const;
    // Runs one, with the delegate's defaults for the arguments `args` leaves out. False if the
    // delegate doesn't have it or it failed.
    bool runRendererCommand(const PXR_NS::TfToken& name, const PXR_NS::HdCommandArgs& args = {}, const std::string& layer = {});

    // The orbit/pan/zoom camera's state. Exposed so a caller duplicating a
    // ViewportViewPanel (see ViewPanel::duplicate()) can make the copy start
    // out looking at the same thing as the original, rather than resetting
    // to the default view.
    struct CameraState {
        PXR_NS::GfVec3d target{0.0, 0.0, 0.0};
        double distance = kDefaultOrbitDistance;
        double yaw = kDefaultOrbitYaw;
        double pitch = kDefaultOrbitPitch;  // above the ground, looking down
        // Orthographic: the view's height in scene units, instead of the distance
        // (docs/done/WORKSPACES.md §3.5.3).
        bool orthographic = false;
        double orthoSize = kDefaultOrbitDistance;
        // The named view it was put on (Top, Front, ...); Persp once orbited.
        CameraView view = CameraView::Persp;
        // Turned about the way it looks, in degrees (orbitCameraAxes()): what a stage
        // camera it left had (docs/done/VIEWPORT_CAMERA.md §2.3).
        double roll = 0.0;
    };
    CameraState cameraState() const;
    // Also looks through the orbit camera, if it looked through a stage camera.
    void setCameraState(const CameraState& state);

    // Looking through one of the stage's UsdGeomCamera prims instead of the orbit camera
    // (docs/done/VIEWPORT_CAMERA.md §3), as it is at the viewport's time. An empty path looks
    // through the orbit camera again, where it was: its state is kept meanwhile. False,
    // changing nothing, for a path that isn't a camera of the stage.
    bool setStageCamera(const PXR_NS::SdfPath& path);
    const PXR_NS::SdfPath& stageCamera() const { return m_stageCamera; }
    bool isLookingThroughStageCamera() const { return !m_stageCamera.IsEmpty(); }
    // The stage camera's lens and world transform now; nothing while looking through the
    // orbit camera, or once the camera is gone.
    std::optional<PXR_NS::GfCamera> stageCameraNow() const;
    // Its shutter now, and its movement while that is open (stageCameraShutter()).
    std::optional<CameraShutter> stageCameraShutterNow() const;
    // Detach (§2.1): leaves the stage camera for the orbit camera, which starts exactly
    // where it is, seeing the same. A drag, the wheel, Fit to View and the axis triad do
    // this first. The stage camera isn't touched.
    void detachFromStageCamera();
    // Whether the view is a stage camera's that's Locked (§2), which is to stay.
    bool isCameraLocked() const;
    // The same, and says so (navigationRefused()) when it is.
    bool refusedByLock();
    // The stage camera the orbit camera last left by Detach or to follow a peer, until another
    // view is put on (a named view, a camera, a reset): Back to Camera's. Empty otherwise.
    const PXR_NS::SdfPath& detachedFrom() const { return m_detachedFrom; }
    // For a view that is put back as it was, after setCameraState(), which forgets it. Nothing
    // while looking through a stage camera.
    void setDetachedFrom(const PXR_NS::SdfPath& camera);
    // Something of the camera looked through, or of its parents, changed: draws again
    // and says cameraChanged(); if the camera is gone, the orbit camera goes on from where
    // it was and stageCameraLost() says so. Its panel calls this on the stage's notices.
    void stageCameraEdited();

    // Looks from a named view (docs/done/WORKSPACES.md §3.5.2), keeping the target, on the
    // stage's up axis. `orthographic` unset: orthographic for the axis views,
    // perspective for Persp. Persp takes the default yaw and pitch.
    void setView(CameraView view, std::optional<bool> orthographic = std::nullopt);
    CameraView view() const { return m_view; }
    bool isOrthographic() const { return m_orthographic; }
    // Switches the projection, keeping the view, its angles and what's seen at the target.
    // Through a Locked stage camera, it does nothing (refusedByLock()).
    void setOrthographic(bool orthographic);
    // Whether the stage shown is Z-up (else Y-up). The camera orbits about that axis, so
    // the stage stands upright and its ground lies flat (orbitCameraAxes()).
    bool stageIsZUp() const;
    // The stage was edited, perhaps its up axis: if so the camera turns with it, and
    // cameraChanged() says so. Its panel calls this on the stage's change notices.
    void stageUpAxisMayHaveChanged();

    // Fit to View: moves the camera, keeping the way it looks, so that `box` (world
    // space) fills the view. See frameOrbitCamera().
    void frameBox(const PXR_NS::GfRange3d& box);

    // Navigating from elsewhere (a broadcast's watcher, docs/done/VIEWPORT_BROADCAST.md §6) as
    // the mouse does it, so a Z-up stage, an upside-down orbit and an orthographic view
    // behave the same. Distances are in this window's pixels; `steps` are wheel notches,
    // positive towards the scene. A stage camera is left for the orbit camera first, as a
    // drag does; an orthographic axis view doesn't orbit. Each says cameraChanged(). Through a
    // Locked stage camera they do nothing, without navigationRefused(): a watcher's drag is
    // many moves a second.
    void orbitBy(double dx, double dy);
    void panBy(double dx, double dy);
    void zoomBy(double steps);
    // A mouse button is down on the window for the camera or a tool: the host's own hand,
    // which a watcher's moves wait for (§2.1, "the host always wins").
    bool isMouseNavigating() const { return m_dragging || m_navigation.dragging() != usdcc::ui::NavigationAction::None; }

    // The camera this viewport renders with, as a frustum: position and
    // orientation (ComputeViewInverse() is the camera-to-world matrix), the
    // vertical field of view, the window's aspect ratio and the clipping range.
    // What an external renderer needs to frame the same view (usdcc.app's
    // active_viewport_camera(), docs/done/VRAY_RENDER.md).
    PXR_NS::GfFrustum frustum() const { return currentFrustum(); }
    // The vertical field of view a viewport starts with, in degrees.
    static double verticalFieldOfView();
    // The one frustum() uses: verticalFieldOfView() unless set, as the Material Editor's
    // preview does to look through a shape's camera. Clamped to (0, 180).
    double fieldOfView() const { return m_fovY; }
    void setFieldOfView(double degrees);

    // What the viewport draws besides the stage: the ground grid and the background
    // color (docs/done/VIEWPORT_GRID.md), and how the selection looks
    // (docs/done/VIEWPORT_SELECTION.md). ViewportViewPanel sets them from the Settings defaults and
    // the panel's own overrides; this window just draws what it's given.
    struct DisplayOptions {
        bool showGrid = true;
        double gridSize = 20.0;  // the grid's width, in scene units, centred on the origin
        double gridStep = 1.0;   // between neighbouring lines
        // The dark theme's panel surface, #1c1c1e (see ui/resources/theme/app.qss): the
        // design's viewports sit on the same color as the panels around them.
        QColor background = QColor(0x1c, 0x1c, 0x1e);
        // How the selection is drawn (docs/done/VIEWPORT_SELECTION.md): the style, its color
        // (opaque), and the width of the line styles' lines, in UI pixels (1-8).
        SelectionStyle selectionStyle = SelectionStyle::Outline;
        QColor selectionColor = QColor(0xff, 0xa6, 0x00);
        int selectionWidth = 2;
        // Outline drawn by HVT's OutlineManager inside the frame, not by SelectionOverlay
        // (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6, phase 3): Storm only, the Outline style
        // only.
        bool hvtOutline = false;
        // With HVT's outline only (phase 4): the lead, the last of two or more selected prims,
        // in a color of its own (opaque; by default the selection color halfway to white),
        // and the prim under the resting cursor outlined (hover, off by default).
        QColor leadColor = QColor(0xff, 0xd3, 0x80);
        bool hoverHighlight = false;
        // How Hydra draws the stage (docs/done/VIEWPORT_DISPLAY.md): shading, refinement, which
        // purposes show, the stage's materials, culling, and the dome light's map behind.
        ShadingMode shading = ShadingMode::SmoothShaded;
        // The AOV shown, by name (docs/done/VIEWPORT_DISPLAY.md §8): "color", or "depth", "normal"
        // and the like. One the renderer doesn't have shows color (shownAov()).
        std::string aov = "color";
        Complexity complexity = Complexity::Low;
        bool showGuides = false;
        bool showProxy = true;
        bool showRender = false;
        bool sceneMaterials = true;
        bool cullBackfaces = false;
        bool domeLightTextures = true;
        // Effects on Hydra's frame (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6, phase 2):
        // ambient occlusion darkens where surfaces meet, in the shaded modes; FXAA smooths edges.
        bool ambientOcclusion = false;
        bool fxaa = false;
        // The OCIO view the stage is shown with (docs/done/COLOR_MANAGEMENT.md §3.3): "" for
        // Settings > Color Management's, else one of the display's views, or "Raw".
        std::string colorView;
        // The lights: the stage's own, a light at the camera, and Hydra's default dome.
        // The default ones only in the shaded modes.
        bool sceneLights = true;
        bool cameraLight = true;
        bool domeLight = false;
        // The heads-up display (docs/done/VIEWPORT_HUD.md): on at all, and each of its parts.
        // Units, edit target, Paused and the empty-viewport hint come with `hud` itself.
        bool hud = true;
        bool hudCamera = true;       // top left: camera, renderer, shading
        bool hudAxes = true;         // top right: the axis triad
        bool hudStats = false;       // bottom left: stage and selection counts
        bool hudPerformance = true;  // bottom right: CPU time, GPU wait, fps, convergence
        bool hudToolReadout = true;  // what a gizmo drag is doing
        bool hudRollover = false;    // the prim under the cursor
        // Wireframes of the stage's physics colliders and joint frames (docs/done/PHYSICS.md §5.1).
        bool showColliders = false;
        // The stage's lights as wireframes built from their attributes, which a click can
        // hit (docs/done/VIEWPORT_LIGHTS.md), and its cameras the same way: a body and the
        // frustum each sees through (docs/done/VIEWPORT_CAMERA.md §11). All, the selected ones, or
        // none.
        GizmoDisplay lightGizmos = GizmoDisplay::On;
        GizmoDisplay cameraGizmos = GizmoDisplay::On;
        // The resolution gate (docs/done/VIEWPORT_CAMERA.md §4): "fill", "renderSettings" or
        // "<width>x<height>"; and how dark the mask outside it is (0-1).
        std::string resolution = "fill";
        double gateMaskOpacity = 0.7;
        // Whether Hydra renders the scene around the gate too. Off, it renders the gate alone,
        // which has fewer pixels.
        bool renderOutsideGate = false;
        // Whether a resolution larger than the gate on screen is rendered at the gate's own
        // pixels. Off, it's rendered as large as it is, and scaled down.
        bool capResolution = false;
        // Safe frames over the gate (§6): action and title safe as a percentage of it, a
        // centre cross, and an aspect guide's width over height (0: none).
        bool safeAction = false;
        double safeActionPercent = 93.0;
        bool safeTitle = false;
        double safeTitlePercent = 90.0;
        bool safeCenter = false;
        double safeAspect = 0.0;
        // Render scale (§5): Hydra renders at this percentage of the resolution, or of the device
        // pixels without one (100, 75, 50 or 25), and the grid, outline and gizmos are drawn at
        // full size.
        int renderScale = 100;
        // What a tumble, pan or dolly does through a stage camera (§2): "detach" leaves it for
        // the orbit camera, "drive" moves it (one undo step a drag), "locked" does nothing.
        std::string cameraNavigation = "detach";
        bool operator==(const DisplayOptions&) const = default;
    };
    // What a renderer that isn't Storm can draw of `shading`: Smooth Shaded only.
    static bool rendererDrawsShadingModes(const PXR_NS::TfToken& pluginId);
    DisplayOptions displayOptions() const { return m_display; }
    // Whether kShowAllGizmosShortcutKey's key is held down in a viewport now, this one or
    // another: every light and camera gizmo shows in every viewport, whatever
    // displayOptions() says (docs/done/VIEWPORT_LIGHTS.md §5).
    bool showsAllGizmos() const;
    // Redraws when anything changed.
    void setDisplayOptions(const DisplayOptions& options);

    // The editing tools this viewport draws gizmos for and sends mouse events
    // to. Normally one ToolSet is shared by every viewport and driven by the
    // main window's tool rail and options bar (see ViewportToolBars); the
    // viewport redraws whenever the set's active tool or options change. A
    // viewport that is never given one uses a private set.
    void setToolSet(std::shared_ptr<usdcc::tools::ToolSet> toolSet);

    // Called by ViewportViewPanel when StageManager's selection changes for
    // the stage this viewport is currently showing, so the gizmo tools and
    // the engine's highlight both stay in sync with the outliner/attributes
    // panels (see docs/PLAN.md milestone M4).
    void setSelectedPaths(std::vector<PXR_NS::SdfPath> paths);

    // The transform op the tools should act on for the selected prim (empty =
    // Auto); passed to them as ToolContext::targetOpName. See Stage::targetXformOp().
    void setTargetXformOp(const PXR_NS::TfToken& opName);

    // The Material Editor's preview (docs/done/MATERIAL_EDITOR.md §7.5): no tools, gizmos, grid
    // or highlight, the left button orbits, and only the stage's own lights, as it brings
    // them. Set before the first frame.
    void setPreviewMode(bool preview);
    bool isPreviewMode() const { return m_previewMode; }
    // Whether a preview orbits about its stage's up axis, as it does on a prim of the scene
    // (docs/done/MATERIAL_EDITOR.md §7.10), rather than Y, which its shapes are turned to.
    void setPreviewUsesStageUpAxis(bool uses);
    // Whether a dome light's map is drawn behind the scene, for renderers that can: the
    // display options' domeLightTextures.
    void setDomeLightVisible(bool visible);
    // The RenderPass prim the stage is drawn as, or empty for the full scene
    // (docs/in-progress/RENDER_PASSES.md §6). Another stage forgets it. One the stage doesn't have
    // (deleted, until undo brings it back) draws the full scene: shownRenderPass() is empty then.
    void setRenderPass(const PXR_NS::SdfPath& pass);
    const PXR_NS::SdfPath& renderPass() const { return m_renderPass; }
    PXR_NS::SdfPath shownRenderPass() const;
    // `pass` if it is one `stage` can be drawn as now, or empty.
    static PXR_NS::SdfPath renderPassIn(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfPath& pass);
    // Color By (docs/done/PRIMVAR_VIEWER.md §17): the geometry colored by a primvar, through a
    // scene index filter in this viewport's scene (one of its own then, not shared), every renderer
    // that draws displayColor alike. Its range and categories are the stage's
    // (primvarColorStats()), worked out again by refreshPrimvarColoring(), which the panel calls
    // after edits; the time changes them only for a primvar with time samples.
    void setPrimvarColoring(const PrimvarColoring& coloring);
    const PrimvarColoring& primvarColoring() const;
    const PrimvarColorStats& primvarColorStats() const;
    void refreshPrimvarColoring();
    // The engine has the coloring: for tests.
    bool isColoringGeometry() const;
    // Primvar visualizations (docs/done/PRIMVAR_VISUALIZERS.md): lines drawn after Hydra has
    // rendered, hidden behind the scene unless X-ray, for the selected prims or every prim. Built
    // on a worker when the stage, the time, the selection or the visualizations change;
    // refreshPrimvarVisualizations() is for edits, which the panel sees.
    void setPrimvarVisualizations(const PrimvarVisualizations& visualizations);
    const PrimvarVisualizations& primvarVisualizations() const;
    void refreshPrimvarVisualizations();
    const ViewportVisualizers& visualizers() const { return *m_visualizers; }
    // The overlays of ViewportOverlays it draws (docs/done/PRIMVAR_VIEWER.md §9.2): all but those
    // hidden, given `stage` for its per-stage state (the primvar elements). Redraws on a change.
    void setOverlayStage(const std::shared_ptr<const Stage>& stage);
    void setHiddenOverlays(std::set<std::string> ids);
    const std::set<std::string>& hiddenOverlays() const { return m_hiddenOverlays; }
    bool isDomeLightVisible() const { return m_display.domeLightTextures; }
    // Paused, nothing renders: the last frame stays, fitted to the window, until resumed,
    // which renders at once with whatever changed meanwhile.
    void setPaused(bool paused);
    bool isPaused() const { return m_paused; }
    // Whether anyone can see the viewport: exposed (not a dock tab behind another, not
    // closed) and its top-level window not minimized. Off screen, nothing renders, and
    // the renderer's own threads pause too (see updateRendererActivity()); back on
    // screen, it renders at once with whatever changed meanwhile.
    bool isOnScreen() const;

    // The heads-up display (docs/done/VIEWPORT_HUD.md), drawn over the frame while the display
    // options' `hud` is on. Not in grabFrame(): a session's preview shows the scene only.
    //
    // The counts it shows (displayOptions().hudStats): ViewportViewPanel counts them, as it
    // sees the stage's change notices. Nothing: still counting.
    struct HudCounts {
        std::optional<SceneCounts> stage;
        std::optional<SceneCounts> selection;
        bool operator==(const HudCounts&) const = default;
    };
    void setHudCounts(const HudCounts& counts);
    // The name of the setup in the stage that the viewport differs from (HudInput::changedSetup),
    // which its panel finds out; empty for none.
    void setHudChangedSetup(const QString& name);
    // What the HUD would show now, and where it put it last frame (empty before one).
    HudInput hudInput() const;
    const HudLayout& hudLayout() const { return m_hudLayout; }
    // Draws the last frame again with the HUD as it is now: for what changes only the HUD.
    void refreshHud();
    // Clicking an axis end of the triad: looks along that axis (keeping target and
    // distance), or for its centre, takes the default yaw and pitch. Through a Locked stage
    // camera, it does nothing (refusedByLock()).
    void snapToAxis(HudItem item);

    // A drag over the viewport (docs/done/FILE_DROP.md §3). The window says where it is in
    // the scene; what the dragged data means there is the handler's, which the panel sets.
    struct DropPlace {
        std::optional<PXR_NS::GfVec3d> hit;      // the surface under the cursor, in the world
        PXR_NS::SdfPath prim;                    // whose surface
        PXR_NS::GfRay ray;                       // through the cursor, for where there's none
        PXR_NS::GfVec3d right{1.0, 0.0, 0.0};    // the view's right axis, in the world
    };
    struct DropHint {
        QString note;                            // shown beside the cursor
        std::optional<PXR_NS::GfVec3d> point;    // marked in the scene
        bool refused = false;                    // the cursor says no, and a drop does nothing
    };
    struct DropHandler {
        // Whether the drag carries anything it takes.
        std::function<bool(const QMimeData* data)> takes;
        // What a drop at `place` would do, with these keys held.
        std::function<DropHint(const QMimeData* data, const DropPlace& place, Qt::KeyboardModifiers modifiers)> hint;
        // Does it. The data is gone once this returns.
        std::function<void(const QMimeData* data, const DropPlace& place, Qt::KeyboardModifiers modifiers)> drop;
    };
    void setDropHandler(DropHandler handler) { m_dropHandler = std::move(handler); }
    // Where `position` (logical pixels) is in the scene: a pick, so not for every event.
    DropPlace dropPlaceAt(const QPointF& position);

Q_SIGNALS:
    // Drive (docs/done/VIEWPORT_CAMERA.md §2.2): a drag through a stage camera began; the orbit
    // camera moved, so the stage camera is to be set to it (orbitViewAsCamera()); the drag
    // ended. The panel makes them one undo step.
    void driveStarted();
    void driveMoved();
    void driveFinished();
    // A drag through a stage camera did nothing (Locked), or Drive couldn't move the camera
    // and detached instead: why.
    void navigationRefused(const QString& why, bool locked);
    // A HUD label was clicked (Camera, Renderer, Shading, EditTarget): its menu belongs
    // under `globalPos`. StageSetupSave and StageSetupRevert have none: they are done at once.
    void hudMenuRequested(usdcc::usd::HudItem item, QPoint globalPos);

    void rendererPluginsChanged();
    // setRendererPlugin() switched it.
    void rendererChanged();
    // layers() is another list, by setLayers() or as one was switched off, or isBaseShown()
    // changed.
    void layersChanged();

    // Any mouse button pressed in the viewport. Its panel takes this as
    // focus: a native window's focus doesn't reach ADS's focus tracking.
    void pressed();

    // The right mouse button was released over the viewport: a context menu belongs at
    // `globalPos`. A native window gets no QContextMenuEvent its container would see.
    void contextMenuRequested(QPoint globalPos);

    // Delete was pressed with the viewport focused, and no drag going on: the selection
    // should go (docs/done/PRIM_DELETE.md). The native window gets the key, not its panel.
    void deleteRequested();
    // Likewise for the keys of Cut, Copy, Paste and Duplicate
    // (docs/in-progress/COPY_AND_FLATTEN.md §4).
    void clipboardRequested(usdcc::usd::prim_clipboard::Command command);

    // Emitted once per stage, after its first frame has been rendered. That
    // first Render() is when Hydra populates its scene from the stage, so it is
    // where a big stage's viewport actually stalls the UI.
    void firstFrameRendered();

    // A new frame was drawn and grabFrame() now returns it: after every frame that
    // reached the screen, a progressive renderer's passes included. Not for a frame the
    // engine failed to draw. For watching the picture without polling it, as a viewport
    // broadcast does (docs/done/VIEWPORT_BROADCAST.md §8).
    void frameRendered();

    // Emitted when a tool (currently just SelectTool) changes the selection
    // itself, so ViewportViewPanel can push it into StageManager and keep
    // every other panel showing this stage in sync.
    void selectionRequested(std::vector<PXR_NS::SdfPath> paths);

    // Bracket a tool drag that edits the stage (see ToolResult::startsEdit):
    // started on the press that grabbed a gizmo handle, finished on release (or
    // when the drag is cut short, e.g. by switching tools). ViewportViewPanel
    // turns the pair into one undo step. `description` is the tool's name.
    void toolEditStarted(const QString& description);
    void toolEditFinished();

    // The camera moved (orbit, pan, zoom, setCameraState()) or the window's
    // aspect ratio changed: frustum() is different now.
    void cameraChanged();
    // Which camera it looks through changed: setStageCamera(), Detach, or the stage
    // camera was lost; or detachedFrom() did.
    void stageCameraChanged();
    // The stage camera it looked through is gone (deleted, deactivated, no longer a
    // camera): the orbit camera took over where it was.
    void stageCameraLost(const PXR_NS::SdfPath& path);

protected:
    void exposeEvent(QExposeEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool event(QEvent* event) override;

    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    void ensureEngine();
    void configureEngine();
    // Hands the engine whether a dome light's map shows (DisplayOptions::domeLightTextures).
    void applyDomeLightVisibility();
    // Hands m_rendererSettings to the engine, if it's their renderer (setRendererSettings()).
    void applyRendererSettings();
    // Destroys the engine with the context current, so its GL objects are
    // freed cleanly, and remembers its renderer for ensureEngine().
    void releaseEngine();
    // A new engine for the same renderer, which fills itself from the stage again.
    void rebuildEngine();
    // On a stage change: the selection outline (a Hydra engine of its own) and the collider
    // lines were made from the last stage, and the outline's engine holds it.
    void forgetStageOverlays();
    // Asks the engine for the color AOV, which Hydra's color correction works on.
    void requestColorAov();
    // After a frame: whether the renderer's color AOV is 8-bit, so already display colors
    // that a view transform would apply to twice (docs/done/COLOR_MANAGEMENT.md §4). Checked
    // once per renderer; redraws when it changes the answer.
    void checkColorBuffer();
    // After the engine threw while drawing or picking: logs it and starts the engine afresh,
    // dropping whatever it had cached. OpenUSD's material cache can hand Storm a shader prim
    // that no longer exists, a C++ exception nothing in Hydra catches (see recoverFromEngineError()).
    void recoverFromEngineError(const char* during, const std::exception& error);
    // Paused: the last frame again, fitted to the window, on the background.
    void showLastFrame(int width, int height);
    // With a debug context (USDCC_GL_DEBUG=1, see main.cpp): logs each GL
    // error as the driver reports it, with the stack of the call.
    void startGlDebugLog();
    // Binds m_framebuffer, (re)made at `width` x `height` device pixels.
    void bindFramebuffer(int width, int height);
    // Draws the colors of `from` over `area` of the framebuffer `target`, scaled smoothly, also to
    // less than half the size.
    void blitColor(const QOpenGLFramebufferObject& from, unsigned int target, const QRect& area);
    // Shows m_framebuffer in the window, with the HUD over it. Returns how long the swap took, in
    // milliseconds: a GPU that is behind holds it until it has caught up.
    double present();
    // Draws a frame at once: only where one must exist before returning (grabFrame(), an
    // expose). Everything else asks with scheduleFrame().
    void renderNow();
    bool m_frameDue = false;     // scheduleFrame() asked, no frame drawn since
    bool m_rendering = false;    // inside renderNow()
    int m_framesStarted = 0;     // framesStarted()
    // What a frame works out more than once, or every frame though it rarely changes: the
    // gate, the frustum and the stage camera for one frame (FrameScope), the render
    // settings' resolution until the stage changes, the color view's params until a color
    // management setting does, the grid's lines. Defined in the .cpp.
    struct Caches;
    std::unique_ptr<Caches> m_caches;
    // While one is alive, gate(), currentFrustum() and stageCameraNow() work theirs out once
    // and keep it: for a frame, or a mouse event's tool context. Nothing they depend on may
    // change while it is.
    class FrameScope;
    // viewportRenderParams() for this viewport, with the color view's part from the cache.
    // The shading the frame is drawn with: the display options', where the renderer draws it
    // (effectiveShading()). An AOV other than color is of surfaces: the line modes draw it
    // Smooth Shaded.
    ShadingMode shownShading() const;
    PXR_NS::UsdImagingGLRenderParams renderParams(ShadingMode shading) const;
    // Bumped by every change to m_stage (UsdNotice::ObjectsChanged), and when it's replaced.
    std::uint64_t stageSerial() const;
    // Bumped when prims of m_stage are resynced (come, go, are composed anew), and when it's
    // replaced: what a selection covers may change then.
    std::uint64_t namespaceSerial() const;
    // A progressive renderer (Embree, a path tracer) keeps refining on its own threads
    // between frames: paused or off screen, this pauses it (or stops it, for one that
    // can't pause), and resumes it otherwise. Storm has nothing to pause.
    void updateRendererActivity();
    // The engine was replaced: its renderer starts out running.
    void forgetRendererHalt() { m_rendererHalt = {}; }
    // Follows the top-level window's minimizing (isOnScreen()); a minimized top level
    // doesn't take the exposure of its native child windows, this one included.
    void watchTopLevel();
    // After the camera changed: redraw and tell cameraChanged()'s listeners.
    void cameraMoved();
    // The orbit and the zoom both the mouse and orbitBy()/zoomBy() do.
    void orbitStep(double dx, double dy, bool reversed);
    void zoomStep(double steps);
    // The zoom towards what is at `position` (Settings > Navigation > Zoom to cursor).
    void zoomStepAt(double steps, const QPointF& position);
    // The mouse's navigation (docs/done/NAVIGATION.md): what a drag of `action` beginning at
    // `position` goes by, a step of it carried out, and a step that is no drag (the
    // wheel, a pinch, a trackpad's scroll) from startNavigation() to finishNavigation().
    // `drawnDepth` is drawnDepthAt(position), read before the stage camera was left.
    void beginNavigation(usdcc::ui::NavigationAction action, const QPointF& position,
                         const std::optional<double>& drawnDepth);
    void navigate(const usdcc::ui::NavigationStep& step);
    void navigateOnce(const usdcc::ui::NavigationStep& step);
    PXR_NS::GfVec3d cameraPosition() const;
    // The up axis the camera orbits about: the stage's. A preview's stays Y, as its
    // shapes are turned to (docs/done/MATERIAL_EDITOR.md §7.3), but on a prim of the scene.
    bool cameraZUp() const { return (!m_previewMode || m_previewUsesStageUpAxis) && stageIsZUp(); }
    // The frustum drawn with, once per FrameScope (computeFrustum() works it out).
    PXR_NS::GfFrustum currentFrustum() const;
    PXR_NS::GfFrustum computeFrustum() const;
    // Width over height of the window, in device pixels.
    double windowAspect() const;
    // setRendersPicture() is on, and there is a resolution to render at.
    bool m_rendersPicture = false;
    bool rendersPicture() const { return m_rendersPicture && !m_previewMode && gateResolution().has_value(); }
    // While a picture is drawn, the view is the picture: as a window of the resolution's size that
    // the gate fills, a pixel for each of its own. Everything that draws goes by viewSize(),
    // pixelSize() and uiPixelRatio(), so it needs no other case. Only within PictureScope.
    class PictureScope;
    bool m_drawsPicture = false;
    // The window's size in logical pixels, or the picture's.
    QSize viewSize() const;
    // Framebuffer pixels to a UI pixel at 100 %, for the widths of lines: the screen's, or what
    // gives a picture lines as wide for its size as on screen, at least a pixel.
    double uiPixelRatio() const;
    // The width of a line that is a device pixel wide on screen, whatever the UI's scale: that, or
    // as wide for a picture's size.
    float thinLine() const;
    // Whether the camera looked through is orthographic: the stage camera's, or the
    // orbit camera's.
    bool orthographicNow() const;
    // The orbit camera's axes, its roll included.
    OrbitCameraAxes orbitAxes(double distance) const;
    // The near and far planes in use: the stage camera's, from the distance, or for an
    // orthographic view, around its target.
    OrbitClipping clipping() const;
    // How far in front of `frustum`'s eye Detach puts the orbit target (§2.3): the stage
    // camera's focus distance, what's drawn at the centre (`useDrawn`: the frame on screen
    // is the camera's), the ground, the stage's bounds, or the default distance.
    double detachDistance(const PXR_NS::GfFrustum& frustum, const std::optional<PXR_NS::GfCamera>& camera, bool useDrawn);
    // Puts the orbit camera on `pose`, on Persp.
    void adoptPose(const OrbitPose& pose);
    // Looks through the orbit camera; forgets what it detached from. Says
    // stageCameraChanged() if either changed. No redraw.
    void forgetStageCamera();
    // How far the eye of an orthographic view is from its target.
    double orthographicDepth() const;
    // How far in front of the eye a pan starting at `position` holds the scene under the
    // cursor (panUnitsPerPixel()): what's drawn there, else the grid where it shows, else
    // as far as the target. Perspective only: orthographic, the depth makes no difference.
    // A pan goes by it through limitedPanDepth().
    double panDepthAt(const QPointF& position);
    // The depth of what the frame on screen has at `position`, from its depth buffer.
    // Nothing where it drew nothing, or while that frame isn't the camera's (paused).
    std::optional<double> drawnDepthAt(const QPointF& position);

    usdcc::tools::ToolContext buildToolContext();
    PXR_NS::GfVec2d ndcFromPixel(const QPointF& pixelPos) const;
    PXR_NS::SdfPath pickPrim(const PXR_NS::GfVec2d& ndcPos);
    // Whether a point of the window is in renderedPixels(): nothing outside can be picked.
    bool rendersAt(const PXR_NS::GfVec2d& ndcPos) const;
    // The window's size in device pixels, or the picture's.
    QSize pixelSize() const;
    // What Hydra draws under `ndcPos`, and where: geometry only, not a light's or a
    // camera's lines.
    struct SurfaceHit {
        PXR_NS::SdfPath prim;
        PXR_NS::GfVec3d point{0.0};
    };
    // `picked` is false when there was no pick to make, or Hydra failed in it.
    std::optional<SurfaceHit> pickSurface(const PXR_NS::GfVec2d& ndcPos, bool* picked = nullptr);
    // A drag from outside over the window, and its drop (setDropHandler()).
    void dragMoved(QDragMoveEvent* event);
    void dropped(QDropEvent* event);
    void clearDrop();
    void applyToolResult(const usdcc::tools::ToolResult& result);
    void finishToolEdit();
    // Gives the engine the selection (its prim_selection::highlightCover()).
    void updateEngineSelection();
    // The same, only if the stage's namespace changed since and with it the cover.
    void syncEngineSelection();
    // Outline and Wireframe (docs/done/VIEWPORT_SELECTION.md): the selection's lines over the
    // frame, from a second engine (SelectionOverlay). Nothing for Solid, which Hydra draws.
    void drawSelectionOverlay(const usdcc::tools::ToolContext& ctx, int width, int height);
    // The ground grid, depth-tested against what Hydra drew.
    void drawGrid(const PXR_NS::GfMatrix4d& viewMatrix, const PXR_NS::GfMatrix4d& projMatrix);
    void drawGizmo(const usdcc::tools::GizmoGeometry& geo, const PXR_NS::GfMatrix4d& viewMatrix,
                   const PXR_NS::GfMatrix4d& projMatrix);
    // Draws the overlay renderer's batch, blended: behind the stage's geometry when
    // `depthTested`, over everything otherwise. `lineWidth` in device pixels.
    void endOverlayBatch(const PXR_NS::GfMatrix4d& projMatrix, float lineWidth, bool depthTested);
    // The stage's lights (docs/done/VIEWPORT_LIGHTS.md) and cameras
    // (docs/done/VIEWPORT_CAMERA.md §11) as they'd be drawn through `viewMatrix` and `projMatrix`
    // now, and what they're seen with in `view`. Each kind only while it's on, and only the
    // selected ones of a kind set to Selected Only; not the camera looked through.
    std::vector<PrimGizmo> primGizmos(const PXR_NS::GfMatrix4d& viewMatrix, const PXR_NS::GfMatrix4d& projMatrix,
                                      GizmoView& view);
    // Hidden where the stage's geometry is in front, with a faint copy that shows through
    // it; the selected ones over everything, in the selection's color.
    void drawPrimGizmos(const PXR_NS::GfMatrix4d& viewMatrix, const PXR_NS::GfMatrix4d& projMatrix);
    // The primvar visualizations' latest lines.
    void drawVisualizations(const PXR_NS::GfMatrix4d& viewMatrix, const PXR_NS::GfMatrix4d& projMatrix);
    usdcc::tools::Tool* activeToolInstance() const;

    // The HUD (docs/done/VIEWPORT_HUD.md §4): laid out, painted into m_hudImage when the layout
    // changed, and drawn as one textured quad over the default framebuffer.
    bool hudActive() const { return m_display.hud && !m_previewMode; }
    // Where a tumble, pan, dolly or Fit to View starts (§2): false when it's to do nothing
    // (Locked). Through a stage camera in Drive, the orbit camera takes its pose and the
    // camera follows it (driveStarted(), driveMoved()); otherwise it detaches.
    bool startNavigation();
    // Ends a Drive (driveFinished()).
    void finishNavigation();
    bool m_driving = false;
    bool m_navigationBlocked = false;  // a drag Locked refused: its moves do nothing
    // The gate's mask or a safe frame is drawn (docs/done/VIEWPORT_CAMERA.md §4, §6): the HUD's
    // pass runs for them even with the HUD off.
    bool gateOverlaysActive() const;
    void drawHud(int width, int height);
    // After a frame, before it's presented: the CPU's time on it, for the performance line.
    void recordFrame(double milliseconds);
    void updateHover(const QPointF& position);
    void showRollover();
    // The hover outline: on while asked for and HVT draws the outline; picked once the cursor
    // rests, dropped when it leaves or a button goes down.
    bool hoverOutlineActive() const;
    void pickHover();
    void clearHover();

    QOpenGLContext* m_context = nullptr;
    // Hydra, through the Hydra Viewport Toolbox (viewport_hydra.h). Named for the
    // UsdImagingGLEngine it replaced.
    std::unique_ptr<ViewportHydra> m_engine;
    // Draws m_layers over the engine's picture; made and freed with the engine.
    std::unique_ptr<ViewportLayers> m_layerRenderers;
    std::vector<ViewportLayer> m_layers;
    // Whether the next frame has any of them.
    bool layersShown() const;
    bool m_baseShown = true;
    // Whether the next frame has the engine's picture.
    bool drawsBase() const;
    // Says how the frame's layers are drawn: onto `area` of m_framebuffer (from the bottom left),
    // which `projection` sees, rendered at `renderSize` with the frame's lights,
    // or at their own share of `fullSize`. Then drawLayers(),
    // after the engine has drawn, does it.
    // Draws and returns their lines in mirrors, which the engine takes.
    std::vector<MirrorLinesLayer> prepareLayers(const usdcc::tools::ToolContext& ctx,
                                                const std::vector<PXR_NS::GlfSimpleLight>& lights,
                                                const PXR_NS::GlfSimpleMaterial& material, const PXR_NS::GfVec4f& ambient,
                                                const PXR_NS::GfMatrix4d& projection, const QSize& fullSize,
                                                const QSize& renderSize, const QRect& area);
    void drawLayers();
    // Draws the grid, the gizmos and the HUD's image; made and freed with the engine.
    std::unique_ptr<ViewportOverlayRenderer> m_overlayRenderer;
    // While a line style is in use (drawSelectionOverlay()); freed with the engine.
    std::unique_ptr<SelectionOverlay> m_selectionOverlay;
    // This frame's outline is HVT's, drawn by the engine (DisplayOptions::hvtOutline): no overlay.
    bool m_outlineInFrame = false;
    std::unique_ptr<PhysicsOverlay> m_physicsOverlay;  // made when Show Colliders is first on
    std::unique_ptr<LightGizmos> m_lightGizmos;  // made when the lights are first drawn
    std::unique_ptr<CameraGizmos> m_cameraGizmos;  // and when the cameras are
    // kShowAllGizmosShortcutKey's key held down in this viewport (on) or let go of (off): one
    // hold for every viewport, redrawn; off does nothing unless this viewport holds it.
    void setShowAllGizmos(bool on);
    std::weak_ptr<const Stage> m_overlayStage;
    struct ColorBy;
    std::unique_ptr<ColorBy> m_colorBy;
    // Hands the coloring to the engine, for its scene's filter.
    void applyPrimvarColoring();
    std::optional<HudLegend> primvarLegend() const;
    // A row for each primvar visualization, on Color By's legend or one of its own.
    void addVisualizationLegend(std::optional<HudLegend>& legend) const;
    std::set<std::string> m_hiddenOverlays;
    ViewportVisualizers* m_visualizers = nullptr;  // a child
    // A shared stage's Follow (docs/done/SHARED_STAGE.md §8): the peer's view last taken.
    std::optional<usdcc::usd::share::PeerView> m_followed;
    void followPeer();
    PXR_NS::TfToken m_rendererPluginId;  // kept across releaseEngine()
    PXR_NS::TfToken m_defaultRendererPluginId;  // setDefaultRendererPlugin()'s
    PXR_NS::TfToken m_rendererSettingsPlugin;  // whose m_rendererSettings are
    RendererSettingValues m_rendererSettings;
    // What Storm and the gizmo draw into; copied to the window each frame.
    std::unique_ptr<QOpenGLFramebufferObject> m_framebuffer;
    // What Hydra renders into when that isn't as large as where it goes in m_framebuffer (a
    // resolution, a render scale), then scaled into it, and with layers, which are blended over
    // the copy.
    std::unique_ptr<QOpenGLFramebufferObject> m_scaledFramebuffer;
    // The framebuffer Hydra renders into this frame: m_framebuffer, or the scaled one.
    QOpenGLFramebufferObject* bindHydraFramebuffer(int width, int height);
    PXR_NS::UsdStageRefPtr m_stage;
    PXR_NS::UsdTimeCode m_time = PXR_NS::UsdTimeCode::Default();
    PXR_NS::UsdTimeCode m_renderedTime = PXR_NS::UsdTimeCode::Default();

    PXR_NS::GfVec3d m_target{0.0, 0.0, 0.0};
    double m_distance = kDefaultOrbitDistance;
    double m_yaw = kDefaultOrbitYaw;
    double m_pitch = kDefaultOrbitPitch;
    double m_fovY = verticalFieldOfView();
    bool m_orthographic = false;
    double m_orthoSize = kDefaultOrbitDistance;
    CameraView m_view = CameraView::Persp;
    double m_roll = 0.0;
    bool m_cameraWasZUp = false;  // cameraZUp() as cameraChanged() last told of it
    PXR_NS::SdfPath m_renderPass;    // as asked for: shownRenderPass() has the one drawn
    PXR_NS::SdfPath m_stageCamera;   // looked through; empty: the orbit camera
    PXR_NS::SdfPath m_detachedFrom;  // detachedFrom()
    // The stage camera's frustum as last drawn: where the orbit camera goes on from if
    // the camera goes.
    PXR_NS::GfFrustum m_lastStageFrustum;

    // The drag that moves the camera, by Settings > Navigation's scheme.
    usdcc::ui::NavigationInput m_navigation{usdcc::ui::NavigationSpace::View3D};
    bool m_orbitTumbles = true;    // this orbit turns the view: not an orthographic axis view's
    bool m_orbitReversed = false;  // this drag began upside down, so turns the other way
    double m_panDepth = kDefaultOrbitDistance;  // this pan's panDepthAt(), where it began
    bool m_dragging = false;
    bool m_toolEditActive = false;  // between toolEditStarted() and toolEditFinished()
    bool m_firstFrameRendered = false;
    int m_engineFailures = 0;  // in a row: reset by a frame that draws

    std::shared_ptr<usdcc::tools::ToolSet> m_toolSet;
    // Redraw triggers; dropped automatically when this window goes away.
    usdcc::core::Signal<>::Connection m_activeToolConnection;
    usdcc::core::Signal<>::Connection m_optionsConnection;
    std::vector<PXR_NS::SdfPath> m_selectedPaths;
    PXR_NS::TfToken m_targetOp;
    DisplayOptions m_display;
    bool m_previewMode = false;
    bool m_previewUsesStageUpAxis = false;
    bool m_paused = false;
    RendererHalt m_rendererHalt{};  // what updateRendererActivity() did
    PXR_NS::TfToken m_colorCheckedRenderer;  // the renderer checkColorBuffer() looked at
    bool m_displayReferredColor = false;      // its color AOV is 8-bit: no view transform
    QPointer<QWindow> m_topLevel;  // the one watchTopLevel() follows
    QMetaObject::Connection m_topLevelConnection;

    HudLayout m_hudLayout;
    QImage m_hudImage;
    unsigned int m_hudTexture = 0;  // GL name; freed with the engine, made again when needed
    bool m_hudTextureStale = true;
    HudItem m_hudHover = HudItem::None;
    HudCounts m_hudCounts;
    QString m_hudChangedSetup;
    QPointF m_cursorPos;
    QString m_rollover;
    QTimer* m_rolloverTimer = nullptr;  // the cursor has rested
    DropHandler m_dropHandler;
    // While a drag is over the window: where it is, found at most every 50 ms, and what
    // the HUD says of it.
    std::optional<DropPlace> m_dropPlace;
    QElapsedTimer m_dropPlaceAge;
    DropHint m_dropHint;
    bool m_dropShown = false;
    // The prim HVT's outline shows under the resting cursor (DisplayOptions::hoverHighlight),
    // what a click there would select; empty while the cursor moves on or is elsewhere.
    PXR_NS::SdfPath m_hoverPrim;
    QTimer* m_hoverTimer = nullptr;  // the cursor has rested, briefly
    QTimer* m_idleTimer = nullptr;      // no frame for a while: the frame time goes
    QElapsedTimer m_clock;
    // A frame of the last second: when it was drawn, and how long the swap of the one before it
    // took. Nothing for the first frame after a rest.
    struct DrawnFrame {
        qint64 at = 0;
        std::optional<double> gpuWaitMs;
    };
    std::deque<DrawnFrame> m_drawnFrames;
    std::optional<double> m_gpuWaitMs;  // the last frame's, known once it's presented
    std::optional<double> m_shownFrameMs;
    std::optional<double> m_shownGpuWaitMs;
    std::optional<double> m_shownFps;
    qint64 m_shownAt = 0;
    bool m_converging = false;  // the engine or a layer
    bool m_engineConverging = false;
    std::vector<HudProgress> m_layerProgress;  // the layers', of those that converge
    std::optional<double> m_percentDone;
    QString m_progressText;
};

}  // namespace usdcc::usd
