#pragma once

// The scene of the selection outline's engine (docs/done/VIEWPORT_SELECTION.md §3): a filtering
// scene index that leaves a stage's geometry out, but for what the selection's mask draws. Storm
// syncs every piece of geometry in its render index, and uploads it to the GPU, whatever a render
// is limited to: without this the overlay engine holds a second copy of the whole stage. The meshes
// it keeps are without their normals and face-varying primvars, which the mask doesn't read.
// Private to SelectionOverlay.

#include <pxr/base/tf/token.h>
#include <pxr/imaging/hd/filteringSceneIndex.h>
#include <pxr/usd/sdf/path.h>

namespace usdcc::usd {

class SelectionSceneFilter : public PXR_NS::HdSingleInputFilteringSceneIndexBase {
public:
    using RefPtr = PXR_NS::TfRefPtr<SelectionSceneFilter>;
    // Keeps no geometry until setScope().
    static RefPtr New(const PXR_NS::HdSceneIndexBaseRefPtr& input);

    // The geometry kept.
    struct Scope {
        // What is at or under one of these.
        PXR_NS::SdfPathSet roots;
        // Of the native instances' propagated prototypes, the copies of these USD prototypes
        // ("__Prototype_1"), with the prototypes nested in them.
        PXR_NS::TfToken::Set prototypes;
        bool holds(const PXR_NS::SdfPath& path) const;
        bool operator==(const Scope&) const = default;
    };
    // Main thread, between frames. Hydra hears of the geometry that comes and goes: what it costs
    // follows the prims under the roots that changed, not the stage.
    void setScope(Scope scope);
    const Scope& scope() const { return m_scope; }

    PXR_NS::HdSceneIndexPrim GetPrim(const PXR_NS::SdfPath& primPath) const override;
    PXR_NS::SdfPathVector GetChildPrimPaths(const PXR_NS::SdfPath& primPath) const override;

    // Whether Hydra's prims of this type are drawn: its gprims, and what a later scene index of
    // Storm's makes gprims of (the implicit surfaces, tet meshes, NURBS).
    static bool isGeometry(const PXR_NS::TfToken& primType);
    // Where Hydra puts the native instances' prototypes: "/UsdNiPropagatedPrototypes".
    static const PXR_NS::SdfPath& propagatedPrototypes();

protected:
    explicit SelectionSceneFilter(const PXR_NS::HdSceneIndexBaseRefPtr& input);
    void _PrimsAdded(const PXR_NS::HdSceneIndexBase& sender,
                     const PXR_NS::HdSceneIndexObserver::AddedPrimEntries& entries) override;
    void _PrimsRemoved(const PXR_NS::HdSceneIndexBase& sender,
                       const PXR_NS::HdSceneIndexObserver::RemovedPrimEntries& entries) override;
    void _PrimsDirtied(const PXR_NS::HdSceneIndexBase& sender,
                       const PXR_NS::HdSceneIndexObserver::DirtiedPrimEntries& entries) override;

private:
    Scope m_scope;
};

}  // namespace usdcc::usd
