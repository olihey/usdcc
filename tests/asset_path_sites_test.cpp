// Where an asset path is written, and rewriting it there (docs/done/ASSET_PATH_ACTIONS.md §5.6):
// every kind of site is found, a rewrite keeps the entry's place, part, prim path and offset,
// and what isn't one of the stage's own layers is refused with a reason.
#include "test_harness.h"

#include "usdcc/usd/asset_path_sites.h"

#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/listOp.h>
#include <pxr/usd/sdf/payload.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/stage.h>

#include <algorithm>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE
using usdcc::usd::AssetPathSite;
using Kind = AssetPathSite::Kind;

namespace {

SdfLayerRefPtr layerFrom(const std::string& text) {
    SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    layer->ImportFromString("#usda 1.0\n" + text);
    return layer;
}

// A department layer, weaker than the root, writing a path every way there is.
const char* kWeak = R"(
def Xform "P" (
    prepend references = [@./b.usda@, @./a.usda@</R> (offset = 3), @./c.usda@]
    append payload = @./a.usda@
) {}
def Xform "I" ( prepend references = </P> ) {}
def Xform "T" {
    asset tex = @./a.usda@
    asset tex.timeSamples = { 1: @./a.usda@, 2: @./b.usda@ }
    asset[] list = [@./a.usda@, @./b.usda@, @./a.usda@]
}
def Xform "V" (
    variantSets = "v"
    variants = { string v = "x" }
) {
    variantSet "v" = { "x" ( prepend references = @./a.usda@ ) {} }
}
)";

struct Fixture {
    SdfLayerRefPtr weak = layerFrom(kWeak);
    SdfLayerRefPtr other = layerFrom("");
    SdfLayerRefPtr root = SdfLayer::CreateAnonymous(".usda");
    UsdStageRefPtr stage;

    Fixture() {
        root->SetSubLayerPaths({other->GetIdentifier(), weak->GetIdentifier()});
        root->SetSubLayerOffset(SdfLayerOffset(10, 1), 0);
        root->SetSubLayerOffset(SdfLayerOffset(5, 2), 1);
        stage = UsdStage::Open(root);
    }
};

std::vector<AssetPathSite> ofKind(const std::vector<AssetPathSite>& sites, Kind kind) {
    std::vector<AssetPathSite> out;
    std::copy_if(sites.begin(), sites.end(), std::back_inserter(out), [kind](const AssetPathSite& s) { return s.kind == kind; });
    return out;
}

const AssetPathSite* find(const std::vector<AssetPathSite>& sites, Kind kind, const char* path, const char* assetPath) {
    for (const AssetPathSite& site : sites) {
        if (site.kind == kind && site.path == SdfPath(path) && site.assetPath == assetPath) return &site;
    }
    return nullptr;
}

std::vector<std::string> paths(const std::vector<SdfReference>& items) {
    std::vector<std::string> out;
    for (const SdfReference& item : items) out.push_back(item.GetAssetPath());
    return out;
}

SdfReferenceListOp referencesOf(const SdfLayerHandle& layer, const char* path) {
    return layer->GetFieldAs<SdfReferenceListOp>(SdfPath(path), SdfFieldKeys->References);
}

}  // namespace

USDCC_TEST(asset_path_sites_found) {
    Fixture f;
    const std::vector<AssetPathSite> sites = usdcc::usd::assetPathSites(f.weak);

    CHECK(find(sites, Kind::Reference, "/P", "./b.usda") && find(sites, Kind::Reference, "/P", "./a.usda") &&
              find(sites, Kind::Reference, "/P", "./c.usda"),
          "each file of /P's references is a site");
    CHECK(find(sites, Kind::Payload, "/P", "./a.usda"), "/P's payload is a site");
    CHECK(!find(sites, Kind::Reference, "/I", ""), "an internal reference isn't a site");
    CHECK(ofKind(sites, Kind::Reference).size() == 4, "references: /P's three and the variant's; got %zu",
          ofKind(sites, Kind::Reference).size());
    // The default and the samples of /T.tex are one site per path, the array's repeats one.
    CHECK(find(sites, Kind::Value, "/T.tex", "./a.usda") && find(sites, Kind::Value, "/T.tex", "./b.usda"),
          "an attribute's default and samples");
    CHECK(find(sites, Kind::Value, "/T.list", "./a.usda") && find(sites, Kind::Value, "/T.list", "./b.usda"),
          "an asset[] attribute's elements");
    CHECK(ofKind(sites, Kind::Value).size() == 4, "values: two paths in each attribute; got %zu",
          ofKind(sites, Kind::Value).size());
    CHECK(find(sites, Kind::Reference, "/V{v=x}", "./a.usda"), "a reference inside a variant, at the variant's path");

    const std::vector<AssetPathSite> roots = ofKind(usdcc::usd::assetPathSites(f.root), Kind::Sublayer);
    CHECK(roots.size() == 2 && roots[1].assetPath == f.weak->GetIdentifier() && roots[1].path.IsEmpty(),
          "the root's sublayers, in order, with no spec path");

    // The stage's own sites: the root's and its sublayers' (the session layer has none).
    const std::vector<AssetPathSite> own = usdcc::usd::stageAssetPathSites(f.stage);
    CHECK(own.size() == roots.size() + sites.size(), "stage sites: %zu, expected %zu", own.size(),
          roots.size() + sites.size());
}

USDCC_TEST(asset_path_sites_reference_in_place) {
    Fixture f;
    const AssetPathSite site{Kind::Reference, f.weak->GetIdentifier(), SdfPath("/P"), "./a.usda"};
    CHECK(!usdcc::usd::whyNotRewritable(f.stage, site), "a weaker sublayer of the stage's own can be rewritten");
    CHECK(usdcc::usd::rewriteAssetPath(f.stage, site, "./a@12.usda"), "rewritten");

    const SdfReferenceListOp op = referencesOf(f.weak, "/P");
    const std::vector<std::string> got = paths(op.GetPrependedItems());
    CHECK((got == std::vector<std::string>{"./b.usda", "./a@12.usda", "./c.usda"}),
          "same place in the same part (an override from the edit target would move it first)");
    const SdfReference& entry = op.GetPrependedItems()[1];
    CHECK(entry.GetPrimPath() == SdfPath("/R") && entry.GetLayerOffset() == SdfLayerOffset(3), "prim path and offset kept");
    CHECK(f.root->GetRootPrims().empty(), "nothing written in the root layer, the edit target");
    CHECK(f.weak->GetFieldAs<SdfPayloadListOp>(SdfPath("/P"), SdfFieldKeys->Payload).GetAppendedItems()[0].GetAssetPath() ==
              "./a.usda",
          "the payload naming the same file is a site of its own, unchanged");
}

USDCC_TEST(asset_path_sites_sublayer_keeps_offset) {
    Fixture f;
    const AssetPathSite site{Kind::Sublayer, f.root->GetIdentifier(), SdfPath(), f.other->GetIdentifier()};
    const SdfLayerRefPtr replacement = SdfLayer::CreateAnonymous(".usda");
    CHECK(usdcc::usd::rewriteAssetPath(f.stage, site, replacement->GetIdentifier()), "rewritten");
    CHECK(f.root->GetSubLayerPaths()[0] == replacement->GetIdentifier(), "the first entry replaced");
    CHECK(f.root->GetSubLayerOffset(0) == SdfLayerOffset(10, 1), "its offset kept (setting the path alone drops it)");
    CHECK(f.root->GetSubLayerOffset(1) == SdfLayerOffset(5, 2), "the other entry's offset kept");
}

USDCC_TEST(asset_path_sites_values) {
    Fixture f;
    const AssetPathSite tex{Kind::Value, f.weak->GetIdentifier(), SdfPath("/T.tex"), "./a.usda"};
    const AssetPathSite list{Kind::Value, f.weak->GetIdentifier(), SdfPath("/T.list"), "./a.usda"};
    CHECK(usdcc::usd::rewriteAssetPath(f.stage, tex, "./a@12.usda"), "an attribute rewritten");
    CHECK(usdcc::usd::rewriteAssetPath(f.stage, list, "./a@12.usda"), "an array rewritten");

    const SdfPath texPath("/T.tex");
    CHECK(f.weak->GetFieldAs<SdfAssetPath>(texPath, SdfFieldKeys->Default).GetAssetPath() == "./a@12.usda", "the default");
    SdfAssetPath one, two;
    f.weak->QueryTimeSample(texPath, 1.0, &one);
    f.weak->QueryTimeSample(texPath, 2.0, &two);
    CHECK(one.GetAssetPath() == "./a@12.usda" && two.GetAssetPath() == "./b.usda",
          "the sample naming it, and only that one: %s, %s", one.GetAssetPath().c_str(), two.GetAssetPath().c_str());

    const VtArray<SdfAssetPath> array = f.weak->GetFieldAs<VtArray<SdfAssetPath>>(SdfPath("/T.list"), SdfFieldKeys->Default);
    CHECK(array.size() == 3 && array[0].GetAssetPath() == "./a@12.usda" && array[1].GetAssetPath() == "./b.usda" &&
              array[2].GetAssetPath() == "./a@12.usda",
          "every element naming it, in place, and no other");
}

USDCC_TEST(asset_path_sites_variant) {
    Fixture f;
    const AssetPathSite site{Kind::Reference, f.weak->GetIdentifier(), SdfPath("/V{v=x}"), "./a.usda"};
    CHECK(usdcc::usd::rewriteAssetPath(f.stage, site, "./a@12.usda"), "rewritten");
    CHECK((paths(referencesOf(f.weak, "/V{v=x}").GetPrependedItems()) == std::vector<std::string>{"./a@12.usda"}),
          "inside the variant");
}

USDCC_TEST(asset_path_sites_refused) {
    Fixture f;
    // A file the stage references: its layer stack isn't the stage's.
    const SdfLayerRefPtr nested = layerFrom("def Xform \"N\" ( prepend references = @./a.usda@ ) {}\n");
    SdfPrimSpecHandle q = SdfCreatePrimInLayer(f.root, SdfPath("/Q"));
    q->GetReferenceList().Prepend(SdfReference(nested->GetIdentifier(), SdfPath("/N")));
    const AssetPathSite inside{Kind::Reference, nested->GetIdentifier(), SdfPath("/N"), "./a.usda"};
    const std::optional<std::string> why = usdcc::usd::whyNotRewritable(f.stage, inside);
    CHECK(why && why->find("references or loads") != std::string::npos, "inside a referenced file: %s",
          why ? why->c_str() : "(allowed)");
    CHECK(!usdcc::usd::rewriteAssetPath(f.stage, inside, "./a@12.usda"), "and not written");
    CHECK((paths(referencesOf(nested, "/N").GetPrependedItems()) == std::vector<std::string>{"./a.usda"}), "unchanged");

    const AssetPathSite gone{Kind::Reference, f.weak->GetIdentifier(), SdfPath("/P"), "./gone.usda"};
    CHECK(usdcc::usd::whyNotRewritable(f.stage, gone), "a path no longer written there");

    const AssetPathSite site{Kind::Reference, f.weak->GetIdentifier(), SdfPath("/P"), "./a.usda"};
    f.weak->SetPermissionToEdit(false);
    CHECK(usdcc::usd::whyNotRewritable(f.stage, site), "a layer that can't be edited");
    f.weak->SetPermissionToEdit(true);
    f.stage->MuteLayer(f.weak->GetIdentifier());
    const std::optional<std::string> muted = usdcc::usd::whyNotRewritable(f.stage, site);
    CHECK(muted && muted->find("muted") != std::string::npos, "a muted layer says so: %s",
          muted ? muted->c_str() : "(allowed)");
    f.stage->UnmuteLayer(f.weak->GetIdentifier());
    CHECK(!usdcc::usd::whyNotRewritable(f.stage, site), "allowed again");
    CHECK(!usdcc::usd::rewriteAssetPath(f.stage, site, ""), "an empty path isn't written");
}

USDCC_TEST(asset_path_sites_rewrite_many) {
    Fixture f;
    const SdfLayerRefPtr nested = layerFrom("def Xform \"N\" ( prepend references = @./a.usda@ ) {}\n");
    std::vector<AssetPathSite> sites = usdcc::usd::assetPathSites(f.weak);
    sites.push_back({Kind::Reference, nested->GetIdentifier(), SdfPath("/N"), "./a.usda"});

    // What a pin does: ./a.usda becomes ./a@12.usda; anything else stays.
    const usdcc::usd::AssetPathRewrite result = usdcc::usd::rewriteAssetPaths(
        f.stage, sites, [](const std::string& path) { return path == "./a.usda" ? std::string("./a@12.usda") : path; });
    // /P's reference and payload, /T.tex, /T.list, the variant's reference.
    CHECK(result.changed == 5, "five sites name ./a.usda in the stage's own layers; changed %d", result.changed);
    CHECK(result.refused.size() == 1 && result.refused[0].first.layer == nested->GetIdentifier(),
          "the referenced file's is refused, and listed");
    const std::vector<SdfLayerHandle> layers = usdcc::usd::siteLayers(sites);
    CHECK(layers.size() == 2, "the layers to record for undo, each once");
}

USDCC_TEST(asset_path_sites_rewrite_to_existing_merges) {
    // OpenUSD's ModifyOperations drops an entry that becomes the same as one already in the
    // list: pinning ./a.usda where ./a@12.usda is already referenced leaves one reference.
    const SdfLayerRefPtr layer = layerFrom("def Xform \"P\" ( prepend references = [@./a.usda@, @@@./a@12.usda@@@] ) {}\n");
    const UsdStageRefPtr stage = UsdStage::Open(layer);
    const AssetPathSite site{Kind::Reference, layer->GetIdentifier(), SdfPath("/P"), "./a.usda"};
    CHECK(usdcc::usd::rewriteAssetPath(stage, site, "./a@12.usda"), "rewritten");
    CHECK((paths(referencesOf(layer, "/P").GetPrependedItems()) == std::vector<std::string>{"./a@12.usda"}),
          "one entry left");
}
