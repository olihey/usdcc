#include "usdcc/usd/render/render_pass.h"

#include "usdcc/usd/render/final_renderer.h"

#include <pxr/base/tf/errorMark.h>
#include <pxr/base/tf/staticTokens.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/pathExpression.h>
#include <pxr/usd/usd/collectionAPI.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usdGeom/scope.h>
#include <pxr/usd/usdHydra/renderPassAPI.h>
#include <pxr/usd/usdLux/boundableLightBase.h>
#include <pxr/usd/usdLux/lightAPI.h>
#include <pxr/usd/usdLux/nonboundableLightBase.h>
#include <pxr/usd/usdRender/pass.h>
#include <pxr/usd/usdRender/product.h>
#include <pxr/usd/usdRender/settings.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::render {

namespace {

// The collections a RenderPass has built in; UsdRenderTokens names only the first.
TF_DEFINE_PRIVATE_TOKENS(kCollections, (renderVisibility)(cameraVisibility)(prune)(matte));

UsdCollectionAPI collectionOf(const UsdPrim& pass, PassList list) {
    if (!pass || !pass.IsA<UsdRenderPass>()) return UsdCollectionAPI();
    switch (list) {
        case PassList::Objects: return UsdCollectionAPI(pass, kCollections->renderVisibility);
        case PassList::Removed: return UsdCollectionAPI(pass, kCollections->prune);
        case PassList::HiddenFromCamera: return UsdCollectionAPI(pass, kCollections->cameraVisibility);
        case PassList::Holdout: return UsdCollectionAPI(pass, kCollections->matte);
    }
    return UsdCollectionAPI();
}

bool includesRoot(const UsdCollectionAPI& collection) {
    bool root = false;
    collection.GetIncludeRootAttr().Get(&root);
    return root;
}

SdfPathVector targets(const UsdRelationship& rel) {
    SdfPathVector paths;
    if (rel) rel.GetTargets(&paths);
    return paths;
}

std::string expressionOf(const UsdCollectionAPI& collection) {
    SdfPathExpression expression;
    collection.GetMembershipExpressionAttr().Get(&expression);
    return expression.IsEmpty() ? std::string() : expression.GetText();
}

// Clears the edit target's opinion, and says otherwise there when a weaker one is left.
void setIncludeRoot(const UsdCollectionAPI& collection, bool root) {
    const UsdAttribute attr = collection.CreateIncludeRootAttr();
    attr.Clear();
    if (includesRoot(collection) != root) attr.Set(root);
}

void setTargets(const UsdRelationship& rel, const SdfPathVector& paths) {
    if (!paths.empty()) {
        rel.SetTargets(paths);
        return;
    }
    rel.ClearTargets(true);
    if (!targets(rel).empty()) rel.SetTargets({});
}

void setExpression(const UsdCollectionAPI& collection, const SdfPathExpression& expression) {
    const UsdAttribute attr = collection.CreateMembershipExpressionAttr();
    if (!expression.IsEmpty()) {
        attr.Set(expression);
        return;
    }
    attr.Clear();
    if (!expressionOf(collection).empty()) attr.Block();
}

// The collection with these paths included, or left out of everything, and nothing else.
void setPaths(const UsdCollectionAPI& collection, bool leaveOut, const SdfPathVector& paths) {
    setExpression(collection, SdfPathExpression());
    setIncludeRoot(collection, leaveOut);
    setTargets(collection.CreateIncludesRel(), leaveOut ? SdfPathVector() : paths);
    setTargets(collection.CreateExcludesRel(), leaveOut ? paths : SdfPathVector());
}

// The file another program renders the pass from; empty for a pass of this stage.
std::string otherProgramsFile(const UsdRenderPass& pass) {
    SdfAssetPath file;
    pass.GetFileNameAttr().Get(&file);
    return file.GetAssetPath();
}

bool isLight(const UsdPrim& prim) {
    return prim.IsA<UsdLuxBoundableLightBase>() || prim.IsA<UsdLuxNonboundableLightBase>() || prim.HasAPI<UsdLuxLightAPI>();
}

bool pruned(const UsdCollectionMembershipQuery& prune, const SdfPath& path) {
    for (SdfPath at = path; at.IsPrimPath(); at = at.GetParentPath()) {
        if (prune.IsPathIncluded(at)) return true;
    }
    return false;
}

SdfPath freeSibling(const UsdStagePtr& stage, const SdfPath& parent, const std::string& name) {
    SdfPath path = parent.AppendChild(TfToken(name));
    for (int i = 2; stage->GetPrimAtPath(path); ++i) path = parent.AppendChild(TfToken(name + std::to_string(i)));
    return path;
}

// Its name without the number freeSibling() may have put after it: "beauty2" is copied to
// "beauty3", not to "beauty22".
std::string baseOf(const std::string& name) {
    const size_t end = name.find_last_not_of("0123456789");
    return end == std::string::npos ? name : name.substr(0, end + 1);
}

// `from`, its properties as they resolve and its children, at `to`.
UsdPrim copyPrim(const UsdPrim& from, const SdfPath& to) {
    const UsdStagePtr stage = from.GetStage();
    const UsdPrim copy = stage->DefinePrim(to, from.GetTypeName());
    if (!copy) return copy;
    SdfTokenListOp applied;
    if (from.GetMetadata(UsdTokens->apiSchemas, &applied)) copy.SetMetadata(UsdTokens->apiSchemas, applied);
    for (const UsdAttribute& attr : from.GetAuthoredAttributes()) attr.FlattenTo(copy);
    for (const UsdRelationship& rel : from.GetAuthoredRelationships()) rel.FlattenTo(copy);
    for (const UsdPrim& child : from.GetChildren()) copyPrim(child, to.AppendChild(child.GetName()));
    return copy;
}

}  // namespace

std::vector<SdfPath> renderPassPrims(const UsdStagePtr& stage) {
    std::vector<SdfPath> result;
    if (!stage) return result;
    for (const UsdPrim& prim : stage->Traverse()) {
        if (prim.IsA<UsdRenderPass>()) result.push_back(prim.GetPath());
    }
    return result;
}

std::vector<SdfPath> passesToRender(const UsdStagePtr& stage) {
    std::vector<SdfPath> result = renderPassPrims(stage);
    std::erase_if(result, [&stage](const SdfPath& path) { return !otherProgramsFile(UsdRenderPass(stage->GetPrimAtPath(path))).empty(); });
    return result;
}

std::optional<RenderPassInfo> readRenderPass(const UsdStagePtr& stage, const SdfPath& path, std::string* error) {
    const auto fail = [error](const std::string& why) -> std::optional<RenderPassInfo> {
        if (error) *error = why;
        return std::nullopt;
    };
    const UsdPrim prim = stage && path.IsPrimPath() ? stage->GetPrimAtPath(path) : UsdPrim();
    const UsdRenderPass pass(prim);
    if (!pass || !prim.IsActive()) return fail("The stage has no RenderPass prim " + path.GetString() + ".");
    if (const std::string file = otherProgramsFile(pass); !file.empty()) {
        return fail("The render pass " + path.GetString() + " is rendered by another program, from " + file + ".");
    }

    RenderPassInfo info;
    info.path = path;
    info.name = path.GetName();
    info.settings = passSettings(prim);
    if (!info.settings.IsEmpty() && !UsdRenderSettings(stage->GetPrimAtPath(info.settings))) {
        return fail("The render pass " + path.GetString() + " renders with " + info.settings.GetString() +
                    ", which isn't a RenderSettings prim.");
    }
    info.renderer = passRenderer(prim);
    return info;
}

bool passPrunes(const UsdStagePtr& stage, const SdfPath& pass, const SdfPath& path) {
    const UsdCollectionAPI prune = collectionOf(stage && !pass.IsEmpty() ? stage->GetPrimAtPath(pass) : UsdPrim(), PassList::Removed);
    return prune && pruned(prune.ComputeMembershipQuery(), path);
}

std::vector<SdfPath> passLights(const UsdStagePtr& stage, const SdfPath& pass, bool leftOut) {
    std::vector<SdfPath> result;
    if (!stage) return result;
    const UsdPrim prim = pass.IsEmpty() ? UsdPrim() : stage->GetPrimAtPath(pass);
    const UsdCollectionAPI visible = collectionOf(prim, PassList::Objects);
    const UsdCollectionAPI prune = collectionOf(prim, PassList::Removed);
    const UsdCollectionMembershipQuery visibleQuery = visible ? visible.ComputeMembershipQuery() : UsdCollectionMembershipQuery();
    const UsdCollectionMembershipQuery pruneQuery = prune ? prune.ComputeMembershipQuery() : UsdCollectionMembershipQuery();
    for (const UsdPrim& candidate : stage->Traverse()) {
        if (!isLight(candidate)) continue;
        const SdfPath path = candidate.GetPath();
        const bool rendered = (!visible || visibleQuery.IsPathIncluded(path)) && (!prune || !pruned(pruneQuery, path));
        if (rendered != leftOut) result.push_back(path);
    }
    return result;
}

PassObjects passObjects(const UsdPrim& pass) {
    const UsdCollectionAPI collection = collectionOf(pass, PassList::Objects);
    if (!collection) return PassObjects::Everything;
    if (!includesRoot(collection)) return PassObjects::Only;
    return targets(collection.GetExcludesRel()).empty() ? PassObjects::Everything : PassObjects::Except;
}

PassListState passList(const UsdPrim& pass, PassList list) {
    PassListState state;
    const UsdCollectionAPI collection = collectionOf(pass, list);
    if (!collection) return state;
    const bool root = includesRoot(collection);
    const SdfPathVector includes = targets(collection.GetIncludesRel());
    const SdfPathVector excludes = targets(collection.GetExcludesRel());
    // Whether it is what's left out that is listed.
    const bool leaveOut = list == PassList::HiddenFromCamera || (list == PassList::Objects && root);
    TfToken rule;
    collection.GetExpansionRuleAttr().Get(&rule);
    const SdfPathVector& listed = leaveOut ? excludes : includes;
    const SdfPathVector& other = leaveOut ? includes : excludes;
    if (!other.empty() || root != leaveOut || (!listed.empty() && rule != UsdTokens->expandPrims)) {
        state.form = PassListState::Form::Custom;
        state.expression = !root && includes.empty() && excludes.empty() ? expressionOf(collection) : std::string();
        return state;
    }
    state.paths = listed;
    // An expression counts only without includes, excludes and includeRoot.
    if (!root && listed.empty()) {
        state.expression = expressionOf(collection);
        if (!state.expression.empty()) state.form = PassListState::Form::Expression;
    }
    return state;
}

bool setPassObjects(const UsdPrim& pass, PassObjects objects) {
    const UsdCollectionAPI collection = collectionOf(pass, PassList::Objects);
    if (!collection) return false;
    const SdfPathVector paths = objects == PassObjects::Everything ? SdfPathVector() : passList(pass, PassList::Objects).paths;
    setPaths(collection, objects != PassObjects::Only, paths);
    return true;
}

bool setPassPaths(const UsdPrim& pass, PassList list, const std::vector<SdfPath>& paths) {
    const UsdCollectionAPI collection = collectionOf(pass, list);
    if (!collection) return false;
    const bool leaveOut = list == PassList::HiddenFromCamera || (list == PassList::Objects && passObjects(pass) != PassObjects::Only);
    setPaths(collection, leaveOut, paths);
    return true;
}

bool setPassExpression(const UsdPrim& pass, PassList list, const std::string& text) {
    const UsdCollectionAPI collection = collectionOf(pass, list);
    if (!collection || list == PassList::HiddenFromCamera) return false;
    SdfPathExpression expression;
    if (!TfStringTrim(text).empty()) {
        TfErrorMark mark;
        expression = SdfPathExpression(text);
        const bool failed = !mark.IsClean() || expression.IsEmpty();
        mark.Clear();
        if (failed) return false;
    }
    setPaths(collection, false, {});
    setExpression(collection, expression);
    return true;
}

SdfPath passSettings(const UsdPrim& prim) {
    const UsdRenderPass pass(prim);
    SdfPathVector sources;
    if (pass) pass.GetRenderSourceRel().GetForwardedTargets(&sources);
    return sources.empty() ? SdfPath() : sources.front();
}

std::string passRenderer(const UsdPrim& prim) {
    TfToken name;
    if (!prim || !prim.HasAPI<UsdHydraRenderPassAPI>() || !UsdHydraRenderPassAPI(prim).GetHydraRendererNameAttr().Get(&name)) return {};
    const auto& finals = FinalRenderers::instance();
    if (finals.find(name.GetString())) return name.GetString();
    for (const auto& candidate : finals.all()) {
        if (candidate->name() == name.GetString()) return candidate->id();
    }
    return name.GetString();
}

bool setPassSettings(const UsdPrim& prim, const SdfPath& settings) {
    const UsdRenderPass pass(prim);
    if (!pass) return false;
    setTargets(pass.CreateRenderSourceRel(), settings.IsEmpty() ? SdfPathVector() : SdfPathVector{settings});
    return true;
}

bool setPassRenderer(const UsdPrim& prim, const std::string& renderer) {
    if (!prim || !prim.IsA<UsdRenderPass>()) return false;
    if (!renderer.empty()) {
        UsdHydraRenderPassAPI::Apply(prim).CreateHydraRendererNameAttr().Set(TfToken(renderer));
        return true;
    }
    if (!prim.HasAPI<UsdHydraRenderPassAPI>()) return true;
    const UsdAttribute attr = UsdHydraRenderPassAPI(prim).GetHydraRendererNameAttr();
    attr.Clear();
    TfToken left;
    if (attr.Get(&left) && !left.IsEmpty()) attr.Set(TfToken());
    return true;
}

std::vector<SdfPath> passMembers(const UsdPrim& pass, PassList list, std::size_t limit) {
    std::vector<SdfPath> result;
    const UsdCollectionAPI collection = collectionOf(pass, list);
    if (!collection) return result;
    const UsdCollectionMembershipQuery query = collection.ComputeMembershipQuery();
    const bool leftOut = list == PassList::HiddenFromCamera;
    UsdPrimRange range = UsdPrimRange::Stage(pass.GetStage(), UsdTraverseInstanceProxies());
    for (auto it = range.begin(); it != range.end() && result.size() < limit; ++it) {
        if (query.IsPathIncluded(it->GetPath()) == leftOut) continue;
        result.push_back(it->GetPath());
        it.PruneChildren();
    }
    return result;
}

std::size_t countPrims(const UsdStagePtr& stage, const SdfPath& path, std::size_t limit) {
    const UsdPrim prim = stage ? stage->GetPrimAtPath(path) : UsdPrim();
    if (!prim) return 0;
    std::size_t count = 0;
    const UsdPrimRange range(prim, UsdTraverseInstanceProxies());
    for (auto it = range.begin(); it != range.end() && count < limit; ++it) ++count;
    return count;
}

SdfPath createRenderPass(const UsdStagePtr& stage, const std::string& name, const SdfPath& settings) {
    if (!stage) return {};
    const SdfPath root("/Render");
    if (!stage->GetPrimAtPath(root)) UsdGeomScope::Define(stage, root);
    const UsdRenderPass pass = UsdRenderPass::Define(stage, freeSibling(stage, root, TfMakeValidIdentifier(name.empty() ? "Pass" : name)));
    if (!pass) return {};
    if (!settings.IsEmpty()) pass.CreateRenderSourceRel().SetTargets({settings});
    return pass.GetPath();
}

SdfPath duplicateRenderPass(const UsdPrim& pass) {
    if (!pass || !pass.IsA<UsdRenderPass>()) return {};
    const SdfPath to = freeSibling(pass.GetStage(), pass.GetPath().GetParentPath(), baseOf(pass.GetName().GetString()));
    const UsdPrim copy = copyPrim(pass, to);
    return copy ? copy.GetPath() : SdfPath();
}

SdfPath duplicateRenderSettings(const UsdPrim& prim) {
    if (!prim || !prim.IsA<UsdRenderSettings>()) return {};
    const UsdStagePtr stage = prim.GetStage();
    const SdfPath to = freeSibling(stage, prim.GetPath().GetParentPath(), baseOf(prim.GetName().GetString()));
    const UsdRenderSettings copy(copyPrim(prim, to));
    if (!copy) return {};

    // A product under the settings came along with them, and FlattenTo() aimed the copy's
    // relationships at it. One elsewhere gets a copy beside it.
    SdfPathVector products = targets(copy.GetProductsRel());
    std::map<SdfPath, SdfPath> moved;
    for (SdfPath& path : products) {
        const UsdPrim product = stage->GetPrimAtPath(path);
        if (!product || path.HasPrefix(to)) continue;
        const SdfPath at = path.HasPrefix(prim.GetPath())
                               ? path.ReplacePrefix(prim.GetPath(), to)
                               : freeSibling(stage, path.GetParentPath(), baseOf(product.GetName().GetString()));
        if (!stage->GetPrimAtPath(at)) copyPrim(product, at);
        moved[path] = at;
        path = at;
    }
    if (!products.empty()) copy.GetProductsRel().SetTargets(products);
    for (const auto& [from, at] : moved) {
        // The vars under a product are the copy's own; a var elsewhere stays shared, as its
        // products shared it.
        const UsdRenderProduct product(stage->GetPrimAtPath(at));
        if (!product) continue;
        SdfPathVector vars = targets(product.GetOrderedVarsRel());
        for (SdfPath& var : vars) var = var.ReplacePrefix(from, at);
        if (!vars.empty()) product.GetOrderedVarsRel().SetTargets(vars);
    }
    return copy.GetPath();
}

}  // namespace usdcc::render
