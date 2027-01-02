#pragma once

#include "usdcc/core/export.h"

#include "usdcc/core/signal.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/scene_counts.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/viewport_display.h"

#include <pxr/base/gf/camera.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>

#include <QColor>
#include <QPointer>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

class QAction;
class QDialog;
class QTimer;

namespace usdcc::render {
struct ViewportSetup;
}  // namespace usdcc::render

namespace usdcc::usd {

struct RendererCommand;
class StageManager;
class HydraViewportWindow;
class ViewportLayersViewPanel;
class ViewportRendererViewPanel;
class ViewportViewPanel;

// An entry added to every viewport's menus, by a plugin say (docs/done/PLUGINS.md): at the end
// of its options menu and of its tab's menu, in the order added.
struct ViewportMenuEntry {
    std::string id;  // adding one again replaces it
    QString label;   // "Group/Action" makes a submenu
    std::function<void(ViewportViewPanel*)> run;
    // Checkable, and checked when this says so; null: a plain entry.
    std::function<bool(ViewportViewPanel*)> checked;
    // Left out of the menu when false; may be null.
    std::function<bool(ViewportViewPanel*)> applies;
    // Shown but greyed out when false; may be null.
    std::function<bool(ViewportViewPanel*)> enabled;
};

class USDCC_USD_UI_API ViewportMenuEntries {
public:
    static ViewportMenuEntries& instance();
    void add(ViewportMenuEntry entry);
    void remove(const std::string& id);
    void clear() { m_entries.clear(); }
    const std::vector<ViewportMenuEntry>& entries() const { return m_entries; }
    // Adds the entries that apply to `viewport` to the end of `menu`, after a separator.
    void populate(QMenu* menu, ViewportViewPanel* viewport) const;

private:
    std::vector<ViewportMenuEntry> m_entries;
};

// The Shortcut setting for Fit to View (F by default).
inline constexpr const char* kFitToViewShortcutKey = "Shortcuts/viewport.fitToView";
// The Shortcut setting for Fit All Views (Shift+F by default, docs/done/WORKSPACES.md §3.5.7).
inline constexpr const char* kFitAllViewsShortcutKey = "Shortcuts/viewport.fitAllViews";
// The Shortcut setting for Toggle HUD (none by default).
inline constexpr const char* kToggleHudShortcutKey = "Shortcuts/viewport.toggleHud";
class UndoManager;

// ViewPanel subclass that renders a USD stage via Hydra and lets the user
// switch between loaded stages and, from the options menu's Renderer
// submenu, the available render delegates (see docs/PLAN.md milestone M3). Actual navigation (orbit/pan/zoom), rendering,
// and tool/gizmo handling live in HydraViewportWindow; this class is the
// ViewPanel/toolbar wrapper around it. Which editing tool is active, and its
// options, are not per panel: they live in a ToolSet shared by every viewport
// and are controlled from the main window's tool rail and options bar (see
// ViewportToolBars).
//
// Deliberately built as part of the usdcc_usd_ui target (see
// src/cpp/usd/CMakeLists.txt) rather than usdcc_ui: it only exists when USD
// is available, and keeping it out of usdcc_usd itself means usdcc.usd's
// pybind11 module doesn't pull in Qt Widgets/ADS as a runtime dependency it
// doesn't otherwise need.
class USDCC_USD_UI_API ViewportViewPanel : public usdcc::ui::ViewPanel {
    Q_OBJECT

public:
    // `toolSet` is shared with every other viewport (and the toolbars that
    // drive it); it must not be null. Gizmo drags are recorded as undo steps in
    // `undoManager`'s stack for the viewed stage.
    explicit ViewportViewPanel(StageManager* stageManager, StageRefPtr stage,
                               std::shared_ptr<usdcc::tools::ToolSet> toolSet,
                               std::shared_ptr<UndoManager> undoManager,
                               const QString& title = QStringLiteral("Viewport"), QWidget* parent = nullptr);
    ~ViewportViewPanel() override;

    HydraViewportWindow* hydraWindow() const { return m_viewport; }
    // Through a stage camera, what a drag does (docs/done/VIEWPORT_CAMERA.md §2): "detach", "drive"
    // or "locked". This viewport's own choice, over Settings' default.
    void setCameraNavigation(const std::string& mode);
    // Playblast... (docs/done/ANIMATION.md phase 5): asks for the frames and the file, then
    // writes the viewport's picture at each frame, with a progress dialog to cancel it.
    void playblastInteractively();

    // A border in `color` around the 3D view, to set this viewport apart: a broadcast
    // marks the one it sends (docs/done/VIEWPORT_BROADCAST.md §2.1). The view shrinks by the
    // border while it's shown. An invalid color (the default) is none.
    void setBorderColor(const QColor& color);
    QColor borderColor() const;

    // Fit to View: moves the camera so the selected prims fill the view, or the whole
    // stage when nothing is selected (measuredBounds()). Selected prims without bounds are
    // left out; when none of them has any (or the stage is empty), a warning toast says
    // so and the camera stays. Returns whether it moved the camera.
    bool fitToView();

    // Fit All Views (docs/done/WORKSPACES.md §3.5.7): fits every viewport on screen (open, its
    // tab in front), each keeping its view. `what`: "selection" (else the whole stage),
    // or "stage".
    static void fitAllViews(const QString& what = QStringLiteral("selection"));
    // The application-wide Fit All Views action, as addFitToViewAction(); its key from
    // kFitAllViewsShortcutKey.
    static QAction* addFitAllViewsAction(QWidget* window);

    // Reset Camera: the default perspective view; an axis view stays that view, at the
    // origin. Detached from a stage camera, it looks through that camera again first
    // (docs/done/VIEWPORT_CAMERA.md §2.1). Through a stage camera that's Locked, it does nothing.
    void resetCamera();

    // Looking through the stage's cameras (docs/done/VIEWPORT_CAMERA.md). `path`: one of the
    // stage's UsdGeomCamera prims, or empty for the orbit camera, where it was. False for a
    // path that isn't a camera of the stage.
    bool lookThrough(const PXR_NS::SdfPath& path);
    // Back to Camera (§2.1): looks through the camera the orbit camera last left. False
    // when there's none.
    bool backToCamera();
    // Copy View to Camera (§2.1): sets the camera the orbit camera left to the view, one
    // undo step in the edit target, then looks through it. False, with a toast saying why,
    // when it can't (whyNotSetCamera()).
    bool copyViewToCamera();
    // New Camera from View (§2.1): defines a camera seeing the view at the stage's root (in
    // variant edit mode, under the variant's prim), one undo step, then looks through it.
    // Its path; empty when it couldn't, with a toast.
    PXR_NS::SdfPath newCameraFromView();
    // Where a Look Through on `stage`'s camera goes, or a render pass to show: the active viewport
    // when it shows the stage, else the oldest open one that does. Null for none.
    static ViewportViewPanel* viewportFor(const StageRefPtr& stage);
    // The open viewport showing `stage` that was used last, else the oldest open one. A null
    // `stage`: of those without one. Null for none.
    static ViewportViewPanel* lastUsedOn(const StageRefPtr& stage);

    // Workspaces (docs/done/WORKSPACES.md §3.5): a workspace entry's camera, the view as a
    // workspace names it, and fitting without a toast. A fit asked for before the
    // viewport has a size happens once it has one.
    void applyWorkspaceCamera(const QJsonObject& camera) override;
    QString workspaceView() const override;
    QJsonObject workspaceCamera() const override;
    bool fitView(const QString& what) override;

    // Whether this viewport may close: every close guard agrees (addCloseGuard()). Asked
    // by its tab's close button, the tab menu's Close, closing its dock area or floating
    // window, and a workspace switch. Deleting the panel (closing its stage) doesn't ask.
    bool canClose() override;
    // Something a plugin keeps going in a viewport, which closing would end: the guard
    // says whether `viewport` may close, and may ask the user (a broadcast does,
    // docs/done/VIEWPORT_BROADCAST.md §2.1). An id for removeCloseGuard(). Main thread only.
    using CloseGuard = std::function<bool(ViewportViewPanel* viewport)>;
    static int addCloseGuard(CloseGuard guard);
    static void removeCloseGuard(int id);

    // The application-wide Fit to View action, for the active viewport: added to
    // `window`, which owns it, with its key from kFitToViewShortcutKey (defined here).
    static QAction* addFitToViewAction(QWidget* window);
    // The same for Toggle HUD: turns the active viewport's HUD on or off (its own
    // override), with its key from kToggleHudShortcutKey.
    static QAction* addToggleHudAction(QWidget* window);

    // The menu a HUD label opens (docs/done/VIEWPORT_HUD.md §3), filled in: Camera (Persp, Fit
    // to View, Reset Camera), Renderer, Shading, or EditTarget (the stage's layers, the
    // edit target checked). The caller shows it.
    void populateHudMenu(QMenu* menu, HudItem item);

    // The viewport the user last worked in: of those open, the last one clicked, or until
    // then the oldest. Null when no viewport is open: a closed one still exists, to be
    // reopened, but is never the active one. What follows "the viewport camera" uses it
    // (usdcc.app.active_viewport_camera()).
    static ViewportViewPanel* activeViewport();
    // Every viewport, closed ones too, oldest first.
    static std::vector<ViewportViewPanel*> openViewports();
    // A number for this viewport, never given to another in this run: how a script refers
    // to it (usdcc.app.Viewport). withId() finds it, or null once it's closed.
    int id() const { return m_id; }
    static ViewportViewPanel* withId(int id);
    // Fired when activeViewport() changes, its camera moves, or it switches
    // stages. Main thread only.
    static usdcc::core::Signal<>& activeViewportChanged();
    // The renderer of the viewport showing `stage`: the one clicked last, else the oldest.
    // Empty when no viewport shows it. The Material Editor's preview follows it
    // (docs/done/MATERIAL_EDITOR.md §7.5).
    static PXR_NS::TfToken rendererFor(const StageRefPtr& stage);
    // What `pluginId`'s delegate gets in that viewport (rendererSettingValues()), or Settings >
    // Renderers' values when no viewport shows `stage`.
    static RendererSettingValues rendererSettingsFor(const StageRefPtr& stage, const PXR_NS::TfToken& pluginId);
    // Fired when a viewport opens or closes, is clicked, or switches stage, renderer or render
    // pass: when rendererFor() or viewportFor() may say something else. Main thread only.
    static usdcc::core::Signal<>& viewportsChanged();
    // Fired with a viewport whose renderer settings changed: its renderer, the values that
    // renderer gets (an override, or a default it follows), or its overrides of any
    // renderer. Only for a real change, unlike rendererSettingsChanged(). Main thread only;
    // the "viewport_renderer_settings_changed" Python event.
    static usdcc::core::Signal<ViewportViewPanel*>& anyRendererSettingsChanged();

    // The grid and background (docs/done/VIEWPORT_GRID.md). A viewport shows the Settings >
    // Viewport defaults, except for what it overrides; a value it doesn't override
    // follows its setting when that changes.
    ViewportDisplayOverrides displayOverrides() const { return m_displayOverrides; }
    // The RenderPass prim shown (docs/in-progress/RENDER_PASSES.md §6), or empty for the full
    // scene. Kept in sessions and by Duplicate; the options menu's Render Pass sets it.
    void setRenderPass(const PXR_NS::SdfPath& pass);
    const PXR_NS::SdfPath& renderPass() const;
    // Color By (docs/done/PRIMVAR_VIEWER.md §17): what the geometry is colored by. Kept in sessions
    // and by Duplicate; the options menu's Color By sets it.
    void setPrimvarColoring(const PrimvarColoring& coloring);
    const PrimvarColoring& primvarColoring() const;
    // Primvar visualizations (docs/done/PRIMVAR_VISUALIZERS.md): lines along normals and the like.
    // Kept in sessions and by Duplicate; the options menu's Visualize sets them.
    void setPrimvarVisualizations(const PrimvarVisualizations& visualizations);
    const PrimvarVisualizations& primvarVisualizations() const;
    // Adds `visualizer` of `subject`, or takes it away (ViewportVisualizers::toggled()).
    void toggleVisualization(const std::string& subject, const std::string& visualizer, bool on);
    void setDisplayOverrides(const ViewportDisplayOverrides& overrides);
    // What it shows: the defaults with the overrides applied.
    HydraViewportWindow::DisplayOptions displayOptions() const;
    // The Display dialog (grid, background, selection) for this viewport (the options menu's entry); one
    // at a time, raised if it's already open.
    QDialog* showDisplayDialog();

    // The render delegates' own settings (docs/done/VIEWPORT_DISPLAY.md §7): a viewport uses
    // Settings > Renderers' values, except for what it overrides, per renderer. Overrides
    // of a renderer that isn't in use are kept for when it is.
    using RendererOverrides = std::map<PXR_NS::TfToken, RendererSettingValues>;  // by plugin
    const RendererOverrides& rendererOverrides() const { return m_rendererOverrides; }
    void setRendererOverrides(const RendererOverrides& overrides);
    // Sets one override, or drops it (an empty `value`).
    void setRendererOverride(const PXR_NS::TfToken& pluginId, const PXR_NS::TfToken& key,
                             const std::optional<PXR_NS::VtValue>& value);
    // What `pluginId`'s delegate gets here: the defaults with the overrides applied.
    RendererSettingValues rendererSettingValues(const PXR_NS::TfToken& pluginId) const;
    // Switches the renderer, as the Renderer menu does; before the first frame, the one it
    // starts with (HydraViewportWindow::setRendererPlugin()). Tells anyRendererSettingsChanged()
    // either way.
    void setRenderer(const PXR_NS::TfToken& pluginId);
    // The current renderer's settings, or those of one of the layers, in a Viewport Renderer
    // panel (ViewportRendererViewPanel::showFor()): what the menus' entries do. Makes this the
    // active viewport. Null for a layer there isn't.
    ViewportRendererViewPanel* showRendererSettings(const std::string& layer = {});

    // The layers over the renderer (docs/in-progress/VIEWPORT_LAYERS.md §6) are
    // hydraWindow()'s. This shows them in a Viewport Layers panel
    // (ViewportLayersViewPanel::showFor()): what Edit Layers does. Makes this the active viewport.
    ViewportLayersViewPanel* showLayersPanel();
    // Overrides one of a layer's settings, or drops the override.
    void setLayerSetting(const std::string& id, const PXR_NS::TfToken& key, const std::optional<PXR_NS::VtValue>& value);

    // How this viewport is set up, kept in the stage as a prim
    // (docs/done/VIEWPORT_IN_STAGE.md §4): the camera, the renderer, the layers and their
    // settings. The options menu's Stage Setup.
    usdcc::render::ViewportSetup stageSetup() const;
    // Where a save goes: with a `name`, or a path, to the stage's setup of that name or a new one.
    // Without, to the setup this viewport was last saved to or loaded from, else the one the stage
    // opens with, else a new "Main". Empty without a stage.
    PXR_NS::SdfPath stageSetupPath(const std::string& name = {}) const;
    // Saves it there, as one undo step, and returns the path; empty with `error` if it can't.
    // `openWith` says whether the stage opens with it. Unset leaves that as it is, but for the
    // stage's first setup, saved without a name: it opens with that.
    PXR_NS::SdfPath saveStageSetup(const std::string& name = {}, std::optional<bool> openWith = std::nullopt,
                                   std::string* error = nullptr);
    // Sets this viewport up as the prim at `path` says. What it names and isn't there (a renderer,
    // a camera, a pass) is left out, with a toast. Settings that are free text may name files to
    // write or code to load (§5): they are left out too unless `freeText`, but for those the
    // viewport has already, and `leftOut` gets their attributes. False with `error` if there is no
    // such setup.
    bool loadStageSetup(const PXR_NS::SdfPath& path, bool freeText, std::vector<std::string>* leftOut = nullptr,
                        std::string* error = nullptr);
    // Whether this viewport differs from the setup it was last saved to or loaded from: whether
    // revertStageSetup() would change it (§4.1). Not for what a load can't bring back, as a camera
    // that is gone, nor for looking around from the setup's camera (hasLeftCameraOf()). False
    // without a setup.
    bool stageSetupChanged() const;
    // Whether the free camera shows where a drag went from the setup's camera, rather than a view
    // that was picked. A save keeps the setup's camera then.
    bool hasLeftCameraOf(const usdcc::render::ViewportSetup& setup) const;
    // Loads that setup again. Settings that the load before left out stay out, and other free text
    // is asked about.
    void revertStageSetup();
    // For a save of `stage` that the user asked for: saves the changed setups of its viewports in
    // it first, or not, as Settings > Viewport > Save the viewport setup with the stage says
    // (§4.2). It may ask, and returns false if the user cancels the save there. `toNewFile`: Save
    // Stage As, which also takes along what is in a stage in memory.
    static bool saveSetupsWithStage(const StageRefPtr& stage, QWidget* parent, bool toNewFile = false);
    // Whether that has anything to save or to ask about.
    static bool hasSetupsToSave(const StageRefPtr& stage);
    // `stage` was opened: the first viewport that shows it sets itself up as the stage says (§5),
    // now if one shows it already. Settings > Viewport > The stage's viewport setup may ask first,
    // or leave it. For a stage opened by the user or a script, not one a session restores.
    static void openWithStageSetup(const StageRefPtr& stage);
    // The renderer and the settings set in this viewport, copied to the stage's final render, as
    // one undo step, and back (§6: writeFinalRenderer(), readFinalRenderer()). The first returns
    // the RenderSettings prim's path; empty with `error` if it can't. The second leaves free text
    // out as loadStageSetup() does. False with `error`: canTakeFromFinalRender().
    PXR_NS::SdfPath useForFinalRender(std::string* error = nullptr);
    bool takeFromFinalRender(bool freeText, std::vector<std::string>* leftOut = nullptr, std::string* error = nullptr);
    // Whether the stage has a final render whose renderer draws in a viewport, with why not.
    bool canTakeFromFinalRender(std::string* error = nullptr) const;
    // One undo step each. An empty path: the stage opens without a setup.
    bool deleteStageSetup(const PXR_NS::SdfPath& path, std::string* error = nullptr);
    bool setStageOpensWith(const PXR_NS::SdfPath& path, std::string* error = nullptr);

    // Copies the currently-viewed stage, the current render delegate, the layers, the
    // camera position, and the display and renderer settings overrides onto the
    // duplicate — see ViewPanel::duplicate().
    // The duplicate shares this panel's ToolSet.
    ViewPanel* duplicate(QWidget* parent = nullptr) const override;
    // The camera, the renderer, the layers, and the display and renderer settings overrides
    // (docs/done/SESSIONS.md §2.4).
    QJsonObject saveSessionState() const override;
    void restoreSessionState(const QJsonObject& state) override;

    // While busy (docs/done/PANEL_BUSY.md §4): the viewport's last frame, which it has even when
    // covered, in place of a screen grab.
    QImage busySnapshot(QWidget* container) override;

protected:
    // Adds "Fit to View" and "Reset Camera" entries on top of ViewPanel's base "Duplicate" —
    // see ViewPanel::populateContextMenu() for the extension mechanism.
    void populateContextMenu(QMenu* menu) override;
    // A Renderer submenu listing the render delegates, the current one checked; Show
    // Grid, Selection, Display… and Use Settings Defaults.
    void populateOptionsMenu(QMenu* menu) override;

    // Points the viewport at the new stage and restores its selection. Without a stage, the
    // viewport goes back to how a new one is (resetToDefaults()).
    void onStageChanged(const StageRefPtr& stage) override;
    // An opened stage goes to one viewport only, which main.cpp picks.
    bool adoptsOpenedStage() const override { return false; }

Q_SIGNALS:
    // displayOptions() changed: an override, or a default it follows.
    void displayChanged();
    // rendererSettingValues() may say something else: an override, a default, or the
    // renderer changed.
    void rendererSettingsChanged();

private Q_SLOTS:
    void onSelectionRequested(std::vector<PXR_NS::SdfPath> paths);
    void onStageSelectionChanged(StageRefPtr stage, std::vector<PXR_NS::SdfPath> paths);

private:
    // As a new viewport: the camera, the renderer, the layers, and what it overrides or colors
    // by, so that the next stage opened in it has nothing of the last one's. The workspace's
    // camera stays, as does whether it follows the current stage.
    void resetToDefaults();
    // Passes the stage's tool target (for the selected prim) to the viewport.
    void syncTarget();
    // Fits now: "selection" (else the stage) or "stage". `quiet`: no toast when there's
    // nothing to fit.
    bool fitNow(const QString& what, bool quiet);
    // A fit asked for before the viewport could do it, once it can.
    void runPendingFit();
    // rendererFor()'s viewport; null for none.
    static ViewportViewPanel* followedOn(const StageRefPtr& stage);
    // A renderer and a camera: what a session or a duplicate starts with.
    struct View {
        PXR_NS::TfToken renderer;  // empty: the one it would start with
        HydraViewportWindow::CameraState camera;
        double fov = HydraViewportWindow::verticalFieldOfView();
        PXR_NS::SdfPath stageCamera;   // empty: the orbit camera
        PXR_NS::SdfPath detachedFrom;  // the window's
    };
    // The view it has, or before its first frame the one it is to start with.
    View currentView() const;
    // Shows `view`, once there are renderers to pick from.
    void startWith(const View& view);
    void applyStartView();
    // The renderer a save names for `shown`: the missing one it stands in for, else `shown`.
    PXR_NS::TfToken rendererToSave(const PXR_NS::TfToken& shown) const;
    // Makes this the active viewport; tells activeViewportChanged() if it wasn't.
    void makeActive();
    // Hands displayOptions() to the viewport and tells displayChanged().
    void applyDisplay();
    // Changes some overrides, leaving the others as they are.
    void editOverrides(const std::function<void(ViewportDisplayOverrides&)>& change);
    // Hands the current renderer's rendererSettingValues() to the viewport and tells
    // rendererSettingsChanged().
    void applyRendererSettings();
    // The Renderer, AOV, Shading and Camera entries, for the options menu and the HUD's.
    void addRendererEntries(QMenu* menu);
    void addAovEntries(QMenu* menu);
    // The layers over the renderer (docs/in-progress/VIEWPORT_LAYERS.md §6): Renderer > Layers.
    void addLayerEntries(QMenu* menu);
    // The commands of the renderer, or of a layer's, by its id. Each is named `prefix` and its
    // own name. None, and no separator, for a renderer without.
    void addCommandEntries(QMenu* menu, const std::string& layer, const QString& prefix);
    // Asks for the command's arguments first, if it has any, and says how it went.
    void runRendererCommandInteractively(const RendererCommand& command, const std::string& layer);
    void addShadingEntries(QMenu* menu);
    void addCameraEntries(QMenu* menu);
    // Stage Setup, in viewport_stage_setup.cpp as all of it is.
    void addStageSetupEntries(QMenu* menu);
    void saveStageSetupFromMenu(const std::string& name, std::optional<bool> openWith);
    void saveStageSetupAs();
    void loadStageSetupFromMenu(const PXR_NS::SdfPath& path);
    // Finds out whether the setup has changed, for the HUD: a moment from now, or at once.
    void checkStageSetupSoon();
    void checkStageSetup();
    // Whether a layer or the base can draw with `renderer` here.
    bool hasRenderer(const std::string& renderer) const;
    // The viewports whose setup a save of `stage` is to save, with where each goes.
    static std::vector<std::pair<ViewportViewPanel*, PXR_NS::SdfPath>> setupsToSave(const StageRefPtr& stage, bool toNewFile);
    bool editStageSetups(const QString& description, const std::vector<PXR_NS::SdfLayerHandle>& layers,
                         const std::function<bool()>& edit);
    // A free text setting of a setup.
    struct StageSetupText {
        std::size_t renderer;  // its place in the setup's list
        PXR_NS::TfToken key;
        std::string attribute;
        std::string value;
    };
    // Those the viewport doesn't have already.
    std::vector<StageSetupText> newTexts(const usdcc::render::ViewportSetup& setup) const;
    // For a session.
    QJsonObject stageSetupToJson() const;
    void stageSetupFromJson(const QJsonObject& json);
    // An id is used again once its layer is gone, and the next one isn't the same prim.
    void forgetRemovedLayers();
    void nameStandIn();
    struct StageSetupLoad {
        bool freeText = false;
        // What comes before a setup when its stage opens: a workspace's camera, and
        // HD_DEFAULT_RENDERER.
        bool keepCamera = false;
        bool keepRenderer = false;
    };
    bool applyStageSetup(const PXR_NS::SdfPath& path, const StageSetupLoad& load, std::vector<std::string>* leftOut, std::string* error);
    // Takes the setup of a stage openWithStageSetup() was given, if no viewport has yet.
    void setUpAsStageOpens();
    void askForOpeningSetup(const PXR_NS::SdfPath& path);
    // Whether to load `texts` too; nothing: not to load at all.
    std::optional<bool> askForTexts(const QString& title, const std::vector<StageSetupText>& texts);
    // The final render's renderer as the base of a setup without anything else.
    std::optional<usdcc::render::ViewportSetup> finalRenderSetup(std::string* error) const;
    void useForFinalRenderFromMenu();
    void takeFromFinalRenderFromMenu();
    void addFinalRenderEntries(QMenu* menu);
    void applyOpeningSetup(const PXR_NS::SdfPath& path);
    // The workspace camera's "path" (docs/done/WORKSPACES.md §3.5.5): looks through it, once the
    // stage has it. Whether it does.
    bool lookThroughSpecCamera();
    // The orbit camera's view as `like` would see it (its aperture's shape, its clipping).
    PXR_NS::GfCamera viewAsCamera(const PXR_NS::GfCamera& like) const;

    // The HUD's counts (docs/done/VIEWPORT_HUD.md §2.3), a slice at a time on the main thread,
    // as the stage is edited there. `reset` drops the numbers shown until new ones come.
    bool countsWanted() const;
    void recountStage(bool reset);
    void recountSelection(bool reset);
    void runCounts();
    void publishCounts();

    HydraViewportWindow* m_viewport;
    QWidget* m_viewportFrame = nullptr;  // Around the 3D view's container: its border
    int m_id;
    // The workspace camera it was made with (§3.5.1): a following view refits by it.
    QJsonObject m_cameraSpec;
    QString m_pendingFit;
    std::optional<View> m_startView;  // startWith()'s, until it is applied
    // Whether the viewport has a camera that replaces m_startView's: only its renderer waits.
    bool m_startCameraReplaced = false;
    // The renderer a session asked for and this installation can't run, and the one shown for
    // it. Picking any renderer clears it, also picking the one shown.
    struct MissingRenderer {
        PXR_NS::TfToken wanted;
        PXR_NS::TfToken standIn;
    };
    std::optional<MissingRenderer> m_missingRenderer;
    std::shared_ptr<usdcc::tools::ToolSet> m_toolSet;
    std::shared_ptr<UndoManager> m_undoManager;
    std::string m_driveProblem;  // why the drive in progress can't show; empty while it can
    StageRefPtr m_toolEditStage;  // the stage a gizmo drag's undo session was opened on
    ViewportDisplayOverrides m_displayOverrides;
    QPointer<QDialog> m_displayDialog;
    RendererOverrides m_rendererOverrides;
    // The setup of the stage that this viewport was last saved to or loaded from.
    struct StageSetupLink {
        PXR_NS::SdfPath path;
        std::map<std::string, std::string> layerPrims;  // the prim's name by the layer's id
        // The setup's own renderer if it isn't installed, and the one shown for it.
        std::string missingBase;
        PXR_NS::TfToken standIn;
        // The settings a load left out (§5), by the prim's name: a save keeps the setup's own.
        std::map<std::string, std::vector<std::string>> leftOut;
    };
    StageSetupLink m_stageSetup;
    QTimer* m_stageSetupTimer = nullptr;
    // What anyRendererSettingsChanged() last told, to tell only a real change.
    struct RendererState {
        PXR_NS::TfToken pluginId;
        RendererSettingValues values;
        RendererOverrides overrides;
        bool operator==(const RendererState&) const = default;
    };
    RendererState m_toldRendererState;

    // Kept alive for as long as this panel wants to keep receiving
    // StageManager's (Qt-free) notifications — see usdcc::core::Signal.
    usdcc::core::Signal<StageRefPtr, std::vector<PXR_NS::SdfPath>>::Connection m_selectionChangedConnection;
    // The viewed stage's change notices, which trigger a redraw.
    usdcc::core::Signal<const StageChanges&>::Connection m_stageChangedConnection;
    usdcc::core::Signal<>::Connection m_targetConnection;
    usdcc::core::Signal<>::Connection m_editTargetConnection;
    usdcc::core::Signal<double>::Connection m_timeConnection;  // the stage's time, to the viewport
    // The stage's primvar elements, which the overlay of them draws.
    usdcc::core::Signal<>::Connection m_elementsConnection;
    usdcc::core::Signal<const std::string&>::Connection m_focusConnection;
    usdcc::core::Signal<>::Connection m_elementHoverConnection;
    // After edits: Color By's range and categories again (HydraViewportWindow::refreshPrimvarColoring()).
    QTimer* m_coloringTimer = nullptr;
    void populateColorByMenu(QMenu* menu);
    void addRenderPassEntries(QMenu* menu);
    void populateVisualizeMenu(QMenu* menu);

    QTimer* m_countTimer = nullptr;
    std::unique_ptr<SceneCountJob> m_stageCountJob;
    std::unique_ptr<SceneCountJob> m_selectionCountJob;
    int m_stageCountSlices = 0;  // how many slices the job under way has had
    int m_selectionCountSlices = 0;
    HydraViewportWindow::HudCounts m_counts;
    // What was counted with: a change to either counts again.
    bool m_countsOn = false;
    PXR_NS::TfTokenVector m_countedPurposes;
};

}  // namespace usdcc::usd
