// Prim actions on many prims at once (prim_actions.h): each is one change notice and one
// undo step, whatever the count, and does what it did one prim at a time. Runs in
// usdcc_tests.
#include "test_harness.h"

#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/relationshipSpec.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/references.h>
#include <pxr/usd/usd/relationship.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdGeom/tokens.h>

#include <QUndoStack>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>

using usdcc::usd::Stage;
using usdcc::usd::StageChanges;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
namespace prim_actions = usdcc::usd::prim_actions;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
// /World with `count` cubes, /World/P0 ... and the notices the stage sends.
struct Many {
    UsdStageRefPtr usd = UsdStage::CreateInMemory();
    StageRefPtr stage = std::make_shared<Stage>(usd);
    UndoManager undo;
    std::vector<SdfPath> paths;
    int notices = 0;
    usdcc::core::Signal<const StageChanges&>::Connection counting;

    explicit Many(int count) {
        usd->DefinePrim(SdfPath("/World"), TfToken("Xform"));
        for (int i = 0; i < count; ++i) {
            paths.emplace_back("/World/P" + std::to_string(i));
            usd->DefinePrim(paths.back(), TfToken("Cube"));
        }
        counting = stage->changed.connect([this](const StageChanges&) { ++notices; });
    }
    QUndoStack* stack() { return undo.stack(stage); }
    bool visible(const SdfPath& path) const {
        return UsdGeomImageable(usd->GetPrimAtPath(path)).ComputeVisibility() != UsdGeomTokens->invisible;
    }
    bool visible(const char* path) const { return visible(SdfPath(path)); }
};

double msSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}
}  // namespace

USDCC_TEST(batch_edits_deactivate_many_is_one_notice) {
    Many m(1000);
    const auto start = std::chrono::steady_clock::now();
    CHECK(prim_actions::setActive(m.undo, m.stage, m.paths, false), "deactivates");
    std::printf("    deactivate 1000 prims: %.1f ms, %d notice(s)\n", msSince(start), m.notices);
    CHECK(m.notices == 1, "one notice: %d", m.notices);
    CHECK(m.stack()->count() == 1 && m.stack()->text(0) == QStringLiteral("Deactivate 1000 Prims"), "one undo step");
    bool allInactive = true;
    for (const SdfPath& path : m.paths) allInactive = allInactive && !m.usd->GetPrimAtPath(path).IsActive();
    CHECK(allInactive, "every one inactive");
    m.notices = 0;
    m.stack()->undo();
    CHECK(m.usd->GetPrimAtPath(m.paths.front()).IsActive() && m.usd->GetPrimAtPath(m.paths.back()).IsActive(), "undo");
    CHECK(m.notices == 1, "undo is one notice too: %d", m.notices);
    m.stack()->redo();
    CHECK(!m.usd->GetPrimAtPath(m.paths[500]).IsActive(), "redo");
}

USDCC_TEST(batch_edits_delete_many_is_one_notice) {
    Many m(1000);
    const std::string before = [&] {
        std::string text;
        m.usd->GetRootLayer()->ExportToString(&text);
        return text;
    }();
    const auto start = std::chrono::steady_clock::now();
    CHECK(prim_actions::deletePrims(m.undo, m.stage, m.paths).isEmpty(), "deletes");
    std::printf("    delete 1000 prims: %.1f ms, %d notice(s)\n", msSince(start), m.notices);
    CHECK(m.notices == 1, "one notice: %d", m.notices);
    CHECK(m.stack()->count() == 1 && m.stack()->text(0) == QStringLiteral("Delete 1000 Prims"), "one undo step");
    CHECK(!m.usd->GetPrimAtPath(m.paths.front()) && !m.usd->GetPrimAtPath(m.paths.back()) &&
              m.usd->GetPrimAtPath(SdfPath("/World")),
          "all gone, the parent stays");
    m.stack()->undo();
    std::string after;
    m.usd->GetRootLayer()->ExportToString(&after);
    CHECK(after == before && m.usd->GetPrimAtPath(m.paths[999]), "undo brings them all back");
}

USDCC_TEST(batch_edits_delete_drops_pointers_in_one_step) {
    Many m(50);
    // Pointers at the prims deleted, from prims that stay: one rel, one connection.
    const UsdPrim keeper = m.usd->DefinePrim(SdfPath("/Keeper"), TfToken("Xform"));
    UsdRelationship rel = keeper.CreateRelationship(TfToken("targets"));
    rel.SetTargets({m.paths[0], m.paths[1], SdfPath("/Keeper")});
    UsdAttribute input = keeper.CreateAttribute(TfToken("inputs:x"), SdfValueTypeNames->Float);
    input.SetConnections({m.paths[2].AppendProperty(TfToken("outputs:y"))});
    m.notices = 0;
    std::vector<SdfPath> gone(m.paths.begin(), m.paths.begin() + 10);
    CHECK(prim_actions::deletePrims(m.undo, m.stage, gone).isEmpty(), "deletes");
    SdfPathVector targets, sources;
    rel.GetTargets(&targets);
    input.GetConnections(&sources);
    CHECK(targets == SdfPathVector{SdfPath("/Keeper")} && sources.empty(), "the pointers at them dropped, the others kept");
    CHECK(m.stack()->count() == 1, "one undo step");
    CHECK(m.notices <= 2, "the delete, then the pointers: %d notices", m.notices);
    m.stack()->undo();
    rel.GetTargets(&targets);
    input.GetConnections(&sources);
    CHECK(targets.size() == 3 && sources.size() == 1 && m.usd->GetPrimAtPath(m.paths[0]), "undo restores both");
}

USDCC_TEST(batch_edits_hide_and_show_many_is_one_notice) {
    Many m(1000);
    CHECK(prim_actions::setVisible(m.undo, m.stage, m.paths, false), "hides");
    CHECK(m.notices == 1 && m.stack()->count() == 1, "one notice, one step: %d", m.notices);
    CHECK(!m.visible(m.paths[0]) && !m.visible(m.paths[999]), "hidden");
    m.notices = 0;
    CHECK(prim_actions::setVisible(m.undo, m.stage, m.paths, true), "shows");
    CHECK(m.notices == 1 && m.stack()->count() == 2, "one notice, one step: %d", m.notices);
    CHECK(m.visible(m.paths[0]) && m.visible(m.paths[999]), "shown");
    m.notices = 0;
    std::vector<SdfPath> some(m.paths.begin(), m.paths.begin() + 100);
    CHECK(prim_actions::showOnly(m.undo, m.stage, some), "show only");
    CHECK(m.notices == 1, "one notice: %d", m.notices);
    CHECK(m.visible(m.paths[0]) && m.visible(m.paths[99]) && !m.visible(m.paths[100]) && !m.visible(m.paths[999]),
          "those shown, the rest hidden");
}

// A hidden group only a reference brings: no spec on the stage's layers until one is
// made visible, and a block must not hide what an earlier one in it just showed.
USDCC_TEST(batch_edits_show_siblings_in_a_referenced_hidden_group) {
    const SdfLayerRefPtr asset = SdfLayer::CreateAnonymous("asset.usda");
    asset->ImportFromString(R"(#usda 1.0
def Xform "Asset" {
    def Xform "Group" ( ) {
        token visibility = "invisible"
        def Cube "a" { }
        def Cube "b" { }
        def Cube "c" { }
    }
}
)");
    const UsdStageRefPtr usd = UsdStage::CreateInMemory();
    usd->DefinePrim(SdfPath("/Ref"), TfToken("Xform")).GetReferences().AddReference(asset->GetIdentifier(), SdfPath("/Asset"));
    const StageRefPtr stage = std::make_shared<Stage>(usd);
    UndoManager undo;
    const auto visible = [&](const char* path) {
        return UsdGeomImageable(usd->GetPrimAtPath(SdfPath(path))).ComputeVisibility() != UsdGeomTokens->invisible;
    };
    CHECK(!visible("/Ref/Group/a") && !visible("/Ref/Group/b"), "hidden by the group");
    CHECK(prim_actions::setVisible(undo, stage, {SdfPath("/Ref/Group/a"), SdfPath("/Ref/Group/b")}, true), "shows two");
    CHECK(visible("/Ref/Group/a") && visible("/Ref/Group/b") && !visible("/Ref/Group/c"),
          "both shown, the third still hidden: a %d b %d c %d", visible("/Ref/Group/a"), visible("/Ref/Group/b"),
          visible("/Ref/Group/c"));
    undo.stack(stage)->undo();
    CHECK(!visible("/Ref/Group/a") && !visible("/Ref/Group/b"), "undo");

    CHECK(prim_actions::setVisible(undo, stage, {SdfPath("/Ref/Group"), SdfPath("/Ref/Group/a")}, true),
          "shows a group and a prim in it");
    CHECK(visible("/Ref/Group/a") && visible("/Ref/Group/b") && visible("/Ref/Group/c"), "the whole group shows");
}

USDCC_TEST(batch_edits_top_most_in_tree_order) {
    Many m(0);
    for (const char* path : {"/World/b", "/World/a", "/World/a/x", "/World/c", "/World/a/x/y", "/Other"}) {
        m.usd->DefinePrim(SdfPath(path), TfToken("Xform"));
    }
    // Children in the order b, a, c, as the Outliner shows them.
    const std::vector<SdfPath> picked{SdfPath("/World/c"), SdfPath("/World/a/x/y"), SdfPath("/Other"), SdfPath("/World/a"),
                                      SdfPath("/World/b"), SdfPath("/World/a"), SdfPath("/World/a/x")};
    const prim_actions::DeletePlan plan = prim_actions::planDelete(m.usd, picked);
    std::vector<std::string> order;
    for (const auto& prim : plan.prims) order.push_back(prim.path.GetString());
    CHECK((order == std::vector<std::string>{"/World/b", "/World/a", "/World/c", "/Other"}),
          "the top ones, once each, in tree order: %s %s %s %s", order.size() > 0 ? order[0].c_str() : "",
          order.size() > 1 ? order[1].c_str() : "", order.size() > 2 ? order[2].c_str() : "",
          order.size() > 3 ? order[3].c_str() : "");
}

USDCC_TEST(batch_edits_apply_schema_to_many) {
    Many m(500);
    CHECK(prim_actions::applySchema(m.undo, m.stage, m.paths, "CollectionAPI:look", /*addAttributes=*/true), "applies");
    const UsdPrim last = m.usd->GetPrimAtPath(m.paths[499]);
    CHECK(last.GetAppliedSchemas() == TfTokenVector{TfToken("CollectionAPI:look")}, "on every one");
    const UsdAttribute rule = last.GetAttribute(TfToken("collection:look:expansionRule"));
    CHECK(rule && rule.HasAuthoredValue(), "with its attributes authored");
    CHECK(m.stack()->count() == 1, "one step");
    CHECK(m.notices == 2, "the schemas, then their attributes: %d notices", m.notices);
    m.stack()->undo();
    CHECK(m.usd->GetPrimAtPath(m.paths[0]).GetAppliedSchemas().empty() &&
              !m.usd->GetPrimAtPath(m.paths[499]).GetAttribute(TfToken("collection:look:expansionRule")).HasAuthoredValue(),
          "undo");
}

// Timings on a generated stage of 10,000 cubes in 100 groups, each bound to one of 10
// materials, acting on 1,000 of them. Prints, checks nothing; runs only with
// USDCC_BENCHMARK set, as the numbers in the pull request were measured.
USDCC_TEST(batch_edits_benchmark) {
    if (!std::getenv("USDCC_BENCHMARK")) return;
    const UsdStageRefPtr usd = UsdStage::CreateInMemory();
    {
        const SdfChangeBlock block;
        for (const char* parent : {"/World", "/Looks"}) {  // defs, not the overs SdfCreatePrimInLayer() makes
            const SdfPrimSpecHandle spec = SdfCreatePrimInLayer(usd->GetRootLayer(), SdfPath(parent));
            spec->SetSpecifier(SdfSpecifierDef);
            spec->SetTypeName("Scope");
        }
        for (int m = 0; m < 10; ++m) {
            const SdfPrimSpecHandle material = SdfCreatePrimInLayer(usd->GetRootLayer(), SdfPath("/Looks/M" + std::to_string(m)));
            material->SetSpecifier(SdfSpecifierDef);
            material->SetTypeName("Material");
        }
        for (int g = 0; g < 100; ++g) {
            const std::string group = "/World/G" + std::to_string(g);
            SdfPrimSpecHandle spec = SdfCreatePrimInLayer(usd->GetRootLayer(), SdfPath(group));
            spec->SetSpecifier(SdfSpecifierDef);
            spec->SetTypeName("Xform");
            for (int c = 0; c < 100; ++c) {
                SdfPrimSpecHandle cube = SdfPrimSpec::New(spec, "C" + std::to_string(c), SdfSpecifierDef, "Cube");
                SdfRelationshipSpecHandle rel = SdfRelationshipSpec::New(cube, "material:binding");
                rel->GetTargetPathList().Prepend(SdfPath("/Looks/M" + std::to_string(c % 10)));
            }
        }
    }
    const StageRefPtr stage = std::make_shared<Stage>(usd);
    UndoManager undo;
    int notices = 0;
    const auto counting = stage->changed.connect([&](const StageChanges&) { ++notices; });
    std::vector<SdfPath> picked;  // the first ten groups' cubes
    for (int g = 0; g < 10; ++g) {
        for (int c = 0; c < 100; ++c) picked.emplace_back("/World/G" + std::to_string(g) + "/C" + std::to_string(c));
    }
    std::vector<SdfPath> everything;  // every group and cube, as Select All holds them
    for (int g = 0; g < 100; ++g) {
        everything.emplace_back("/World/G" + std::to_string(g));
        for (int c = 0; c < 100; ++c) everything.emplace_back("/World/G" + std::to_string(g) + "/C" + std::to_string(c));
    }
    const auto time = [&](const char* what, const std::function<void()>& run) {
        notices = 0;
        const auto start = std::chrono::steady_clock::now();
        run();
        std::printf("    %-44s %9.1f ms  %5d notice(s)\n", what, msSince(start), notices);
    };
    time("deactivate 1,000", [&] { prim_actions::setActive(undo, stage, picked, false); });
    time("  undo", [&] { undo.stack(stage)->undo(); });
    time("hide 1,000", [&] { prim_actions::setVisible(undo, stage, picked, false); });
    time("show 1,000", [&] { prim_actions::setVisible(undo, stage, picked, true); });
    time("show only 1,000", [&] { prim_actions::showOnly(undo, stage, picked); });
    time("delete 1,000 (bound to materials)", [&] { prim_actions::deletePrims(undo, stage, picked); });
    time("  undo", [&] { undo.stack(stage)->undo(); });
    time("delete a material 1,000 cubes point at", [&] { prim_actions::deletePrims(undo, stage, {SdfPath("/Looks/M0")}); });
    time("  undo", [&] { undo.stack(stage)->undo(); });
    time("apply CollectionAPI to 1,000", [&] { prim_actions::applySchema(undo, stage, picked, "CollectionAPI:look", true); });
    time("drag-move check, 1,000 prims", [&] { prim_actions::whyNotDrop(usd, picked, SdfPath("/World/G50")); });
    time("delete plan, 10,100 prims (Select All)", [&] { prim_actions::planDelete(usd, everything); });
}
