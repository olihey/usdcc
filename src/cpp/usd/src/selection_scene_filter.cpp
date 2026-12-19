#include "selection_scene_filter.h"

#include <pxr/imaging/hd/dataSource.h>
#include <pxr/imaging/hd/primvarSchema.h>
#include <pxr/imaging/hd/primvarsSchema.h>
#include <pxr/imaging/hd/sceneIndexPrimView.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/usdImaging/usdImaging/tokens.h>

#include <algorithm>
#include <iterator>
#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

namespace {
// A mesh's primvars without those the mask has no use for.
class MaskPrimvars final : public HdContainerDataSource {
public:
    HD_DECLARE_DATASOURCE(MaskPrimvars);

    TfTokenVector GetNames() override {
        TfTokenVector names = m_input->GetNames();
        names.erase(std::remove_if(names.begin(), names.end(), [this](const TfToken& name) { return leftOut(name); }), names.end());
        return names;
    }
    HdDataSourceBaseHandle Get(const TfToken& name) override { return leftOut(name) ? nullptr : m_input->Get(name); }

private:
    explicit MaskPrimvars(HdContainerDataSourceHandle input) : m_input(std::move(input)) {}

    // The mask is flat and unlit: no normals, and nothing per face corner but the opacity.
    // Storm keeps a copy of those for each mesh, also where it shares the points of equal ones.
    bool leftOut(const TfToken& name) const {
        if (name == HdTokens->normals) return true;
        if (name == HdTokens->points || name == HdTokens->displayOpacity) return false;
        const HdPrimvarSchema primvar(HdContainerDataSource::Cast(m_input->Get(name)));
        const HdTokenDataSourceHandle interpolation = primvar ? primvar.GetInterpolation() : nullptr;
        return interpolation && interpolation->GetTypedValue(0.0f) == HdPrimvarSchemaTokens->faceVarying;
    }

    HdContainerDataSourceHandle m_input;
};

// A mesh with MaskPrimvars for its primvars.
class MaskMesh final : public HdContainerDataSource {
public:
    HD_DECLARE_DATASOURCE(MaskMesh);

    TfTokenVector GetNames() override { return m_input->GetNames(); }
    HdDataSourceBaseHandle Get(const TfToken& name) override {
        HdDataSourceBaseHandle source = m_input->Get(name);
        if (name != HdPrimvarsSchemaTokens->primvars) return source;
        const HdContainerDataSourceHandle primvars = HdContainerDataSource::Cast(source);
        return primvars ? MaskPrimvars::New(primvars) : source;
    }

private:
    explicit MaskMesh(HdContainerDataSourceHandle input) : m_input(std::move(input)) {}

    HdContainerDataSourceHandle m_input;
};
}  // namespace

bool SelectionSceneFilter::isGeometry(const TfToken& primType) {
    return HdPrimTypeIsGprim(primType) || primType == HdPrimTypeTokens->cube || primType == HdPrimTypeTokens->sphere ||
           primType == HdPrimTypeTokens->cone || primType == HdPrimTypeTokens->cylinder ||
           primType == HdPrimTypeTokens->capsule || primType == HdPrimTypeTokens->plane ||
           primType == HdPrimTypeTokens->tetMesh || primType == HdPrimTypeTokens->nurbsPatch ||
           primType == HdPrimTypeTokens->nurbsCurves;
}

const SdfPath& SelectionSceneFilter::propagatedPrototypes() {
    static const SdfPath path = SdfPath::AbsoluteRootPath().AppendChild(UsdImagingTokens->niPropagatedPrototypesScope);
    return path;
}

bool SelectionSceneFilter::Scope::holds(const SdfPath& path) const {
    if (SdfPathFindLongestPrefix(roots, path) != roots.end()) return true;
    if (prototypes.empty() || !path.HasPrefix(propagatedPrototypes())) return false;
    // A copy of a prototype is under a prim of the prototype's name, a nested one's under that.
    for (SdfPath at = path; at.GetPathElementCount() > 1; at = at.GetParentPath()) {
        if (prototypes.count(at.GetNameToken())) return true;
    }
    return false;
}

SelectionSceneFilter::RefPtr SelectionSceneFilter::New(const HdSceneIndexBaseRefPtr& input) {
    return TfCreateRefPtr(new SelectionSceneFilter(input));
}

SelectionSceneFilter::SelectionSceneFilter(const HdSceneIndexBaseRefPtr& input) : HdSingleInputFilteringSceneIndexBase(input) {
    SetDisplayName("usdcc Selection Outline");
}

void SelectionSceneFilter::setScope(Scope scope) {
    if (scope == m_scope) return;
    // The scope first: Hydra may read prims as it hears of them.
    const Scope previous = std::exchange(m_scope, std::move(scope));
    if (!_IsObserved()) return;

    // Where what is kept can differ: under a root that came or went, and, with other
    // prototypes, where they are propagated.
    SdfPathVector changed;
    std::set_symmetric_difference(previous.roots.begin(), previous.roots.end(), m_scope.roots.begin(), m_scope.roots.end(),
                                  std::back_inserter(changed));
    if (previous.prototypes != m_scope.prototypes) changed.push_back(propagatedPrototypes());
    SdfPath::RemoveDescendentPaths(&changed);

    const HdSceneIndexBaseRefPtr& input = _GetInputSceneIndex();
    HdSceneIndexObserver::AddedPrimEntries entries;
    for (const SdfPath& root : changed) {
        for (const SdfPath& path : HdSceneIndexPrimView(input, root)) {
            const bool kept = m_scope.holds(path);
            if (kept == previous.holds(path)) continue;
            const TfToken type = input->GetPrim(path).primType;
            // A prim added again with another type takes the place of the one there.
            if (isGeometry(type)) entries.emplace_back(path, kept ? type : TfToken());
        }
    }
    if (!entries.empty()) _SendPrimsAdded(entries);
}

HdSceneIndexPrim SelectionSceneFilter::GetPrim(const SdfPath& primPath) const {
    HdSceneIndexPrim prim = _GetInputSceneIndex()->GetPrim(primPath);
    if (isGeometry(prim.primType) && !m_scope.holds(primPath)) return {TfToken(), nullptr};
    if (prim.primType == HdPrimTypeTokens->mesh && prim.dataSource) prim.dataSource = MaskMesh::New(prim.dataSource);
    return prim;
}

SdfPathVector SelectionSceneFilter::GetChildPrimPaths(const SdfPath& primPath) const {
    return _GetInputSceneIndex()->GetChildPrimPaths(primPath);
}

void SelectionSceneFilter::_PrimsAdded(const HdSceneIndexBase&, const HdSceneIndexObserver::AddedPrimEntries& entries) {
    if (!_IsObserved()) return;
    const auto leftOut = [this](const HdSceneIndexObserver::AddedPrimEntry& entry) {
        return isGeometry(entry.primType) && !m_scope.holds(entry.primPath);
    };
    if (std::none_of(entries.begin(), entries.end(), leftOut)) {
        _SendPrimsAdded(entries);
        return;
    }
    HdSceneIndexObserver::AddedPrimEntries filtered = entries;
    for (HdSceneIndexObserver::AddedPrimEntry& entry : filtered) {
        if (leftOut(entry)) entry.primType = TfToken();
    }
    _SendPrimsAdded(filtered);
}

void SelectionSceneFilter::_PrimsRemoved(const HdSceneIndexBase&, const HdSceneIndexObserver::RemovedPrimEntries& entries) {
    _SendPrimsRemoved(entries);
}

void SelectionSceneFilter::_PrimsDirtied(const HdSceneIndexBase&, const HdSceneIndexObserver::DirtiedPrimEntries& entries) {
    _SendPrimsDirtied(entries);
}

}  // namespace usdcc::usd
