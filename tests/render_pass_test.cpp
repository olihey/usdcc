// Render passes (docs/in-progress/RENDER_PASSES.md): a RenderPass prim read and checked, the Pass
// tab's lists written and read back, which lights a pass has, and copies of passes and render
// settings.
#include "test_harness.h"

#include "usdcc/usd/render/render_pass.h"
#include "usdcc/usd/render/render_spec.h"

#include <pxr/usd/usd/collectionAPI.h>
#include <pxr/usd/usd/references.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/sphere.h>
#include <pxr/usd/usdGeom/xform.h>
#include <pxr/usd/usdLux/distantLight.h>
#include <pxr/usd/usdLux/sphereLight.h>
#include <pxr/usd/usdRender/pass.h>
#include <pxr/usd/usdRender/product.h>
#include <pxr/usd/usdRender/settings.h>
#include <pxr/usd/usdRender/var.h>

#include <algorithm>
#include <string>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace usdcc::render;

namespace {

const SdfPath kHero("/World/Hero");
const SdfPath kBody("/World/Hero/Body");
const SdfPath kSet("/World/Set");
const SdfPath kKey("/World/Lights/Key");
const SdfPath kFill("/World/Lights/Fill");

UsdStageRefPtr sceneStage() {
    UsdStageRefPtr stage = UsdStage::CreateInMemory("passes.usda");
    UsdGeomXform::Define(stage, kHero);
    UsdGeomSphere::Define(stage, kBody);
    UsdGeomSphere::Define(stage, kSet);
    UsdLuxDistantLight::Define(stage, kKey);
    UsdLuxSphereLight::Define(stage, kFill);
    UsdGeomCamera::Define(stage, SdfPath("/World/Cam"));
    return stage;
}

UsdCollectionAPI collection(const UsdPrim& pass, const TfToken& name) { return UsdCollectionAPI(pass, name); }

SdfPathVector targetsOf(const UsdRelationship& rel) {
    SdfPathVector paths;
    rel.GetTargets(&paths);
    return paths;
}

bool includesRoot(const UsdCollectionAPI& c) {
    bool root = false;
    c.GetIncludeRootAttr().Get(&root);
    return root;
}

using Paths = std::vector<SdfPath>;

}  // namespace

USDCC_TEST(render_pass_read) {
    UsdStageRefPtr stage = sceneStage();
    CHECK(renderPassPrims(stage).empty(), "no pass unless one is made");
    const SdfPath settings = createRenderSettings(stage);
    const SdfPath first = createRenderPass(stage, "characters", settings);
    const SdfPath second = createRenderPass(stage, "characters", SdfPath());
    CHECK(first == SdfPath("/Render/characters") && second == SdfPath("/Render/characters2"), "under /Render, by a free name");
    CHECK(renderPassPrims(stage) == (Paths{first, second}), "both listed");

    std::string error;
    std::optional<RenderPassInfo> info = readRenderPass(stage, first, &error);
    CHECK(info && info->name == "characters" && info->settings == settings && info->renderer.empty(), "read: %s", error.c_str());
    info = readRenderPass(stage, second, &error);
    CHECK(info && info->settings.IsEmpty(), "without a renderSource, none");

    const UsdPrim prim = stage->GetPrimAtPath(first);
    CHECK(setPassRenderer(prim, "HdStormRendererPlugin"), "a renderer of its own");
    info = readRenderPass(stage, first, &error);
    CHECK(info && info->renderer == "HdStormRendererPlugin", "read back");
    CHECK(setPassRenderer(prim, "") && readRenderPass(stage, first, &error)->renderer.empty(), "and cleared");

    CHECK(!readRenderPass(stage, SdfPath("/Render/nope"), &error) && error.find("/Render/nope") != std::string::npos,
          "one that isn't there: %s", error.c_str());
    CHECK(!readRenderPass(stage, kHero, &error), "a prim that isn't a pass: %s", error.c_str());
    CHECK(setPassSettings(prim, kHero) && !readRenderPass(stage, first, &error) && error.find("/World/Hero") != std::string::npos,
          "a renderSource that isn't a RenderSettings: %s", error.c_str());
    CHECK(setPassSettings(prim, SdfPath()) && readRenderPass(stage, first, &error)->settings.IsEmpty(), "cleared, the default again");
    UsdRenderPass(prim).CreateFileNameAttr().Set(SdfAssetPath("comp.nk"));
    CHECK(!readRenderPass(stage, first, &error) && error.find("comp.nk") != std::string::npos, "another program's: %s", error.c_str());
}

// Each row of docs/in-progress/RENDER_PASSES.md §5.2, written and read back.
USDCC_TEST(render_pass_lists) {
    UsdStageRefPtr stage = sceneStage();
    const UsdPrim pass = stage->GetPrimAtPath(createRenderPass(stage, "beauty", SdfPath()));
    const UsdCollectionAPI visible = collection(pass, TfToken("renderVisibility"));
    CHECK(passObjects(pass) == PassObjects::Everything && passList(pass, PassList::Objects) == PassListState{}, "a new pass: Everything");

    // Everything Except.
    CHECK(setPassPaths(pass, PassList::Objects, {kSet}), "a path listed");
    CHECK(passObjects(pass) == PassObjects::Except && passList(pass, PassList::Objects).paths == Paths{kSet}, "Everything Except");
    CHECK(targetsOf(visible.GetExcludesRel()) == Paths{kSet} && targetsOf(visible.GetIncludesRel()).empty() && includesRoot(visible),
          "as excludes");
    CHECK(!visible.ComputeMembershipQuery().IsPathIncluded(kSet) && visible.ComputeMembershipQuery().IsPathIncluded(kBody),
          "and USD agrees");

    // Only These, with the same path, then another.
    CHECK(setPassObjects(pass, PassObjects::Only) && passObjects(pass) == PassObjects::Only, "Only These");
    CHECK(passList(pass, PassList::Objects).paths == Paths{kSet}, "keeps the list");
    CHECK(setPassPaths(pass, PassList::Objects, {kHero}) && passObjects(pass) == PassObjects::Only, "and stays Only These");
    CHECK(targetsOf(visible.GetIncludesRel()) == Paths{kHero} && targetsOf(visible.GetExcludesRel()).empty() && !includesRoot(visible),
          "as includes, without the root");
    CHECK(visible.ComputeMembershipQuery().IsPathIncluded(kBody) && !visible.ComputeMembershipQuery().IsPathIncluded(kSet),
          "what is under a listed prim is in");
    CHECK(passMembers(pass, PassList::Objects, 10) == Paths{kHero}, "its topmost member");
    CHECK(countPrims(stage, kHero, 100) == 2 && countPrims(stage, kHero, 1) == 1, "two prims there, up to the limit");
    CHECK(setPassPaths(pass, PassList::Objects, {}) && passObjects(pass) == PassObjects::Only, "an empty list is still Only These");
    CHECK(setPassObjects(pass, PassObjects::Everything) && passObjects(pass) == PassObjects::Everything &&
              visible.ComputeMembershipQuery().IsPathIncluded(kSet),
          "back to Everything");

    // The other three lists.
    CHECK(setPassPaths(pass, PassList::Removed, {kSet}), "Remove from Scene");
    CHECK(targetsOf(collection(pass, TfToken("prune")).GetIncludesRel()) == Paths{kSet}, "as prune's includes");
    CHECK(setPassPaths(pass, PassList::HiddenFromCamera, {kHero}), "Hidden from Camera");
    const UsdCollectionAPI camera = collection(pass, TfToken("cameraVisibility"));
    CHECK(targetsOf(camera.GetExcludesRel()) == Paths{kHero} && includesRoot(camera), "as cameraVisibility's excludes");
    CHECK(passMembers(pass, PassList::HiddenFromCamera, 10) == Paths{kHero}, "whose members are what is hidden");
    CHECK(setPassPaths(pass, PassList::Holdout, {kBody}), "Holdout");
    CHECK(targetsOf(collection(pass, TfToken("matte")).GetIncludesRel()) == Paths{kBody}, "as matte's includes");
    for (const PassList list : {PassList::Removed, PassList::HiddenFromCamera, PassList::Holdout}) {
        CHECK(passList(pass, list).form == PassListState::Form::Paths && passList(pass, list).paths.size() == 1, "read back");
        CHECK(setPassPaths(pass, list, {}) && passList(pass, list) == PassListState{}, "and emptied");
    }
    CHECK(!setPassPaths(stage->GetPrimAtPath(kHero), PassList::Removed, {kSet}), "not on another prim");
}

USDCC_TEST(render_pass_expressions_and_custom) {
    UsdStageRefPtr stage = sceneStage();
    const UsdPrim pass = stage->GetPrimAtPath(createRenderPass(stage, "fx", SdfPath()));
    CHECK(setPassExpression(pass, PassList::Objects, "/World/Hero//"), "an expression");
    PassListState state = passList(pass, PassList::Objects);
    CHECK(state.form == PassListState::Form::Expression && state.expression == "/World/Hero//" && passObjects(pass) == PassObjects::Only,
          "read back as Only These: %s", state.expression.c_str());
    CHECK(passMembers(pass, PassList::Objects, 10) == Paths{kHero}, "USD counts its members");
    CHECK(!setPassExpression(pass, PassList::Objects, "/World/{") && passList(pass, PassList::Objects) == state,
          "one that doesn't parse changes nothing");
    CHECK(!setPassExpression(pass, PassList::HiddenFromCamera, "/World//"), "none for Hidden from Camera");
    CHECK(setPassPaths(pass, PassList::Objects, {kSet}) && passList(pass, PassList::Objects).form == PassListState::Form::Paths &&
              passList(pass, PassList::Objects).paths == Paths{kSet},
          "paths take its place");

    // Both includes and excludes: shown as custom, and left alone.
    const UsdCollectionAPI prune = collection(pass, TfToken("prune"));
    prune.CreateIncludesRel().SetTargets({kHero});
    prune.CreateExcludesRel().SetTargets({kBody});
    CHECK(passList(pass, PassList::Removed).form == PassListState::Form::Custom, "both is custom");

    // The lists edit the layer that is the edit target, over a weaker one's opinion.
    CHECK(setPassPaths(pass, PassList::Holdout, {kHero}), "in the root layer");
    stage->SetEditTarget(stage->GetSessionLayer());
    CHECK(setPassPaths(pass, PassList::Holdout, {}) && passList(pass, PassList::Holdout).paths.empty(), "emptied from a stronger one");
    CHECK(setPassObjects(pass, PassObjects::Everything) && passObjects(pass) == PassObjects::Everything, "and so for the mode");
}

USDCC_TEST(render_pass_lights_and_prune) {
    UsdStageRefPtr stage = sceneStage();
    const SdfPath path = createRenderPass(stage, "beauty", SdfPath());
    const UsdPrim pass = stage->GetPrimAtPath(path);
    CHECK(passLights(stage, SdfPath()).size() == 2 && passLights(stage, path).size() == 2, "both lights, with and without the pass");
    setPassPaths(pass, PassList::Removed, {SdfPath("/World/Lights")});
    CHECK(passLights(stage, path).empty() && passLights(stage, path, true).size() == 2, "pruned by their parent");
    CHECK(passPrunes(stage, path, kKey) && !passPrunes(stage, path, kHero) && !passPrunes(stage, SdfPath(), kKey), "and it says so");
    setPassPaths(pass, PassList::Removed, {});
    setPassObjects(pass, PassObjects::Only);
    setPassPaths(pass, PassList::Objects, {kHero, kKey});
    CHECK(passLights(stage, path) == Paths{kKey} && passLights(stage, path, true) == Paths{kFill}, "Only These leaves a light out");
}

USDCC_TEST(render_pass_copies) {
    UsdStageRefPtr stage = sceneStage();
    const SdfPath settings = createRenderSettings(stage);
    const UsdPrim pass = stage->GetPrimAtPath(createRenderPass(stage, "beauty", settings));
    setPassObjects(pass, PassObjects::Only);
    setPassPaths(pass, PassList::Objects, {kHero});
    setPassRenderer(pass, "HdStormRendererPlugin");
    const SdfPath copyPath = duplicateRenderPass(pass);
    const UsdPrim copy = stage->GetPrimAtPath(copyPath);
    CHECK(copyPath == SdfPath("/Render/beauty2") && duplicateRenderPass(copy) == SdfPath("/Render/beauty3"), "numbered on");
    std::string error;
    const std::optional<RenderPassInfo> info = readRenderPass(stage, copyPath, &error);
    CHECK(info && info->settings == settings && info->renderer == "HdStormRendererPlugin", "the same settings and renderer");
    CHECK(passObjects(copy) == PassObjects::Only && passList(copy, PassList::Objects).paths == Paths{kHero}, "the same objects");
    setPassPaths(copy, PassList::Objects, {kSet});
    CHECK(passList(pass, PassList::Objects).paths == Paths{kHero}, "each its own");

    const SdfPath settingsCopy = duplicateRenderSettings(stage->GetPrimAtPath(settings));
    CHECK(settingsCopy == SdfPath("/Render/Settings2"), "a copy of the settings: %s", settingsCopy.GetText());
    const SdfPathVector products = targetsOf(UsdRenderSettings(stage->GetPrimAtPath(settingsCopy)).GetProductsRel());
    const SdfPathVector before = targetsOf(UsdRenderSettings(stage->GetPrimAtPath(settings)).GetProductsRel());
    CHECK(products.size() == 1 && before.size() == 1 && products != before, "with a product of its own");
    if (products.empty()) return;
    const SdfPathVector vars = targetsOf(UsdRenderProduct(stage->GetPrimAtPath(products.front())).GetOrderedVarsRel());
    CHECK(vars.size() == 1 && vars.front().HasPrefix(products.front()) && UsdRenderVar(stage->GetPrimAtPath(vars.front())),
          "and its own RenderVar");
    CHECK(resolveRenderSpec(stage, settingsCopy, nullptr).products.size() == 1, "which resolves");
}
