// What the viewport gives Hydra for a selection (#212): prim_selection::highlightCover(),
// the fewest paths Hydra highlights the same, checked against Hydra's own selection (the
// rprims, and which of their instances) and the selection outline's render roots, for
// instances, their proxies, nested instances, a point instancer and partial selections.
// And what the outline's engine holds of the stage for it (SelectionSceneFilter,
// docs/done/VIEWPORT_SELECTION.md §3): the geometry its mask draws, and no other.
#include "test_harness.h"

#include "usdcc/usd/prim_selection.h"

#include "../src/cpp/usd/src/selection_overlay.h"
#include "../src/cpp/usd/src/selection_scene_filter.h"

#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/types.h>
#include <pxr/imaging/hd/primvarsSchema.h>
#include <pxr/imaging/hd/sceneIndexObserver.h>
#include <pxr/imaging/hd/sceneIndexPrimView.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/selection.h>
#include <pxr/imaging/hdx/selectionSceneIndexObserver.h>
#include <pxr/usd/kind/registry.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/modelAPI.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/gprim.h>
#include <pxr/usd/usdGeom/modelAPI.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/pointInstancer.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/subset.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usdImaging/usdImaging/sceneIndices.h>
#include <pxr/usdImaging/usdImaging/selectionSceneIndex.h>
#include <pxr/usdImaging/usdImaging/stageSceneIndex.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace prim_selection = usdcc::usd::prim_selection;
using usdcc::usd::SelectionOverlay;
using usdcc::usd::SelectionSceneFilter;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {

// /Prototypes/Prop (a class): three Cubes and a Group of two more. /World/Props: six
// instances of it. /Prototypes/Outer holds two instances of Prop and a Cube of its own;
// /World/Outers: three instances of Outer (instances in instances). /World/Other: two
// Cubes, not instanced. /World/Scatter: a PointInstancer of /World/Scatter/Protos' Cube
// and Sphere. /World/Shape: a Mesh with two face GeomSubsets, top (faces 0 and 1) and rest
// (2, 3 and 1 again), and a point one, corners. /World/Card: a component drawn
// as cards, holding a Cube.
UsdStageRefPtr scene() {
    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    const auto define = [&](const char* path, const char* type) { return stage->DefinePrim(SdfPath(path), TfToken(type)); };
    stage->CreateClassPrim(SdfPath("/Prototypes"));
    UsdPrim prop = stage->CreateClassPrim(SdfPath("/Prototypes/Prop"));
    prop.SetTypeName(TfToken("Xform"));
    for (const char* part : {"/Prototypes/Prop/a", "/Prototypes/Prop/b", "/Prototypes/Prop/c"}) define(part, "Cube");
    define("/Prototypes/Prop/Group", "Xform");
    define("/Prototypes/Prop/Group/d", "Cube");
    define("/Prototypes/Prop/Group/e", "Sphere");
    UsdPrim outer = stage->CreateClassPrim(SdfPath("/Prototypes/Outer"));
    outer.SetTypeName(TfToken("Xform"));
    for (const char* inner : {"/Prototypes/Outer/in0", "/Prototypes/Outer/in1"}) {
        UsdPrim prim = define(inner, "Xform");
        prim.GetReferences().AddInternalReference(SdfPath("/Prototypes/Prop"));
        prim.SetInstanceable(true);
    }
    define("/Prototypes/Outer/own", "Cube");

    define("/World", "Xform");
    define("/World/Props", "Xform");
    for (int i = 0; i < 6; ++i) {
        UsdPrim prim = define(("/World/Props/prop" + std::to_string(i)).c_str(), "Xform");
        prim.GetReferences().AddInternalReference(SdfPath("/Prototypes/Prop"));
        prim.SetInstanceable(true);
    }
    define("/World/Outers", "Xform");
    for (int i = 0; i < 3; ++i) {
        UsdPrim prim = define(("/World/Outers/outer" + std::to_string(i)).c_str(), "Xform");
        prim.GetReferences().AddInternalReference(SdfPath("/Prototypes/Outer"));
        prim.SetInstanceable(true);
    }
    define("/World/Other", "Xform");
    define("/World/Other/one", "Cube");
    define("/World/Other/two", "Cube");

    UsdGeomPointInstancer scatter = UsdGeomPointInstancer::Define(stage, SdfPath("/World/Scatter"));
    define("/World/Scatter/Protos", "Scope");
    define("/World/Scatter/Protos/cube", "Cube");
    define("/World/Scatter/Protos/ball", "Sphere");
    scatter.CreatePrototypesRel().SetTargets({SdfPath("/World/Scatter/Protos/cube"), SdfPath("/World/Scatter/Protos/ball")});
    scatter.CreatePositionsAttr(VtValue(VtVec3fArray{GfVec3f(0.0f), GfVec3f(2.0f), GfVec3f(4.0f)}));
    scatter.CreateProtoIndicesAttr(VtValue(VtIntArray{0, 1, 0}));

    define("/World/Shape", "Mesh");
    const auto subset = [&](const char* path, const TfToken& type, const VtIntArray& indices) {
        UsdGeomSubset made = UsdGeomSubset::Define(stage, SdfPath(path));
        made.CreateElementTypeAttr(VtValue(type));
        made.CreateIndicesAttr(VtValue(indices));
    };
    subset("/World/Shape/top", UsdGeomTokens->face, VtIntArray{0, 1});
    subset("/World/Shape/rest", UsdGeomTokens->face, VtIntArray{2, 3, 1});
    subset("/World/Shape/corners", UsdGeomTokens->point, VtIntArray{0});

    UsdPrim card = define("/World/Card", "Xform");
    UsdModelAPI(card).SetKind(KindTokens->component);
    UsdGeomModelAPI cardModel = UsdGeomModelAPI::Apply(card);
    cardModel.CreateModelDrawModeAttr(VtValue(UsdGeomTokens->cards));
    cardModel.CreateModelApplyDrawModeAttr(VtValue(true));
    define("/World/Card/cube", "Cube");
    return stage;
}

std::vector<SdfPath> paths(std::initializer_list<const char*> strings) {
    std::vector<SdfPath> result;
    for (const char* text : strings) result.emplace_back(text);
    return result;
}

std::string joined(const std::vector<SdfPath>& list) {
    std::string text;
    for (const SdfPath& path : list) text += (text.empty() ? "" : " ") + path.GetString();
    return text;
}

// The prims the Outliner lists (Select All), those `keep` says yes to.
template <class Keep>
std::vector<SdfPath> primsWhere(const UsdStageRefPtr& stage, Keep keep) {
    std::vector<SdfPath> result;
    for (const UsdPrim& prim : UsdPrimRange(stage->GetPseudoRoot(), UsdTraverseInstanceProxies(UsdPrimAllPrimsPredicate))) {
        if (!prim.IsPseudoRoot() && keep(prim)) result.push_back(prim.GetPath());
    }
    return result;
}

// Hydra's selection: per rprim, whether it is selected as a whole, and which instance ids.
using Highlight = std::map<SdfPath, std::pair<bool, std::set<int>>>;

struct Imaging {
    explicit Imaging(const UsdStageRefPtr& stage) {
        UsdImagingCreateSceneIndicesInfo info;
        info.stage = stage;
        indices = UsdImagingCreateSceneIndices(info);
        indices.stageSceneIndex->SetTime(UsdTimeCode::Default());
        indices.stageSceneIndex->ApplyPendingUpdates();
    }

    // What the engine's SetSelected(selection) asks Hydra to highlight.
    Highlight highlight(const std::vector<SdfPath>& selection) const {
        indices.selectionSceneIndex->ClearSelection();
        HdxSelectionSceneIndexObserver observer;
        observer.SetSceneIndex(indices.finalSceneIndex);
        for (const SdfPath& path : selection) indices.selectionSceneIndex->AddSelection(path);
        Highlight result;
        const HdSelectionSharedPtr selected = observer.GetSelection();
        for (const SdfPath& path : selected->GetAllSelectedPrimPaths()) {
            const HdSelection::PrimSelectionState* state = selected->GetPrimSelectionState(HdSelection::HighlightModeSelect, path);
            if (!state) continue;
            auto& [whole, instances] = result[path];
            whole = whole || state->fullySelected;
            for (const VtIntArray& ids : state->instanceIndices) instances.insert(ids.begin(), ids.end());
        }
        return result;
    }

    // The rprims a render of `roots` (the outline's mask) draws.
    std::set<SdfPath> drawn(const std::vector<SdfPath>& roots) const {
        std::set<SdfPath> result;
        for (const SdfPath& path : HdSceneIndexPrimView(indices.finalSceneIndex)) {
            const TfToken type = indices.finalSceneIndex->GetPrim(path).primType;
            if (!HdPrimTypeIsGprim(type) && type != HdPrimTypeTokens->model) continue;
            if (std::any_of(roots.begin(), roots.end(), [&](const SdfPath& root) { return path.HasPrefix(root); })) {
                result.insert(path);
            }
        }
        return result;
    }

    UsdImagingSceneIndices indices;
};

// The geometry a scene has for Hydra to draw.
std::set<SdfPath> geometry(const HdSceneIndexBaseRefPtr& sceneIndex) {
    std::set<SdfPath> result;
    for (const SdfPath& path : HdSceneIndexPrimView(sceneIndex)) {
        if (SelectionSceneFilter::isGeometry(sceneIndex->GetPrim(path).primType)) result.insert(path);
    }
    return result;
}

// What a scene tells Hydra to add: the prims that come, and those that go (added with no type).
struct Added : HdSceneIndexObserver {
    void PrimsAdded(const HdSceneIndexBase&, const AddedPrimEntries& entries) override {
        for (const AddedPrimEntry& entry : entries) (entry.primType.IsEmpty() ? gone : come).insert(entry.primPath);
    }
    void PrimsRemoved(const HdSceneIndexBase&, const RemovedPrimEntries&) override {}
    void PrimsDirtied(const HdSceneIndexBase&, const DirtiedPrimEntries&) override {}
    void PrimsRenamed(const HdSceneIndexBase&, const RenamedPrimEntries&) override {}
    void clear() {
        come.clear();
        gone.clear();
    }
    std::set<SdfPath> come, gone;
};

bool anyEndsWith(const std::set<SdfPath>& set, const char* name) {
    return std::any_of(set.begin(), set.end(), [name](const SdfPath& path) { return path.GetName() == name; });
}

}  // namespace

// The rules, path by path: an ancestor stands in for what's under it, a parent for all of
// its children (an instance for its proxies), but not one that draws on its own.
USDCC_TEST(selection_cover_rules) {
    const UsdStageRefPtr stage = scene();
    const auto cover = [&](std::initializer_list<const char*> selection) {
        return joined(prim_selection::highlightCover(stage, paths(selection)));
    };
    CHECK(cover({}).empty() && prim_selection::highlightCover(UsdStageRefPtr(), paths({"/World"})).empty(), "nothing");
    CHECK(cover({"/World/Other/one", "/World/Props", "/World/Props/prop1", "/World/Props/prop1/a"}) == "/World/Other/one /World/Props",
          "under a selected prim: left out");
    CHECK(cover({"/World/Other/one", "/World/Other/two"}) == "/World/Other", "all the children: their parent");
    CHECK(cover({"/World/Other/two"}) == "/World/Other/two", "some: as they are");
    CHECK(cover({"/World/Props/prop2/a", "/World/Props/prop2/b", "/World/Props/prop2/c", "/World/Props/prop2/Group/d",
                 "/World/Props/prop2/Group/e"}) == "/World/Props/prop2",
          "all of an instance's proxies, nested ones too: the instance");
    CHECK(cover({"/World/Props/prop2/a", "/World/Props/prop2/Group/d", "/World/Props/prop2/Group/e"}) ==
              "/World/Props/prop2/Group /World/Props/prop2/a",
          "a proxy group whose children are all selected: the group; the rest as they are");
    CHECK(cover({"/World/Outers/outer1/in0", "/World/Outers/outer1/in1"}) == "/World/Outers/outer1/in0 /World/Outers/outer1/in1",
          "instances in an instance, without its own Cube: as they are");
    CHECK(cover({"/World/Outers/outer1/in0", "/World/Outers/outer1/in1", "/World/Outers/outer1/own"}) == "/World/Outers/outer1",
          "with it: the outer instance");
    CHECK(cover({"/World/Shape/top", "/World/Shape/rest"}) == "/World/Shape/rest /World/Shape/top",
          "a Mesh's subsets: not the Mesh, which draws faces of no subset too");
    CHECK(cover({"/World/Scatter/Protos"}) == "/World/Scatter/Protos", "a PointInstancer's prototypes: not the instancer");
    CHECK(cover({"/World/Card/cube"}) == "/World/Card/cube", "a model drawn as cards: not the model, whose card is its own");
    CHECK(cover({"/World/Other/one", "/World/Other/two", "/World/Other/gone"}) == "/World/Other",
          "a path with no prim: left out");
    const std::vector<SdfPath> everything = primsWhere(stage, [](const UsdPrim&) { return true; });
    CHECK(joined(prim_selection::highlightCover(stage, everything)) == "/",
          "Select All: the root (all its children, the classes too, are selected)");
}

// The point: Hydra highlights the same rprims and instances for the cover as for the
// selection, and the outline's render roots reach the same prims.
USDCC_TEST(selection_cover_highlights_the_same) {
    const UsdStageRefPtr stage = scene();
    const Imaging imaging(stage);
    struct Case {
        const char* what;
        std::vector<SdfPath> selection;
        std::size_t most;  // paths the cover may have
    };
    const std::vector<Case> cases = {
        {"Select All", primsWhere(stage, [](const UsdPrim&) { return true; }), 1},
        // And the instances in /Prototypes/Outer, a class, which Hydra doesn't draw.
        {"every proxy of every instance", primsWhere(stage, [](const UsdPrim& prim) { return prim.IsInstanceProxy(); }), 4},
        {"every instance", primsWhere(stage, [](const UsdPrim& prim) { return prim.IsInstance(); }), 4},
        {"every gprim (By Type)",
         primsWhere(stage, [](const UsdPrim& prim) { return prim.IsA<UsdGeomGprim>() && prim.GetPath() != SdfPath("/World/Shape"); }),
         8},
        {"the proxies of half the instances",
         primsWhere(stage,
                    [](const UsdPrim& prim) {
                        const std::string path = prim.GetPath().GetString();
                        return prim.IsInstanceProxy() && (path.find("prop0/") != std::string::npos ||
                                                          path.find("prop1/") != std::string::npos ||
                                                          path.find("prop2/") != std::string::npos);
                    }),
         3},
        {"two proxies of one instance", paths({"/World/Props/prop4/a", "/World/Props/prop4/Group/e"}), 2},
        {"proxies inside instances inside instances",
         primsWhere(stage,
                    [](const UsdPrim& prim) {
                        return prim.IsInstanceProxy() && prim.GetPath().HasPrefix(SdfPath("/World/Outers/outer2/in1"));
                    }),
         1},
        {"a nested instance, its parts, and a part of another",
         paths({"/World/Outers/outer0/in0", "/World/Outers/outer0/in0/a", "/World/Outers/outer0/in0/Group/d",
                "/World/Outers/outer1/in1/b"}),
         2},
        {"a prim and some of what's under it", paths({"/World/Other", "/World/Other/one", "/World/Props/prop3/c"}), 2},
        {"the point instancer's prototypes", paths({"/World/Scatter/Protos/cube", "/World/Scatter/Protos/ball"}), 1},
        {"one point-instancer prototype", paths({"/World/Scatter/Protos/ball"}), 1},
        {"a Mesh's subsets", paths({"/World/Shape/top", "/World/Shape/rest"}), 2},
        {"inside a model drawn as cards (not drawn itself)", paths({"/World/Card/cube", "/World/Other/one"}), 2},
    };
    for (const Case& each : cases) {
        const std::vector<SdfPath> cover = prim_selection::highlightCover(stage, each.selection);
        const std::string label = std::string(each.what) + " (" + std::to_string(each.selection.size()) + " paths, cover: " +
                                  joined(cover) + ")";
        CHECK(!each.selection.empty() && cover.size() <= each.most, "%s: fewer paths", label.c_str());
        const Highlight selected = imaging.highlight(each.selection);
        // Subsets are highlighted through their faces (selection_subset_faces).
        CHECK(!selected.empty() || !prim_selection::subsetFaces(stage, each.selection, UsdTimeCode::Default()).empty(),
              "%s: Hydra highlights something", label.c_str());
        CHECK(imaging.highlight(cover) == selected, "%s: the same rprims and instances", label.c_str());
        CHECK(imaging.drawn(SelectionOverlay::renderRoots(stage, cover)) ==
                  imaging.drawn(SelectionOverlay::renderRoots(stage, each.selection)),
              "%s: the outline's mask draws the same", label.c_str());
    }
}

// The outline's engine holds, of the stage's geometry, what Hydra highlights for the selection
// and nothing its mask doesn't draw: not a second copy of the stage.
USDCC_TEST(selection_scene_filter_keeps_the_masks_geometry) {
    const UsdStageRefPtr stage = scene();
    const Imaging imaging(stage);
    const HdSceneIndexBaseRefPtr input = imaging.indices.finalSceneIndex;
    const SelectionSceneFilter::RefPtr filter = SelectionSceneFilter::New(input);
    const std::set<SdfPath> all = geometry(input);
    CHECK(all.size() > 10 && geometry(filter).empty(), "before a selection: none of the stage's %zu pieces", all.size());

    const auto kept = [&](const std::vector<SdfPath>& selection) {
        filter->setScope(SelectionOverlay::maskScope(stage, prim_selection::highlightCover(stage, selection)));
        return geometry(filter);
    };
    CHECK(kept(paths({"/World/Other/one"})) == std::set<SdfPath>{SdfPath("/World/Other/one")}, "a prim: its geometry alone");
    const std::set<SdfPath> scatter = kept(paths({"/World/Scatter"}));
    CHECK(scatter.size() == 2 &&
              std::all_of(scatter.begin(), scatter.end(), [](const SdfPath& path) { return path.HasPrefix(SdfPath("/World/Scatter/Protos")); }),
          "a point instancer: its two prototypes");
    CHECK(kept(primsWhere(stage, [](const UsdPrim&) { return true; })) == all, "Select All: all of it");

    const std::set<SdfPath> prop = kept(paths({"/World/Props/prop1"}));
    CHECK(anyEndsWith(prop, "a") && anyEndsWith(prop, "e") && !anyEndsWith(prop, "own") && !anyEndsWith(prop, "one") &&
              std::all_of(prop.begin(), prop.end(),
                          [](const SdfPath& path) { return path.HasPrefix(SelectionSceneFilter::propagatedPrototypes()); }),
          "an instance: its prototype's copies, not another prototype's Cube");
    const std::set<SdfPath> outer = kept(paths({"/World/Outers/outer1/in0/a"}));
    CHECK(anyEndsWith(outer, "a") && anyEndsWith(outer, "own") && !anyEndsWith(outer, "one") && outer.size() < all.size(),
          "a proxy in an instance in an instance: the outermost one's prototype, with the nested one in it");
    CHECK(kept(paths({"/World/Props"})) == prop, "a prim with instances under it: their prototype");

    const std::vector<std::vector<SdfPath>> selections = {
        primsWhere(stage, [](const UsdPrim& prim) { return prim.IsInstanceProxy(); }),
        primsWhere(stage, [](const UsdPrim& prim) { return prim.IsInstance(); }),
        primsWhere(stage, [](const UsdPrim& prim) { return prim.IsA<UsdGeomGprim>(); }),
        paths({"/World/Props/prop4/a", "/World/Props/prop4/Group/e"}),
        paths({"/World/Outers/outer2/in1"}),
        paths({"/World/Outers/outer0/in0", "/World/Outers/outer1/in1/b", "/World/Other"}),
        paths({"/World/Other", "/World/Props/prop3/c"}),
        paths({"/World/Scatter/Protos/ball"}),
        paths({"/World/Card", "/World/Shape"}),
        paths({"/World"}),
    };
    for (const std::vector<SdfPath>& selection : selections) {
        const std::vector<SdfPath> cover = prim_selection::highlightCover(stage, selection);
        const std::string label = joined(cover);
        const std::set<SdfPath> held = kept(selection);
        std::size_t highlighted = 0, missing = 0;
        for (const auto& [path, state] : imaging.highlight(cover)) {
            if (!all.count(path)) continue;  // a prim that isn't drawn
            ++highlighted;
            if (!held.count(path)) ++missing;
        }
        CHECK(highlighted > 0 && missing == 0, "%s: all %zu pieces Hydra highlights (%zu missing)", label.c_str(), highlighted, missing);
        const std::vector<SdfPath> roots = SelectionOverlay::renderRoots(stage, cover);
        CHECK(std::all_of(held.begin(), held.end(),
                          [&roots](const SdfPath& path) {
                              return std::any_of(roots.begin(), roots.end(), [&path](const SdfPath& root) { return path.HasPrefix(root); });
                          }),
              "%s: nothing the mask doesn't draw", label.c_str());
    }
}

// The meshes it keeps are without what the mask doesn't read and Storm would upload for each:
// their normals and what they have per face corner.
USDCC_TEST(selection_scene_filter_leaves_out_primvars) {
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    const UsdGeomMesh mesh = UsdGeomMesh::Define(stage, SdfPath("/Mesh"));
    mesh.CreatePointsAttr(VtValue(VtVec3fArray{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}));
    mesh.CreateFaceVertexCountsAttr(VtValue(VtIntArray{3}));
    mesh.CreateFaceVertexIndicesAttr(VtValue(VtIntArray{0, 1, 2}));
    mesh.CreateNormalsAttr(VtValue(VtVec3fArray(3, GfVec3f(0, 0, 1))));
    const UsdGeomPrimvarsAPI primvars(mesh);
    const auto author = [&primvars](const char* name, const TfToken& interpolation, std::size_t count) {
        primvars.CreatePrimvar(TfToken(name), SdfValueTypeNames->FloatArray, interpolation).Set(VtFloatArray(count, 0.5f));
    };
    author("corner", UsdGeomTokens->faceVarying, 3);
    author("point", UsdGeomTokens->vertex, 3);
    author("displayOpacity", UsdGeomTokens->faceVarying, 3);

    const Imaging imaging(stage);
    const HdSceneIndexBaseRefPtr input = imaging.indices.finalSceneIndex;
    const SelectionSceneFilter::RefPtr filter = SelectionSceneFilter::New(input);
    filter->setScope(SelectionOverlay::maskScope(stage, paths({"/Mesh"})));
    const auto names = [](const HdSceneIndexBaseRefPtr& sceneIndex) {
        const TfTokenVector list = HdPrimvarsSchema::GetFromParent(sceneIndex->GetPrim(SdfPath("/Mesh")).dataSource).GetPrimvarNames();
        return std::set<TfToken>(list.begin(), list.end());
    };
    std::set<TfToken> expected = names(input);
    CHECK(expected.erase(HdTokens->normals) == 1 && expected.erase(TfToken("corner")) == 1, "the stage's mesh has both");
    CHECK(expected.count(HdTokens->points) && expected.count(TfToken("point")) && expected.count(HdTokens->displayOpacity),
          "and the points, a primvar per point and an opacity per corner");
    CHECK(names(filter) == expected, "the mask's: all but the normals and the primvar per corner");
    const HdPrimvarsSchema kept = HdPrimvarsSchema::GetFromParent(filter->GetPrim(SdfPath("/Mesh")).dataSource);
    CHECK(!kept.GetPrimvar(HdTokens->normals) && !kept.GetPrimvar(TfToken("corner")) && kept.GetPrimvar(HdTokens->points),
          "asked for by name too");
}

// A selection change tells Hydra of the geometry that comes and goes, and of no other.
USDCC_TEST(selection_scene_filter_tells_hydra_what_changed) {
    const UsdStageRefPtr stage = scene();
    const Imaging imaging(stage);
    const SelectionSceneFilter::RefPtr filter = SelectionSceneFilter::New(imaging.indices.finalSceneIndex);
    Added added;
    filter->AddObserver(HdSceneIndexObserverPtr(&added));
    const auto select = [&](std::initializer_list<const char*> selection) {
        added.clear();
        filter->setScope(SelectionOverlay::maskScope(stage, paths(selection)));
    };
    const auto set = [](std::initializer_list<const char*> list) {
        std::set<SdfPath> result;
        for (const char* text : list) result.emplace(text);
        return result;
    };

    select({"/World/Other"});
    CHECK(added.come == set({"/World/Other/one", "/World/Other/two"}) && added.gone.empty(), "the first: its geometry comes");
    select({"/World/Other/two", "/World/Shape"});
    CHECK(added.come == set({"/World/Shape"}) && added.gone == set({"/World/Other/one"}),
          "another: what it adds comes, what it drops goes, what stays isn't told again");
    select({"/World/Other/two", "/World/Shape"});
    CHECK(added.come.empty() && added.gone.empty(), "the same again: nothing");
    select({"/World/Props/prop0"});
    CHECK(!added.come.empty() && added.gone == set({"/World/Other/two", "/World/Shape"}) &&
              std::all_of(added.come.begin(), added.come.end(),
                          [](const SdfPath& path) { return path.HasPrefix(SelectionSceneFilter::propagatedPrototypes()); }),
          "an instance: its prototype's copies come");
    const std::set<SdfPath> copies = added.come;
    select({});
    CHECK(added.come.empty() && added.gone == copies, "nothing selected: they go");
    filter->RemoveObserver(HdSceneIndexObserverPtr(&added));
}

// What a viewport highlights for selected GeomSubsets, which Hydra's selection scene index
// doesn't mark: their faces, by mesh.
USDCC_TEST(selection_subset_faces) {
    const UsdStageRefPtr stage = scene();
    const auto faces = [&stage](std::initializer_list<const char*> selection) {
        return prim_selection::subsetFaces(stage, paths(selection), UsdTimeCode::Default());
    };
    using Faces = std::map<SdfPath, VtIntArray>;
    CHECK(faces({"/World/Shape/top"}) == (Faces{{SdfPath("/World/Shape"), VtIntArray{0, 1}}}), "a subset's faces, on its mesh");
    CHECK(faces({"/World/Shape/rest", "/World/Shape/top"}) == (Faces{{SdfPath("/World/Shape"), VtIntArray{0, 1, 2, 3}}}),
          "two subsets' together, sorted, each face once");
    CHECK(faces({"/World/Shape/corners"}).empty(), "not a subset of points");
    CHECK(faces({"/World/Shape", "/World/Other/one", "/World/Nowhere"}).empty(), "nothing for what isn't a subset");
    CHECK(SelectionOverlay::renderRoots(stage, paths({"/World/Shape/top"})) == paths({"/World/Shape"}),
          "the outline's mask draws its mesh, with those faces selected");
    CHECK(SelectionOverlay::renderRoots(stage, paths({"/World/Shape/corners"})) == paths({"/World/Shape/corners"}),
          "not for a subset of points");
}

// Which pixels of a renderer's frame show something selected (docs/done/VIEWPORT_SELECTION.md
// §3), from Hydra's selection offsets as HdxSelectionTracker lays them out: a prim, one of its
// instances, or one of its faces.
USDCC_TEST(selected_pixels_from_a_renderers_ids) {
    using usdcc::usd::SelectedPixels;
    using usdcc::usd::selectedPixelsOf;
    // Two modes, the first's entries from 3: the prims 5 to 8. 5 is selected, 6 isn't, of 7
    // the second of its instances 1 to 3 (at 9), of 8 the first of its faces 10 and 11 (at 15).
    const VtIntArray offsets{2, 3, 0, 5, 9, 1, 0, 9 << 1, 15 << 1, 3, 1, 4, 0, 1, 0, 0, 10, 12, 1, 0};
    const std::vector<std::int32_t> prims{5, 6, -1, 9, 7, 7, 7, 8, 8, 8, 5, 4};
    const std::vector<std::int32_t> instances{-1, -1, -1, -1, 2, 1, 7, 0, 0, 0, 3, -1};
    const std::vector<std::int32_t> elements{0, 0, -1, 0, 0, 0, 0, 10, 11, -1, 99, 0};
    const SelectedPixels pixels = selectedPixelsOf(offsets, prims.data(), instances.data(), elements.data(), 4, 3);
    const auto shown = [&pixels](std::initializer_list<int> which) {
        std::vector<std::uint8_t> expected(12, 0);
        for (int at : which) expected[static_cast<std::size_t>(at)] = 255;
        return pixels.shown == expected;
    };
    CHECK(pixels.width == 4 && pixels.height == 3, "of the frame's size");
    CHECK(shown({0, 4, 7, 10}), "a selected prim whatever else, the selected instance and the selected face alone");

    const SelectedPixels plain = selectedPixelsOf(offsets, prims.data(), nullptr, nullptr, 4, 3);
    CHECK(plain.shown[0] == 255 && plain.shown[10] == 255 && plain.shown[4] == 0 && plain.shown[7] == 0,
          "without instance and face ids, the prims selected whole only");

    const std::vector<std::int32_t> others{6, 4, -1, 9};
    CHECK(selectedPixelsOf(offsets, others.data(), nullptr, nullptr, 4, 1).shown.empty(), "none where no pixel shows any");
    CHECK(selectedPixelsOf(VtIntArray{2, 0, 0, 0, 0, 0, 0, 0}, prims.data(), nullptr, nullptr, 4, 3).shown.empty(),
          "nor without a selection");
    CHECK(selectedPixelsOf(offsets, nullptr, nullptr, nullptr, 4, 3).shown.empty(), "nor without ids");
    // Offsets that point outside themselves select nothing.
    CHECK(selectedPixelsOf(VtIntArray{2, 40, 0}, prims.data(), nullptr, nullptr, 4, 3).shown.empty(), "entries past the end");
    const VtIntArray cut{2, 3, 0, 5, 9, 1, 0, 9 << 1};
    const SelectedPixels some = selectedPixelsOf(cut, prims.data(), instances.data(), elements.data(), 4, 3);
    CHECK(some.shown.size() == 12 && some.shown[0] == 255 && some.shown[4] == 0 && some.shown[7] == 0,
          "and parts past the end");
}
