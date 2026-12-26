#pragma once
#include "render_types.h"
#include "usdcc/usd/render_view_panel.h"
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>
namespace usdcc::rtx {
// ovrtx's default camera exposure (f/5, 1/50 s, ISO 100, responsivity 1.1025): the k of
// docs/in-progress/RTX_LIGHT_INTENSITY.md §2.2, about 1/1134. Light matching gives the camera unit
// exposure instead, which lifts everything by 1/k.
inline constexpr double kRtxDefaultExposure = 0.02 / 25.0 * 1.1025;

// Scales UsdPreviewSurface emission in `layer` by `factor`, in place: emissiveColor's value
// and time samples and, through its connections, a material's interface inputs and a
// UsdUVTexture's scale and bias, when nothing else uses them. ovrtx gives UsdPreviewSurface
// emission 1/k already (docs/in-progress/RTX_LIGHT_INTENSITY.md §2.6), so light matching scales it
// back by k; MaterialX emission it gives in Storm's units, and leaves alone. Sdf-level, so
// the prims of instance prototypes are included.
EmissionScaling scaleEmission(const PXR_NS::SdfLayerHandle& layer, double factor);

Camera cameraValues(const usdcc::usd::RenderCamera& camera);
// The private camera a snapshot renders through, at `path`: `camera`'s values, and with light
// matching, unit exposure and the multiplier as its responsivity.
PXR_NS::UsdGeomCamera definePrivateCamera(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfPath& path,
                                          const usdcc::usd::RenderCamera& camera, LightMatch light);
QStringList selectionGeometry(const usdcc::usd::StageRefPtr& source,
                              const std::vector<PXR_NS::SdfPath>& selected);
// What a snapshot is made from: the stage flattened, and how to render it. Taken on the
// stage's (the UI) thread, where the stage may be edited; nothing in it is the stage's.
struct SnapshotSource {
    PXR_NS::SdfLayerRefPtr layer;
    // The stage's root prims: geometry is looked for under them, not under the prototypes
    // Flatten adds for instances.
    std::vector<PXR_NS::SdfPath> roots;
    usdcc::usd::RenderCamera camera;
    QSize size;
    Mode mode = Mode::RealTime;
    LightMatch light;
    bool rtxTonemap = false;
};
// The stage flattened, its start and end time code at `time`: ovrtx renders it as it is
// then, as a final render's frame (docs/done/ANIMATION.md phase 5). On the stage's thread.
SnapshotSource takeSnapshotSource(const usdcc::usd::StageRefPtr& source, const usdcc::usd::RenderCamera& camera,
                                  QSize size, Mode mode, LightMatch light = {}, bool rtxTonemap = false,
                                  double time = 0.0);
// The rest, on any thread (a worker's): emission scaled, MDL modules named by file, the
// private camera and render product, the geometry that can be highlighted, and the file
// ovrtx loads written. The longer part for a large stage.
std::shared_ptr<Snapshot> finishSnapshot(SnapshotSource source);
// Both, on this thread.
std::shared_ptr<Snapshot> makeSnapshot(const usdcc::usd::StageRefPtr& source, const usdcc::usd::RenderCamera& camera,
                                       QSize size, Mode mode, LightMatch light = {}, bool rtxTonemap = false,
                                       double time = 0.0);
// MDL_USER_PATH for ovrtx, set before it starts: usdcc's MDL search folders, then what the
// variable had, each once, split as PATH is. ovrtx has no setting of its own for them, and
// whether it reads the variable isn't known (§6, question 6); modules are named by file in
// snapshots anyway (anchorMdlModules()), and this is for their imports.
QString mdlUserPathFor(const std::vector<std::string>& folders, const QString& current);
std::optional<std::map<QString, std::array<double, 16>>> transformEdits(const usdcc::usd::StageRefPtr& source,
                                                                        const usdcc::usd::StageChanges& changes,
                                                                        double time = 0.0);
// What the renderer can be given as it is, without a new snapshot: transforms (as
// transformEdits()) and the values of lights' inputs that are a number or a vector of them
// (intensity, exposure, color, radius…), when nothing but the value changed. Nothing when
// any change needs a new snapshot: a resync, metadata, another prim's attribute (a material's
// input, a mesh's points), an array, a token or a bool.
struct LiveEdits {
    std::map<QString, std::array<double, 16>> transforms;
    AttributeEdits values;
};
std::optional<LiveEdits> liveEdits(const usdcc::usd::StageRefPtr& source, const usdcc::usd::StageChanges& changes,
                                   double time = 0.0);
}  // namespace usdcc::rtx
