#pragma once

// How a viewport is set up, as prims of the stage (docs/done/VIEWPORT_IN_STAGE.md): the
// renderers drawn over each other with their settings, and the camera. Read from a UsdccViewport
// prim and written to one. Nothing here knows a viewport: the panel turns its state into a
// ViewportSetup and back.

#include "usdcc/core/export.h"
#include "usdcc/usd/render/render_spec.h"

#include <pxr/base/gf/vec3d.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/stage.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::render {

// The attributes a setup adds to OpenUSD's and to those of final renders (§3.2).
namespace viewportattr {
// On the setup.
inline constexpr const char* version = "usdcc:viewport:version";  // int
inline constexpr const char* layers = "usdcc:viewport:layers";    // relationship
inline constexpr const char* orbitTarget = "usdcc:viewport:orbit:target";
inline constexpr const char* orbitDistance = "usdcc:viewport:orbit:distance";
inline constexpr const char* orbitYaw = "usdcc:viewport:orbit:yaw";
inline constexpr const char* orbitPitch = "usdcc:viewport:orbit:pitch";
inline constexpr const char* orbitRoll = "usdcc:viewport:orbit:roll";
inline constexpr const char* orbitFov = "usdcc:viewport:orbit:fov";
inline constexpr const char* orbitView = "usdcc:viewport:orbit:view";  // token
inline constexpr const char* orbitOrthographic = "usdcc:viewport:orbit:orthographic";
inline constexpr const char* orbitSize = "usdcc:viewport:orbit:size";
// On a renderer's RenderSettings prim.
inline constexpr const char* enabled = "usdcc:viewport:enabled";
inline constexpr const char* renderPass = "usdcc:viewport:renderPass";  // relationship
inline constexpr const char* opacity = "usdcc:viewport:opacity";
inline constexpr const char* blend = "usdcc:viewport:blend";  // token
inline constexpr const char* waitForPicture = "usdcc:viewport:waitForPicture";
inline constexpr const char* renderScale = "usdcc:viewport:renderScale";
inline constexpr const char* resolution = "usdcc:viewport:resolution";  // token
inline constexpr const char* aov = "usdcc:viewport:aov";                // token
inline constexpr const char* ambientOcclusion = "usdcc:viewport:ambientOcclusion";
inline constexpr const char* fxaa = "usdcc:viewport:fxaa";
}  // namespace viewportattr

// The version of the attributes this code reads and writes. Raised when an older usdcc would
// misread a setup.
inline constexpr int kViewportSetupVersion = 1;

// One renderer of a setup: the viewport's own (its base) or a layer over it.
struct USDCC_RENDER_API ViewportSetupRenderer {
    std::string id;    // its prim's name
    std::string name;  // as typed, the prim's display name; may be empty
    bool enabled = true;
    std::string renderer;  // a FinalRenderer id, "HdStormRendererPlugin"; empty: none named
    // By RenderSettingField::rendererKey, in the renderer's types. Empty for a renderer that
    // isn't installed, whose attributes can't be told.
    std::map<PXR_NS::TfToken, PXR_NS::VtValue> settings;
    // What the prim sets of the display options. A layer has only the shading.
    RenderDisplayOverrides display;
    PXR_NS::SdfPath renderPass;      // a RenderPass prim; empty: the full scene
    std::optional<int> renderScale;  // percent, one of usd::kRenderScales; none: not set
    // A layer's alone.
    double opacity = 1.0;        // 0-1
    std::string blend = "over";  // or "depthTested"
    bool waitForPicture = false;

    bool operator==(const ViewportSetupRenderer&) const = default;
};

// The free camera, as HydraViewportWindow::CameraState has it. Kept also when a stage camera
// is looked through, for going back.
struct USDCC_RENDER_API ViewportSetupOrbit {
    PXR_NS::GfVec3d target{0.0, 0.0, 0.0};
    double distance = 10.0;
    double yaw = 45.0;
    double pitch = 20.0;
    double roll = 0.0;
    std::optional<double> fov;   // vertical, in degrees; none: the viewer's own
    std::string view = "persp";  // usd::cameraViewName()
    bool orthographic = false;
    double size = 10.0;  // the height of an orthographic view

    bool operator==(const ViewportSetupOrbit&) const = default;
};

struct USDCC_RENDER_API ViewportSetup {
    std::string name;  // as typed, the prim's display name; may be empty
    ViewportSetupOrbit orbit;
    bool hasOrbit = true;    // false for one read from a prim that says nothing of the free camera
    PXR_NS::SdfPath camera;  // the stage camera looked through; empty: the free camera
    // As the Viewport/resolution setting has it: "fill", "renderSettings" or "1920x1080".
    std::string resolution = "fill";
    // The AOV shown and Storm's effects; none: not set.
    std::optional<std::string> aov;
    std::optional<bool> ambientOcclusion;
    std::optional<bool> fxaa;
    // From the bottom up. The first is the base: one read always has it, with no renderer named
    // when its prim is gone.
    std::vector<ViewportSetupRenderer> renderers;

    bool operator==(const ViewportSetup&) const = default;
};

// The stage's setups: the UsdccViewport prims under /Render/Viewports, in their order, then the
// one the stage opens with if it is elsewhere.
USDCC_RENDER_API std::vector<PXR_NS::SdfPath> viewportSetups(const PXR_NS::UsdStagePtr& stage);

// The setup the stage opens with: what its root or session layer names in
// customLayerData["usdcc"]["viewportPrimPath"]. Empty if that is no setup.
USDCC_RENDER_API PXR_NS::SdfPath stageViewportSetup(const PXR_NS::UsdStagePtr& stage);
// Names it, or with an empty path takes the name away. In the root layer, or in the session
// layer when that is the edit target. False with `error` if that layer can't be edited.
USDCC_RENDER_API bool setStageViewportSetup(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfPath& path, std::string* error);
// Whether that layer can be edited, with why not.
USDCC_RENDER_API bool canSetStageViewportSetup(const PXR_NS::UsdStagePtr& stage, std::string* error);

// A path under /Render/Viewports that is free, for a setup the user called `name`.
USDCC_RENDER_API PXR_NS::SdfPath newViewportSetupPath(const PXR_NS::UsdStagePtr& stage, const std::string& name);

// The setup at `path`, or nothing with `error`: it isn't there, isn't a setup, or a later usdcc
// wrote it in a way this one would misread. The camera and passes are as authored, whether or
// not the stage has them.
USDCC_RENDER_API std::optional<ViewportSetup> readViewportSetup(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfPath& path,
                                                                std::string* error);

// Writes `setup` to the prim at `path`, made if it isn't there, in the edit target's layer and
// outside any variant (§4). Only a setup's own attributes and the renderers' settings change.
// A value `setup` doesn't have is blocked where a weaker layer has one. A renderer that isn't
// installed keeps its settings, which can't be told, and whether it is drawn.
//
// Gives each renderer whose id can't be a prim's name one that can, in `setup` too. If the stage
// has final render settings that it doesn't name, names the ones usdcc uses, as other programs
// take the first they find (§7). False with `error` if it can't be written: checked before
// anything is, but for an attribute that is there with a type its value has no form in.
USDCC_RENDER_API bool writeViewportSetup(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfPath& path, ViewportSetup& setup,
                                         std::string* error);
// Whether a setup can be written there, with why not.
USDCC_RENDER_API bool canWriteViewportSetup(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfPath& path, std::string* error);

// Takes the setup at `path` off the stage: out of every layer that has it, with the metadata that
// names it. False with `error`, changing nothing, where viewportSetupLayers() gives none.
USDCC_RENDER_API bool removeViewportSetup(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfPath& path, std::string* error);
// The layers that changes, for undo. None, with `error`, if it can't be done: a referenced file
// or a variant has the setup, or a layer can't be edited.
USDCC_RENDER_API std::vector<PXR_NS::SdfLayerHandle> viewportSetupLayers(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfPath& path,
                                                                         std::string* error);

// The settings of `renderer` that are free text, by key: not a number, a switch or one of the
// setting's choices. Some name files to write or code to load, so a stage's are never applied
// without asking (§5).
USDCC_RENDER_API std::vector<PXR_NS::TfToken> freeTextSettings(const ViewportSetupRenderer& renderer);

// --- The final render (§6) ---

// The renderer and the settings the stage's final render has: of its default RenderSettings prim
// (defaultRenderSettings()), a setting it doesn't have from its role. Only `id`, the prim's name,
// `renderer` and `settings` are set. Nothing, with `error`, without such a prim or if its renderer
// isn't installed.
USDCC_RENDER_API std::optional<ViewportSetupRenderer> readFinalRenderer(const PXR_NS::UsdStagePtr& stage, std::string* error);
// Gives that prim `renderer` with `settings`, by key, and returns its path; the prim is made if
// there is none (createRenderSettings()). The renderer's other settings and their roles are
// cleared, but for free text, which `settings` has to replace: files are the final render's own.
// Another renderer's settings, the camera, the resolution and the products stay. In the edit
// target's layer, outside any variant. Empty, with `error`, if it can't be written.
USDCC_RENDER_API PXR_NS::SdfPath writeFinalRenderer(const PXR_NS::UsdStagePtr& stage, const std::string& renderer,
                                                    const std::map<PXR_NS::TfToken, PXR_NS::VtValue>& settings, std::string* error);
// Whether it can, with why not.
USDCC_RENDER_API bool canWriteFinalRenderer(const PXR_NS::UsdStagePtr& stage, std::string* error);

}  // namespace usdcc::render
