// Commands on an asset path (docs/ASSET_PATH_ACTIONS.md §5): the registry (replacing in place,
// schemes, applies, disabled, a plugin's mistake), running one, and the contexts of the places
// that show a path, with their sites.
#include "test_harness.h"

#include "usdcc/assets/versioning.h"
#include "usdcc/usd/asset_path_actions.h"

#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/stage.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE
using usdcc::usd::AssetPathAction;
using usdcc::usd::AssetPathActions;
using usdcc::usd::AssetPathContext;
using usdcc::usd::AssetPathSite;

namespace {

SdfLayerRefPtr layerFrom(const std::string& text) {
    SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    layer->ImportFromString("#usda 1.0\n" + text);
    return layer;
}

AssetPathAction action(const std::string& id, const std::string& label, std::vector<std::string> schemes = {}) {
    AssetPathAction made;
    made.id = id;
    made.label = label;
    made.schemes = std::move(schemes);
    made.run = [](const AssetPathContext&) {};
    return made;
}

std::vector<std::string> ids(const AssetPathContext& context) {
    std::vector<std::string> out;
    for (const auto& found : AssetPathActions::instance().applicable(context)) out.push_back(found.id);
    return out;
}

std::string valueOf(const UsdAttribute& attribute) {
    SdfAssetPath value;
    attribute.Get(&value);
    return value.GetAssetPath();
}

// Leaves the registry as it found it, whatever a test added.
struct Clean {
    std::vector<AssetPathAction> before = AssetPathActions::instance().actions();
    ~Clean() {
        AssetPathActions::instance().clear();
        for (AssetPathAction& a : before) AssetPathActions::instance().add(std::move(a));
    }
};

}  // namespace

USDCC_TEST(asset_path_actions_scheme) {
    using usdcc::usd::assetPathScheme;
    CHECK(assetPathScheme("webdav://studio/a.usd") == "webdav", "a URI");
    CHECK(assetPathScheme("WebDAVs://studio/a.usd") == "webdavs", "lowercased");
    CHECK(assetPathScheme("my-lib+x.v2://a") == "my-lib+x.v2", "the characters a scheme may have");
    CHECK(assetPathScheme("./props/a.usd").empty() && assetPathScheme("/abs/a.usd").empty(), "plain paths");
    CHECK(assetPathScheme("C://a.usd").empty() && assetPathScheme("C:/a.usd").empty(), "a Windows drive");
    CHECK(assetPathScheme("file:///C:/a.usd").empty(), "file:// is a local file");
    CHECK(assetPathScheme("../Crate@12/x://y").empty(), "\"://\" later in a path isn't a scheme");
}

USDCC_TEST(asset_path_actions_registry) {
    const Clean clean;
    AssetPathActions& actions = AssetPathActions::instance();
    actions.clear();
    CHECK(actions.add(action("a", "First")) && actions.add(action("b", "Second")), "added");
    CHECK(!actions.add(action("", "No id")) && !actions.add(action("c", "")), "an id and a label are needed");
    AssetPathAction noRun = action("d", "No run");
    noRun.run = nullptr;
    CHECK(!actions.add(noRun), "and run");

    CHECK(actions.add(action("a", "First again")), "the same id again");
    CHECK(actions.actions().size() == 2 && actions.actions()[0].label == "First again", "replaced, in its place");
    CHECK(actions.remove("a") && !actions.remove("a") && actions.actions().size() == 1, "removed once");
    CHECK(actions.find("b") && !actions.find("a"), "found by id");
}

// The app's own block: before the plugins', apart from them (a test's clear() keeps it), and not
// replaced by a plugin's command of the same id. Plugins' commands skip in-memory layers.
USDCC_TEST(asset_path_actions_built_in) {
    const Clean clean;
    AssetPathActions& actions = AssetPathActions::instance();
    actions.clear();
    actions.add(action("plugin", "Plugin's"));
    CHECK(actions.addBuiltIn(action("usdcc.test_show", "Show")), "a built-in one");
    CHECK(!actions.add(action("usdcc.test_show", "Not Mine")), "a plugin can't replace it");
    const AssetPathContext local = usdcc::usd::pickedPathContext("./a.usd");
    const auto found = actions.applicable(local);
    CHECK(found.size() == 2 && found[0].id == "usdcc.test_show" && found[0].builtIn && found[1].id == "plugin" &&
              !found[1].builtIn,
          "the built-in one first, marked");
    actions.clear();
    CHECK(actions.actions().empty() && actions.find("usdcc.test_show"), "clear() leaves the built-in ones");
    actions.add(action("plugin", "Plugin's"));
    const SdfLayerRefPtr memory = SdfLayer::CreateAnonymous(".usda");
    const auto inMemory = actions.applicable(usdcc::usd::pickedPathContext(memory->GetIdentifier()));
    CHECK(inMemory.size() == 1 && inMemory[0].builtIn, "an in-memory layer: the built-in ones only");
    CHECK(actions.remove("usdcc.test_show") && actions.builtIns().empty(), "removed");
}

USDCC_TEST(asset_path_actions_applicable) {
    const Clean clean;
    AssetPathActions& actions = AssetPathActions::instance();
    actions.clear();
    actions.add(action("any", "Any"));
    actions.add(action("lib", "Server", {"LIB"}));
    actions.add(action("local", "Local", {""}));
    AssetPathAction pinned = action("pinned", "Only pinned", {"lib"});
    pinned.applies = [](const AssetPathContext& c) { return c.assetPath.find('@') != std::string::npos; };
    actions.add(pinned);
    AssetPathAction greyed = action("greyed", "Greyed");
    greyed.disabled = [](const AssetPathContext&) { return std::optional<std::string>("You may not."); };
    actions.add(greyed);
    AssetPathAction broken = action("broken", "Broken");
    broken.applies = [](const AssetPathContext&) -> bool { throw std::runtime_error("oops"); };
    actions.add(broken);

    const AssetPathContext server = usdcc::usd::pickedPathContext("lib://show/Props/Crate@12/Crate.usd");
    CHECK(server.scheme == "lib", "the context's scheme");
    CHECK((ids(server) == std::vector<std::string>{"any", "lib", "pinned", "greyed"}),
          "a server path: every path's, the scheme's (given in capitals), applies; the broken one left out");
    const AssetPathContext local = usdcc::usd::pickedPathContext("./props/crate.usd");
    CHECK((ids(local) == std::vector<std::string>{"any", "local", "greyed"}), "a local file");

    const auto found = actions.applicable(local);
    CHECK(found.back().disabled && *found.back().disabled == "You may not.", "greyed, with its reason");
    CHECK(!found.front().disabled, "the others aren't");
}

USDCC_TEST(asset_path_actions_run) {
    const Clean clean;
    AssetPathActions& actions = AssetPathActions::instance();
    actions.clear();
    std::string seen;
    AssetPathAction ok = action("ok", "OK");
    ok.run = [&seen](const AssetPathContext& c) { seen = c.name(); };
    ok.confirm = "Approve {name} ({path})?";
    actions.add(ok);
    AssetPathAction fails = action("fails", "Fails");
    fails.run = [](const AssetPathContext&) { throw std::runtime_error("The server said no."); };
    actions.add(fails);
    // Removes itself while it runs, as a plugin reloading would.
    AssetPathAction leaves = action("leaves", "Leaves");
    leaves.run = [](const AssetPathContext&) { AssetPathActions::instance().remove("leaves"); };
    actions.add(leaves);

    const AssetPathContext context = usdcc::usd::pickedPathContext("lib://show/Props/Crate@12/Crate.usd");
    CHECK(!usdcc::usd::runAssetPathAction("ok", context) && seen == "Crate.usd", "ran, with the file's name");
    CHECK(usdcc::usd::confirmationText(*actions.find("ok"), context) ==
              "Approve Crate.usd (lib://show/Props/Crate@12/Crate.usd)?",
          "the question, filled in");
    const std::optional<std::string> error = usdcc::usd::runAssetPathAction("fails", context);
    CHECK(error && *error == "The server said no.", "its error comes back");
    CHECK(usdcc::usd::runAssetPathAction("gone", context), "a command that's gone says so");
    CHECK(!usdcc::usd::runAssetPathAction("leaves", context) && !actions.find("leaves"), "one that removes itself");
}

// Several paths at once (several Dependencies rows, docs/ASSET_PATH_ACTIONS.md §5.2): the
// commands every one has, greyed with the file that can't; run_many once, else run on each.
USDCC_TEST(asset_path_actions_many) {
    const Clean clean;
    AssetPathActions& actions = AssetPathActions::instance();
    actions.clear();
    std::vector<std::string> seen;
    int batches = 0;
    AssetPathAction each = action("each", "Each");
    each.run = [&seen](const AssetPathContext& c) { seen.push_back(c.name()); };
    each.confirm = "Approve {name}?";
    actions.add(each);
    AssetPathAction batch = action("batch", "Batch");
    batch.run = [&seen](const AssetPathContext& c) { seen.push_back("one " + c.name()); };
    batch.runMany = [&batches, &seen](const std::vector<AssetPathContext>& all) {
        ++batches;
        for (const AssetPathContext& c : all) seen.push_back(c.name());
    };
    actions.add(batch);
    actions.add(action("lib", "Server only", {"lib"}));
    AssetPathAction greyed = action("greyed", "Greyed");
    greyed.disabled = [](const AssetPathContext& c) -> std::optional<std::string> {
        if (c.name() == "b.usd") return std::string("Not here.");
        return std::nullopt;
    };
    actions.add(greyed);
    AssetPathAction stops = action("stops", "Stops");
    stops.run = [&seen](const AssetPathContext& c) {
        if (c.name() == "b.usd") throw std::runtime_error("b failed");
        seen.push_back(c.name());
    };
    actions.add(stops);

    const std::vector<AssetPathContext> files{usdcc::usd::pickedPathContext("lib://show/a.usd"),
                                              usdcc::usd::pickedPathContext("./b.usd"),
                                              usdcc::usd::pickedPathContext("./c.usd")};
    const auto found = actions.applicable(files);
    std::vector<std::string> foundIds;
    for (const auto& f : found) foundIds.push_back(f.id);
    CHECK((foundIds == std::vector<std::string>{"each", "batch", "greyed", "stops"}),
          "the ones every file has: the server's left out");
    CHECK(found.size() == 4 && found[2].disabled && *found[2].disabled == "b.usd: Not here." && !found[0].disabled,
          "greyed when one file is, naming it");

    CHECK(!usdcc::usd::runAssetPathAction("each", files) &&
              (seen == std::vector<std::string>{"a.usd", "b.usd", "c.usd"}),
          "no run_many: run on each");
    seen.clear();
    CHECK(!usdcc::usd::runAssetPathAction("batch", files) && batches == 1 &&
              (seen == std::vector<std::string>{"a.usd", "b.usd", "c.usd"}),
          "run_many once, with all");
    seen.clear();
    const std::optional<std::string> error = usdcc::usd::runAssetPathAction("stops", files);
    CHECK(error && *error == "b failed" && (seen == std::vector<std::string>{"a.usd"}), "stops at the first that fails");
    seen.clear();
    CHECK(!usdcc::usd::runAssetPathAction("batch", std::vector<AssetPathContext>{files[1]}) && batches == 1 &&
              (seen == std::vector<std::string>{"one b.usd"}),
          "one context: as one, run not run_many");

    CHECK(usdcc::usd::confirmationText(*actions.find("each"), files) == "Approve a.usd, b.usd and c.usd?",
          "the question lists them: %s", usdcc::usd::confirmationText(*actions.find("each"), files).c_str());
    std::vector<AssetPathContext> five = files;
    five.push_back(usdcc::usd::pickedPathContext("./d.usd"));
    five.push_back(usdcc::usd::pickedPathContext("./e.usd"));
    CHECK(usdcc::usd::confirmationText(*actions.find("each"), five) == "Approve a.usd, b.usd, c.usd and 2 more?",
          "the first three, and how many more: %s", usdcc::usd::confirmationText(*actions.find("each"), five).c_str());
}

// A command that asks what the user may do before the server has said (§6.2): greyed, "Asking
// the server…", marked so the menu updates; a local file's can() is true, and forget() a no-op.
USDCC_TEST(asset_path_actions_asking_the_server) {
    const Clean clean;
    AssetPathActions& actions = AssetPathActions::instance();
    actions.clear();
    AssetPathAction label = action("label", "Move Label");
    label.disabled = [](const AssetPathContext&) -> std::optional<std::string> { throw usdcc::usd::AskingServer(); };
    actions.add(label);
    AssetPathAction hidden = action("hidden", "Only If Allowed");
    hidden.applies = [](const AssetPathContext&) -> bool { throw usdcc::usd::AskingServer(); };
    actions.add(hidden);
    const AssetPathContext context = usdcc::usd::pickedPathContext("lib://show/a.usd");
    const auto found = actions.applicable(context);
    CHECK(found.size() == 2 && found[0].asking && found[0].disabled == std::string("Asking the server…") &&
              found[1].asking && found[1].disabled,
          "both greyed until the server says, applies too");
    const auto both = actions.applicable(std::vector<AssetPathContext>{usdcc::usd::pickedPathContext("./b.usd"), context});
    CHECK(both.size() == 2 && both[0].asking && both[0].disabled == std::string("b.usd: Asking the server…"),
          "for several, if one asks");

    const AssetPathContext local = usdcc::usd::pickedPathContext("./a.usd");
    CHECK(local.serverPath().empty() && context.serverPath() == "lib://show/a.usd", "the path a server knows");
    CHECK(local.can("anything"), "a local file: nothing to ask");
    local.forget();
}

namespace {

// ver:// paths pinned on their folder, as the asset server's; no server in usdcc's
// configuration, so asked with the whole URI. "down" in a path: the server fails.
class TestVersioning : public usdcc::assets::Versioning {
public:
    std::atomic<int> asked{0};
    usdcc::assets::Pin parse(const std::string& path) const override { return usdcc::assets::parseFolderPin(path); }
    std::string withPin(const std::string& path, const std::string& pin) const override {
        return usdcc::assets::withFolderPin(path, pin);
    }
    usdcc::assets::Revisions revisions(const usdcc::assets::Endpoint&, const std::string& path,
                                       usdcc::assets::Cancel&) override {
        ++asked;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (path.find("down") != std::string::npos) {
            return usdcc::assets::Revisions::failure(usdcc::assets::Status::Unreachable, "the tracker is down");
        }
        return usdcc::assets::Revisions::success({{"14", {}, 300, "ana", ""}, {"12", {"approved"}, 200, "ben", ""}});
    }
};

// What `context.revisions()` gives once the server has said, waiting for it here.
std::vector<usdcc::assets::Revision> revisionsOnceKnown(const AssetPathContext& context) {
    for (int i = 0; i < 500; ++i) {
        try {
            return context.revisions();
        } catch (const usdcc::usd::AskingServer&) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    return context.revisions();
}

}  // namespace

USDCC_TEST(asset_path_actions_revisions) {
    const auto versioning = std::make_shared<TestVersioning>();
    usdcc::assets::registerVersioning("ver", versioning);
    const AssetPathContext pinned = usdcc::usd::pickedPathContext("ver://lib/chars@approved/hero.usda");
    CHECK(pinned.versioning() == versioning && pinned.pin() == std::string("approved"), "its scheme's, and its pin");
    CHECK(pinned.withPin("12") == "ver://lib/chars@12/hero.usda" && pinned.withPin({}) == "ver://lib/chars/hero.usda",
          "pinned again, or to the newest");
    bool asking = false;
    try {
        pinned.revisions();
    } catch (const usdcc::usd::AskingServer&) {
        asking = true;
    }
    CHECK(asking, "the revisions never waited for: asking at first");
    const std::vector<usdcc::assets::Revision> revisions = revisionsOnceKnown(pinned);
    CHECK(revisions.size() == 2 && revisions[1].labels == std::vector<std::string>{"approved"}, "then known");
    CHECK(versioning->asked == 1, "asked once: %d", versioning->asked.load());

    // A relative path inside a pinned item follows its layer; one that names a pinned item doesn't.
    AssetPathContext inside = usdcc::usd::pickedPathContext("./tex/wood.png");
    inside.resolvedPath = "ver://lib/chars@12/tex/wood.png";
    CHECK(!inside.versioning() && !inside.pin(), "a relative path without a pin: nothing offered");
    AssetPathContext other = usdcc::usd::pickedPathContext("../props@approved/crate.usda");
    other.resolvedPath = "ver://lib/props@approved/crate.usda";
    CHECK(other.versioning() == versioning && other.pin() == std::string("approved"),
          "a relative path pinned itself: its pin");
    CHECK(other.withPin("12") == "../props@12/crate.usda", "pinned as written, relative still");
    CHECK(!usdcc::usd::pickedPathContext("lib://show/a.usd").versioning(), "a scheme without revisions");

    const AssetPathContext down = usdcc::usd::pickedPathContext("ver://lib/down/a.usda");
    std::string why;
    try {
        revisionsOnceKnown(down);
    } catch (const std::runtime_error& error) {
        why = error.what();
    }
    CHECK(why == "the tracker is down", "a server that couldn't say, why: %s", why.c_str());
    usdcc::assets::registerVersioning("ver", nullptr);
    CHECK(!pinned.versioning(), "taken away");
}

USDCC_TEST(asset_path_actions_attribute_context) {
    // The value written in a weaker sublayer, and the field showing it.
    const SdfLayerRefPtr weak = layerFrom("def Xform \"T\" {\n    asset tex = @./a.usda@\n}\n");
    const SdfLayerRefPtr root = SdfLayer::CreateAnonymous(".usda");
    root->SetSubLayerPaths({weak->GetIdentifier()});
    const UsdStageRefPtr stage = UsdStage::Open(root);
    const UsdAttribute attribute = stage->GetPrimAtPath(SdfPath("/T")).GetAttribute(TfToken("tex"));

    const AssetPathContext context = usdcc::usd::attributePathContext(attribute);
    CHECK(context.place == AssetPathContext::Place::AssetField && context.assetPath == "./a.usda", "the field's path");
    CHECK(context.sites.size() == 1 && context.sites[0].layer == weak->GetIdentifier() &&
              context.sites[0].path == SdfPath("/T.tex"),
          "written where the value is: the weaker layer");
    CHECK(context.scheme.empty() && !context.whyNotRewritable(), "a local file, rewritable");

    // No rewriter set: written directly.
    const usdcc::usd::AssetPathRewrite done = context.replacePath("Pin", "./a@12.usda");
    CHECK(done.changed == 1 && valueOf(attribute) == "./a@12.usda", "rewritten");

    // A rewriter set (the panel's undo step) is what's used.
    AssetPathContext again = usdcc::usd::attributePathContext(attribute);
    std::string step;
    again.rewriter = [&step](const std::string& what, const std::function<std::string(const std::string&)>&) {
        step = what;
        return usdcc::usd::AssetPathRewrite{};
    };
    again.replacePath("Use Newest", "./a.usda");
    CHECK(step == "Use Newest" && valueOf(attribute) == "./a@12.usda", "through the rewriter");

    // Written inside a referenced file: a site, refused with that reason.
    const SdfLayerRefPtr asset = layerFrom("def Xform \"R\" {\n    asset tex = @./b.usda@\n}\n");
    SdfPrimSpecHandle q = SdfCreatePrimInLayer(root, SdfPath("/Q"));
    q->GetReferenceList().Prepend(SdfReference(asset->GetIdentifier(), SdfPath("/R")));
    const AssetPathContext nested =
        usdcc::usd::attributePathContext(stage->GetPrimAtPath(SdfPath("/Q")).GetAttribute(TfToken("tex")));
    CHECK(nested.sites.size() == 1 && nested.sites[0].layer == asset->GetIdentifier(), "the referenced file's spec");
    CHECK(nested.whyNotRewritable() && nested.whyNotRewritable()->find("references or loads") != std::string::npos,
          "refused: %s", nested.whyNotRewritable().value_or("(allowed)").c_str());
}

USDCC_TEST(asset_path_actions_layer_context) {
    const SdfLayerRefPtr weak = SdfLayer::CreateAnonymous(".usda");
    const SdfLayerRefPtr root = SdfLayer::CreateAnonymous(".usda");
    root->SetSubLayerPaths({weak->GetIdentifier()});
    root->SetSubLayerOffset(SdfLayerOffset(7), 0);
    const UsdStageRefPtr stage = UsdStage::Open(root);

    const AssetPathContext rootRow = usdcc::usd::layerPathContext(stage, root->GetIdentifier(), "", "");
    CHECK(rootRow.sites.empty() && rootRow.whyNotRewritable(), "the root layer is written nowhere");

    const AssetPathContext row = usdcc::usd::layerPathContext(stage, weak->GetIdentifier(), root->GetIdentifier(),
                                                              weak->GetIdentifier());
    CHECK(row.place == AssetPathContext::Place::Layer && row.assetPath == weak->GetIdentifier(), "as written in its parent");
    CHECK(row.sites.size() == 1 && row.sites[0].kind == AssetPathSite::Kind::Sublayer && row.sites[0].layer == root->GetIdentifier(),
          "the parent's entry");
    const SdfLayerRefPtr other = SdfLayer::CreateAnonymous(".usda");
    CHECK(row.replacePath("Replace", other->GetIdentifier()).changed == 1, "rewritten");
    CHECK(root->GetSubLayerPaths()[0] == other->GetIdentifier() && root->GetSubLayerOffset(0) == SdfLayerOffset(7),
          "the entry replaced, its offset kept");

    // A sublayer whose file is missing has no open layer, and can still be pointed elsewhere.
    root->InsertSubLayerPath("./missing.usda", 1);
    const AssetPathContext missing =
        usdcc::usd::layerPathContext(stage, "/nowhere/missing.usda", root->GetIdentifier(), "./missing.usda");
    CHECK(missing.assetPath == "./missing.usda" && missing.resolvedPath == "/nowhere/missing.usda" && !missing.whyNotRewritable(),
          "a missing sublayer's entry");
    CHECK(missing.replacePath("Replace", "./found.usda").changed == 1 && root->GetSubLayerPaths()[1] == "./found.usda",
          "the missing entry rewritten");
}

USDCC_TEST(asset_path_actions_arc_and_file_context) {
    const SdfLayerRefPtr weak = layerFrom(
        "def Xform \"P\" ( prepend references = [@./a.usda@, @../x/a.usda@, @./b.usda@] ) {}\n"
        "def Xform \"T\" {\n    asset tex = @./a.usda@\n}\n");
    const SdfLayerRefPtr root = SdfLayer::CreateAnonymous(".usda");
    root->SetSubLayerPaths({weak->GetIdentifier()});
    const UsdStageRefPtr stage = UsdStage::Open(root);

    usdcc::usd::ArcInfo arc;
    arc.type = usdcc::usd::ArcInfo::Type::Reference;
    arc.assetPath = "./b.usda";
    arc.resolvedPath = "webdav://studio/props/b.usda";
    arc.origin = "test";
    arc.layerIdentifier = weak->GetIdentifier();
    arc.specPath = SdfPath("/P");
    const AssetPathContext arcContext = usdcc::usd::arcPathContext(stage, arc);
    CHECK(arcContext.place == AssetPathContext::Place::Arc && arcContext.scheme == "webdav" && arcContext.origin == "test",
          "a relative path on a server has the server's scheme");
    CHECK(arcContext.sites.size() == 1 && arcContext.sites[0].kind == AssetPathSite::Kind::Reference &&
              !arcContext.whyNotRewritable(),
          "its entry, rewritable");
    usdcc::usd::ArcInfo internal = arc;
    internal.assetPath.clear();
    CHECK(usdcc::usd::arcPathContext(stage, internal).sites.empty(), "an internal reference has no site");

    // A Dependencies row: one file, two spellings of it, in a reference list and a value.
    const auto names = [](const SdfLayerHandle&, const AssetPathSite& site) {
        return site.assetPath == "./a.usda" || site.assetPath == "../x/a.usda";
    };
    const AssetPathContext file =
        usdcc::usd::filePathContext(stage, "./a.usda", "/show/a.usda", {weak->GetIdentifier()}, names);
    CHECK(file.place == AssetPathContext::Place::Dependency && file.sites.size() == 3,
          "both spellings in /P, and /T.tex: %zu sites", file.sites.size());
    const usdcc::usd::AssetPathRewrite pinned =
        file.rewrite("Pin", [](const std::string& path) { return path.substr(0, path.size() - 5) + "@12.usda"; });
    CHECK(pinned.changed == 3, "each in its own spelling: %d", pinned.changed);
    const SdfReferenceListOp op = weak->GetFieldAs<SdfReferenceListOp>(SdfPath("/P"), SdfFieldKeys->References);
    CHECK(op.GetPrependedItems().size() == 3 && op.GetPrependedItems()[0].GetAssetPath() == "./a@12.usda" &&
              op.GetPrependedItems()[1].GetAssetPath() == "../x/a@12.usda" &&
              op.GetPrependedItems()[2].GetAssetPath() == "./b.usda",
          "the other file untouched");

    const AssetPathContext picked = usdcc::usd::pickedPathContext("webdav://studio/a.usd");
    CHECK(picked.whyNotRewritable() && *picked.whyNotRewritable() == "Not written in this stage.", "the Open dialog's");
    CHECK(picked.replacePath("Pin", "x").changed == 0, "and nothing to write");
}
