#pragma once

// A filtering scene index that passes the scene on as it is, and has Storm read a prim's primvars
// again once its material may read others. Storm keeps only the primvars a prim's material names,
// and misses these changes, each of which would leave the prim drawn with 0 for its primvars:
//
//   - Curves and points that had no material bindings and have some: every one, once
//     HdsiSceneMaterialPruningSceneIndex gives the scene its materials back.
//   - Another material on a GeomSubset, which dirties only the topology of its mesh.
//   - A material edited to read a primvar it didn't, on anything but a mesh it is bound to directly.
//
// Bugs of OpenUSD's (26.11): with the pruning, UsdImagingGLEngine draws the same. It follows the
// pruning in a viewport's scene indices on Storm (viewport_hydra.cpp, SharedScene). Private to the
// viewport.

#include <pxr/imaging/hd/filteringSceneIndex.h>

#include <cstddef>
#include <map>
#include <optional>
#include <set>

namespace usdcc::usd {

class MaterialPrimvarsSceneIndex : public PXR_NS::HdSingleInputFilteringSceneIndexBase {
public:
    using RefPtr = PXR_NS::TfRefPtr<MaterialPrimvarsSceneIndex>;
    static RefPtr New(const PXR_NS::HdSceneIndexBaseRefPtr& input);

    PXR_NS::HdSceneIndexPrim GetPrim(const PXR_NS::SdfPath& primPath) const override;
    PXR_NS::SdfPathVector GetChildPrimPaths(const PXR_NS::SdfPath& primPath) const override;

protected:
    explicit MaterialPrimvarsSceneIndex(const PXR_NS::HdSceneIndexBaseRefPtr& input);
    void _PrimsAdded(const PXR_NS::HdSceneIndexBase& sender,
                     const PXR_NS::HdSceneIndexObserver::AddedPrimEntries& entries) override;
    void _PrimsRemoved(const PXR_NS::HdSceneIndexBase& sender,
                       const PXR_NS::HdSceneIndexObserver::RemovedPrimEntries& entries) override;
    void _PrimsDirtied(const PXR_NS::HdSceneIndexBase& sender,
                       const PXR_NS::HdSceneIndexObserver::DirtiedPrimEntries& entries) override;

private:
    // Whether the edited material at `path` may read other primvars than after its last edit. True
    // for the first one: what it read before that isn't known.
    bool readsOthers(const PXR_NS::SdfPath& path);
    // The GeomSubsets with one of `materials` bound to them, for any purpose.
    PXR_NS::SdfPathVector subsetsWith(const std::set<PXR_NS::SdfPath>& materials);

    // Only the scene's notices touch these, on the main thread.
    std::map<PXR_NS::SdfPath, std::size_t> m_networks;    // the edited materials' wordsHash()
    std::optional<std::set<PXR_NS::SdfPath>> m_subsets;  // the scene's GeomSubsets, once asked for
};

}  // namespace usdcc::usd
