// Renderers a process can have only one delegate of (exclusive_renderers.h): RenderMan's
// plugins are one such renderer; a claim on it refuses another until it goes, and what a
// delegate is asked through one made for the purpose isn't asked while it's held. No
// RenderMan here: its plugins are unknown to OpenUSD, which the claim only reads through.
// Runs in usdcc_ui_tests, as reading a delegate's settings defines them in Settings.
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/usd/exclusive_renderers.h"
#include "usdcc/usd/renderer_settings.h"
#include "usdcc/usd/shader_node_catalog.h"

#include <pxr/base/tf/token.h>

#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE

using usdcc::usd::ExclusiveRendererClaim;
using usdcc::usd::exclusiveRendererGroup;
using usdcc::usd::exclusiveRendererInUse;

namespace {
const TfToken kRis("HdPrmanLoaderRendererPlugin");
const TfToken kXpu("HdPrmanXpuCpuLoaderRendererPlugin");
const TfToken kEmbree("HdEmbreeRendererPlugin");
const TfToken kStorm("HdStormRendererPlugin");
}  // namespace

USDCC_TEST(exclusive_renderers_groups) {
    CHECK(exclusiveRendererGroup(kRis) == "RenderMan" && exclusiveRendererGroup(kXpu) == "RenderMan",
          "RenderMan's loaders are one renderer");
    CHECK(exclusiveRendererGroup(kEmbree).empty() && exclusiveRendererGroup(kStorm).empty() &&
              exclusiveRendererGroup(TfToken()).empty(),
          "other plugins are of none");
}

USDCC_TEST(exclusive_renderers_claims) {
    TestSettings testSettings;
    {
        ExclusiveRendererClaim embree(kEmbree, "a viewport");
        ExclusiveRendererClaim again(kEmbree, "another viewport");
        CHECK(embree.granted() && again.granted() && !exclusiveRendererInUse(kEmbree),
              "a plugin of no group: any number, none held");
    }

    CHECK(!exclusiveRendererInUse(kRis), "RenderMan is free to start with");
    {
        ExclusiveRendererClaim viewport(kRis, "a viewport");
        CHECK(viewport.granted() && viewport.refusal().empty(), "the first claim on RenderMan is granted");
        CHECK(exclusiveRendererInUse(kRis) && exclusiveRendererInUse(kXpu), "then RenderMan is in use, for each of its loaders");

        ExclusiveRendererClaim render(kXpu, "a final render");
        CHECK(!render.granted(), "a second one is refused, by another of its loaders too");
        CHECK(render.refusal().find("RenderMan") != std::string::npos && render.refusal().find("a viewport") != std::string::npos,
              "saying which renderer and who has it: %s", render.refusal().c_str());

        CHECK(usdcc::usd::rendererSettings(kXpu).empty() && usdcc::usd::rendererAovs(kXpu).empty(),
              "another loader's settings and AOVs aren't read while it's held");
        const usdcc::usd::RenderDelegateShading shading = usdcc::usd::renderDelegateShading(kXpu.GetString());
        CHECK(shading.shadingSystems.empty() && shading.materialContexts.empty(), "nor its shading systems");

        ExclusiveRendererClaim moved = std::move(viewport);
        CHECK(moved.granted() && exclusiveRendererInUse(kRis), "a moved claim is still held, by the new one");
        moved.release();
        CHECK(!exclusiveRendererInUse(kRis) && !moved.granted(), "released, RenderMan is free");

        ExclusiveRendererClaim after(kXpu, "a final render");
        CHECK(after.granted(), "and can be claimed again");
    }
    CHECK(!exclusiveRendererInUse(kRis), "a claim lets go when it goes");
}
