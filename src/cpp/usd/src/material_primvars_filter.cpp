#include "material_primvars_filter.h"

#include <pxr/base/tf/hash.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/value.h>
#include <pxr/imaging/hd/dataSource.h>
#include <pxr/imaging/hd/dataSourceLocator.h>
#include <pxr/imaging/hd/materialBindingsSchema.h>
#include <pxr/imaging/hd/materialSchema.h>
#include <pxr/imaging/hd/primvarsSchema.h>
#include <pxr/imaging/hd/sceneIndexPrimView.h>
#include <pxr/imaging/hd/tokens.h>

#include <algorithm>
#include <functional>
#include <string>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {
namespace {

// A hash of the names and words in `source`: of a material, its nodes, their types, what they are
// connected to and their text inputs, a primvar's name among them. Its numbers are left out: they
// change at every step of a slider, and never what the material reads.
std::size_t wordsHash(const HdDataSourceBaseHandle& source) {
    std::size_t hash = 0;
    if (const HdContainerDataSourceHandle container = HdContainerDataSource::Cast(source)) {
        for (const TfToken& name : container->GetNames()) hash = TfHash::Combine(hash, name, wordsHash(container->Get(name)));
    } else if (const HdVectorDataSourceHandle vector = HdVectorDataSource::Cast(source)) {
        for (std::size_t i = 0; i < vector->GetNumElements(); ++i) hash = TfHash::Combine(hash, i, wordsHash(vector->GetElement(i)));
    } else if (const HdSampledDataSourceHandle sampled = HdSampledDataSource::Cast(source)) {
        const VtValue value = sampled->GetValue(0);
        if (value.IsHolding<TfToken>() || value.IsHolding<std::string>()) hash = value.GetHash();
    }
    return hash;
}

// Removes what `paths` has at `root` and under it; `pathOf` gives an element's path.
template <typename Paths, typename PathOf>
void eraseUnder(Paths& paths, const SdfPath& root, PathOf pathOf) {
    auto it = paths.lower_bound(root);
    while (it != paths.end() && std::invoke(pathOf, *it).HasPrefix(root)) it = paths.erase(it);
}

}  // namespace

MaterialPrimvarsSceneIndex::RefPtr MaterialPrimvarsSceneIndex::New(const HdSceneIndexBaseRefPtr& input) {
    return TfCreateRefPtr(new MaterialPrimvarsSceneIndex(input));
}

MaterialPrimvarsSceneIndex::MaterialPrimvarsSceneIndex(const HdSceneIndexBaseRefPtr& input)
    : HdSingleInputFilteringSceneIndexBase(input) {
    SetDisplayName("usdcc primvars of changed materials");
}

HdSceneIndexPrim MaterialPrimvarsSceneIndex::GetPrim(const SdfPath& primPath) const {
    return _GetInputSceneIndex()->GetPrim(primPath);
}

SdfPathVector MaterialPrimvarsSceneIndex::GetChildPrimPaths(const SdfPath& primPath) const {
    return _GetInputSceneIndex()->GetChildPrimPaths(primPath);
}

bool MaterialPrimvarsSceneIndex::readsOthers(const SdfPath& path) {
    const std::size_t hash = wordsHash(HdMaterialSchema::GetFromParent(_GetInputSceneIndex()->GetPrim(path).dataSource).GetContainer());
    const auto [it, first] = m_networks.try_emplace(path, hash);
    if (!first && it->second == hash) return false;
    it->second = hash;
    return true;
}

SdfPathVector MaterialPrimvarsSceneIndex::subsetsWith(const std::set<SdfPath>& materials) {
    const HdSceneIndexBaseRefPtr& input = _GetInputSceneIndex();
    if (!m_subsets) {
        m_subsets.emplace();
        for (const SdfPath& path : HdSceneIndexPrimView(input)) {
            if (input->GetPrim(path).primType == HdPrimTypeTokens->geomSubset) m_subsets->insert(path);
        }
    }
    SdfPathVector found;
    for (const SdfPath& subset : *m_subsets) {
        const HdContainerDataSourceHandle bindings = HdMaterialBindingsSchema::GetFromParent(input->GetPrim(subset).dataSource).GetContainer();
        if (!bindings) continue;
        const TfTokenVector purposes = bindings->GetNames();
        if (std::ranges::any_of(purposes, [&](const TfToken& purpose) {
                const HdPathDataSourceHandle path = HdMaterialBindingsSchema(bindings).GetMaterialBinding(purpose).GetPath();
                return path && materials.contains(path->GetTypedValue(0));
            })) {
            found.push_back(subset);
        }
    }
    return found;
}

void MaterialPrimvarsSceneIndex::_PrimsAdded(const HdSceneIndexBase&, const HdSceneIndexObserver::AddedPrimEntries& entries) {
    for (const HdSceneIndexObserver::AddedPrimEntry& entry : entries) {
        m_networks.erase(entry.primPath);
        if (!m_subsets) continue;
        if (entry.primType == HdPrimTypeTokens->geomSubset) {
            m_subsets->insert(entry.primPath);
        } else {
            m_subsets->erase(entry.primPath);  // a prim's type can change
        }
    }
    _SendPrimsAdded(entries);
}

void MaterialPrimvarsSceneIndex::_PrimsRemoved(const HdSceneIndexBase&, const HdSceneIndexObserver::RemovedPrimEntries& entries) {
    for (const HdSceneIndexObserver::RemovedPrimEntry& entry : entries) {
        eraseUnder(m_networks, entry.primPath, &decltype(m_networks)::value_type::first);
        if (m_subsets) eraseUnder(*m_subsets, entry.primPath, std::identity());
    }
    _SendPrimsRemoved(entries);
}

void MaterialPrimvarsSceneIndex::_PrimsDirtied(const HdSceneIndexBase&, const HdSceneIndexObserver::DirtiedPrimEntries& entries) {
    const HdDataSourceLocator& bindings = HdMaterialBindingsSchema::GetDefaultLocator();
    const HdDataSourceLocator& material = HdMaterialSchema::GetDefaultLocator();
    const HdDataSourceLocator& primvars = HdPrimvarsSchema::GetDefaultLocator();
    const auto concerns = [&](const HdSceneIndexObserver::DirtiedPrimEntry& entry) {
        return entry.dirtyLocators.Intersects(bindings) || entry.dirtyLocators.Intersects(material);
    };
    // Most edits are of neither, and go on without a copy.
    if (std::ranges::none_of(entries, concerns)) {
        _SendPrimsDirtied(entries);
        return;
    }
    HdSceneIndexObserver::DirtiedPrimEntries out = entries;
    SdfPathVector subsets;
    std::set<SdfPath> materials;
    for (HdSceneIndexObserver::DirtiedPrimEntry& entry : out) {
        if (!concerns(entry)) continue;
        const TfToken type = _GetInputSceneIndex()->GetPrim(entry.primPath).primType;
        if (type == HdPrimTypeTokens->material) {
            if (!readsOthers(entry.primPath)) continue;
            // Storm dirties the primvars of a prim with those of the material bound to it
            // (HdsiMaterialPrimvarTransferSceneIndex).
            entry.dirtyLocators.insert(primvars);
            materials.insert(entry.primPath);
        } else if (entry.dirtyLocators.Intersects(bindings)) {
            entry.dirtyLocators.insert(primvars);
            if (type == HdPrimTypeTokens->geomSubset) subsets.push_back(entry.primPath);
        }
    }
    if (!materials.empty()) {
        const SdfPathVector more = subsetsWith(materials);
        subsets.insert(subsets.end(), more.begin(), more.end());
    }
    std::set<SdfPath> meshes;
    for (const SdfPath& subset : subsets) meshes.insert(subset.GetParentPath());
    for (const SdfPath& mesh : meshes) out.emplace_back(mesh, HdDataSourceLocatorSet{primvars});
    _SendPrimsDirtied(out);
}

}  // namespace usdcc::usd
