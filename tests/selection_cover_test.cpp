// What the viewport gives Hydra for a selection (#212): prim_selection::highlightCover(),
// the fewest paths Hydra highlights the same, checked against Hydra's own selection (the
// rprims, and which of their instances) and the selection outline's render roots, for
// instances, their proxies, nested instances, a point instancer and partial selections.
#include "test_harness.h"

#include "usdcc/usd/prim_selection.h"

#include "../src/cpp/usd/src/selection_overlay.h"

#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/types.h>
#include <pxr/imaging/hd/sceneIndexPrimView.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/selection.h>
#include <pxr/imaging/hdx/selectionSceneIndexObserver.h>
#include <pxr/usd/kind/registry.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/modelAPI.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/gprim.h>
#include <pxr/usd/usdGeom/modelAPI.h>
#include <pxr/usd/usdGeom/pointInstancer.h>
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
PXR_NAMESPACE_USING_DIRECTIVE

namespace {

// /Prototypes/Prop (a class): three Cubes and a Group of two more. /World/Props: six
// instances of it. /Prototypes/Outer holds two instances of Prop and a Cube of its own;
// /World/Outers: three instances of Outer (instances in instances). /World/Other: two
// Cubes, not instanced. /World/Scatter: a PointInstancer of /World/Scatter/Protos' Cube
// and Sphere. /World/Shape: a Mesh with two GeomSubsets. /World/Card: a component drawn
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
    for (const char* subset : {"/World/Shape/top", "/World/Shape/rest"}) {
        UsdGeomSubset::Define(stage, SdfPath(subset)).CreateElementTypeAttr(VtValue(UsdGeomTokens->face));
    }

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
        CHECK(!selected.empty(), "%s: Hydra highlights something", label.c_str());
        CHECK(imaging.highlight(cover) == selected, "%s: the same rprims and instances", label.c_str());
        CHECK(imaging.drawn(SelectionOverlay::renderRoots(stage, cover)) ==
                  imaging.drawn(SelectionOverlay::renderRoots(stage, each.selection)),
              "%s: the outline's mask draws the same", label.c_str());
    }
}
