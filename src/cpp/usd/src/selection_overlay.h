#pragma once

// The Outline and Wireframe selection styles (docs/VIEWPORT_SELECTION.md §3): a second,
// Storm-only Hydra engine draws the selection into a framebuffer of its own, and two
// shader passes turn that into lines over the viewport's frame. Private to
// HydraViewportWindow, which owns one per window while a line style is in use.

#include "usdcc/usd/hydra_viewport_window.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>
#include <pxr/usdImaging/usdImagingGL/renderParams.h>

#include <QColor>
#include <QSize>

#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

class QOpenGLShaderProgram;
class QOpenGLVertexArrayObject;

PXR_NAMESPACE_OPEN_SCOPE
class UsdImagingGLEngine;
PXR_NAMESPACE_CLOSE_SCOPE

namespace usdcc::usd {

class SelectionOverlay {
public:
    // Needs the viewport's GL context current, here and in every call below, the
    // destructor included: the engine and the GL objects are freed as it goes.
    SelectionOverlay();
    ~SelectionOverlay();
    SelectionOverlay(const SelectionOverlay&) = delete;
    SelectionOverlay& operator=(const SelectionOverlay&) = delete;

    struct Frame {
        PXR_NS::UsdStageRefPtr stage;
        std::vector<PXR_NS::SdfPath> selection;  // the prims selected, USD paths
        SelectionStyle style = SelectionStyle::Outline;  // Outline or Wireframe
        QColor color;
        double width = 2.0;  // the lines' width in device pixels
        PXR_NS::GfMatrix4d viewMatrix{}, projMatrix{};
        double nearClip = 0.1, farClip = 10000.0;  // of projMatrix, to compare depths
        QSize size;  // the viewport framebuffer's, in device pixels
        unsigned int targetFramebuffer = 0;  // drawn onto; holds Hydra's color and depth
        // The viewport's params: the overlay draws the geometry they do (purposes,
        // complexity, culling), in its own draw mode and colors.
        PXR_NS::UsdImagingGLRenderParams params;
        // Changes with every edit of `stage` (HydraViewportWindow::stageSerial()): the mask
        // is drawn again when it does.
        std::uint64_t stageSerial = 0;
        // Changes when prims of `stage` come, go or change composition
        // (HydraViewportWindow::namespaceSerial()): what the selection covers is worked out
        // again then.
        std::uint64_t namespaceSerial = 0;
    };
    // Draws the selection's lines onto `frame.targetFramebuffer`, which is bound again
    // afterwards. A stage other than the last one starts a new engine (Hydra populates
    // from one stage only). The mask (a second Storm frame) is only drawn again when what
    // it shows changed: the stage, its serial, the selection, the camera, the time, the
    // size, the style or the params' geometry. Otherwise only the two shader passes run,
    // against this frame's depth.
    void draw(const Frame& frame);

    // The collection the overlay engine renders for `selection`: the selected paths, and
    // the native instances' propagated prototypes when the selection is, holds or sits
    // inside a native instance (their geometry lives there, not under the instance).
    static std::vector<PXR_NS::SdfPath> renderRoots(const PXR_NS::UsdStageRefPtr& stage,
                                                    const std::vector<PXR_NS::SdfPath>& selection);

private:
    void ensureTargets(const QSize& size);
    void releaseTargets();
    bool ensurePrograms();
    void renderMask(const Frame& frame);
    void composite(const Frame& frame);
    // What the mask was last drawn for: equal, it is still right.
    struct MaskKey {
        PXR_NS::UsdStagePtr stage;
        std::uint64_t stageSerial = 0;
        std::vector<PXR_NS::SdfPath> selection;
        SelectionStyle style = SelectionStyle::Outline;
        PXR_NS::GfMatrix4d viewMatrix{}, projMatrix{};
        QSize size;
        double time = 0.0;
        bool defaultTime = true;
        float complexity = 1.0f;
        bool showGuides = false, showProxy = false, showRender = false;
        int cullStyle = 0;
        bool operator==(const MaskKey&) const = default;
    };
    static MaskKey maskKey(const Frame& frame);
    std::optional<MaskKey> m_maskKey;
    // The selection's prim_selection::highlightCover() and renderRoots() for it, and the
    // namespace serial and selection they were worked out for: renderRoots() walks every
    // prototype's instances.
    std::optional<std::pair<std::uint64_t, std::vector<PXR_NS::SdfPath>>> m_coverFor;
    std::vector<PXR_NS::SdfPath> m_cover;
    std::vector<PXR_NS::SdfPath> m_roots;

    std::unique_ptr<PXR_NS::UsdImagingGLEngine> m_engine;
    PXR_NS::UsdStageRefPtr m_stage;  // the one m_engine populated from
    std::vector<PXR_NS::SdfPath> m_selection;  // the cover m_engine has
    int m_failures = 0;  // draws in a row in which Hydra threw

    // The mask: the overlay engine's color (selected white, the rest black) and depth.
    unsigned int m_maskFbo = 0, m_maskColor = 0, m_maskDepth = 0;
    // A copy of the viewport's depth, to sample.
    unsigned int m_sceneDepthFbo = 0, m_sceneDepth = 0;
    // The first pass's result: the horizontal distances to the nearest line pixels.
    unsigned int m_rowsFbo = 0, m_rows = 0;
    QSize m_size;

    std::unique_ptr<QOpenGLShaderProgram> m_rowsProgram, m_compositeProgram;
    std::unique_ptr<QOpenGLVertexArrayObject> m_vao;
    bool m_programsFailed = false;
};

}  // namespace usdcc::usd
