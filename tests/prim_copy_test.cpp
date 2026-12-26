// Copying prims in a stage and between two (docs/in-progress/CROSS_STAGE.md §4.1, §8 and §8.1):
// what a snapshot takes, and what a copy of it writes. Runs in usdcc_tests.
#include "test_harness.h"

#include "usdcc/usd/prim_copy.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/usd/ar/defaultResolverContext.h>
#include <pxr/usd/sdf/attributeSpec.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/layerUtils.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/relationshipSpec.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/relationship.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/variantSets.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformCache.h>
#include <pxr/usd/usdGeom/xformable.h>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QUndoStack>

#include <algorithm>
#include <cmath>

using usdcc::usd::Stage;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
using namespace usdcc::usd::prim_copy;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {

// `text` as a USDA file: every brace on a line of its own, which lets a test write a prim
// in one line.
std::string usda(const std::string& text) {
    std::string out = "#usda 1.0\n";
    for (const char c : text) {
        if (c == '}') out += '\n';
        out += c;
        if (c == '{' || c == '}') out += '\n';
    }
    return out;
}

// A stage whose root layer is `text`, and optionally a session layer of `session`.
StageRefPtr stageOf(const std::string& text, const std::string& session = {}) {
    const SdfLayerRefPtr root = SdfLayer::CreateAnonymous("root.usda");
    if (!root->ImportFromString(usda(text))) return nullptr;
    SdfLayerRefPtr above;
    if (!session.empty()) {
        above = SdfLayer::CreateAnonymous("session.usda");
        if (!above->ImportFromString(usda(session))) return nullptr;
    }
    const UsdStageRefPtr stage = above ? UsdStage::Open(root, above) : UsdStage::Open(root);
    return stage ? std::make_shared<Stage>(stage) : nullptr;
}

UsdPrim primAt(const StageRefPtr& stage, const char* path) {
    return stage ? stage->usdStage()->GetPrimAtPath(SdfPath(path)) : UsdPrim();
}

GfVec3d localPlace(const StageRefPtr& stage, const char* path) {
    GfMatrix4d local(1.0);
    bool resets = false;
    UsdGeomXformable(primAt(stage, path)).GetLocalTransformation(&local, &resets, UsdTimeCode(0.0));
    return local.ExtractTranslation();
}

GfVec3d worldPlace(const StageRefPtr& stage, const char* path) {
    return UsdGeomXformCache(UsdTimeCode(0.0)).GetLocalToWorldTransform(primAt(stage, path)).ExtractTranslation();
}

bool sameSpot(const GfVec3d& a, const GfVec3d& b) { return GfIsClose(a, b, 1e-6); }

std::string text(const GfVec3d& v) { return TfStringPrintf("(%g, %g, %g)", v[0], v[1], v[2]); }

std::vector<SdfPath> targetsOf(const StageRefPtr& stage, const char* prim, const char* relationship) {
    SdfPathVector targets;
    primAt(stage, prim).GetRelationship(TfToken(relationship)).GetTargets(&targets);
    return targets;
}

bool has(const std::vector<SdfPath>& paths, const char* path) {
    return std::find(paths.begin(), paths.end(), SdfPath(path)) != paths.end();
}

bool writeFile(const QString& path, const char* content) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) >= 0;
}

constexpr Form kForms[] = {Form::Authored, Form::Flattened};
const char* name(Form form) { return form == Form::Authored ? "authored" : "flattened"; }

}  // namespace

// What the session layer says stays behind (§8): a prim hidden there arrives visible, and one
// that is only there can't be copied.
USDCC_TEST(prim_copy_leaves_the_session_layer) {
    const StageRefPtr from = stageOf(R"(def Xform "World" { def Xform "Chair" { def Cube "Seat" {} } })",
                                     R"(over "World" {
                                            over "Chair" { token visibility = "invisible" }
                                            def Scope "Gizmo" {}
                                        })");
    CHECK(from && UsdGeomImageable(primAt(from, "/World/Chair")).ComputeVisibility() == UsdGeomTokens->invisible,
          "the source's chair isn't hidden to begin with");
    for (const Form form : kForms) {
        const StageRefPtr to = stageOf(R"(def Xform "Set" {})");
        UndoManager undo;
        const Snapshot snapshot = copySnapshot(from, {SdfPath("/World/Chair")}, form);
        CHECK(snapshot.ok(), "%s: no snapshot: %s", name(form), qPrintable(snapshot.error));
        const Copied copied = copyPrims(undo, to, snapshot, SdfPath("/Set"));
        CHECK(copied.ok() && copied.prims == std::vector<SdfPath>({SdfPath("/Set/Chair")}), "%s: not copied: %s", name(form),
              qPrintable(copied.error));
        const UsdPrim chair = primAt(to, "/Set/Chair");
        CHECK(chair && primAt(to, "/Set/Chair/Seat").GetTypeName() == "Cube", "%s: the chair isn't whole", name(form));
        CHECK(chair && UsdGeomImageable(chair).ComputeVisibility() == UsdGeomTokens->inherited &&
                  !chair.GetAttribute(UsdGeomTokens->visibility).HasAuthoredValue(),
              "%s: the session's visibility came along", name(form));
        CHECK(!copySnapshot(from, {SdfPath("/World/Gizmo")}, form).ok(), "%s: a prim of the session layer was copied",
              name(form));
    }
    CHECK(!copySnapshot(from, {SdfPath("/Nope")}).ok(), "a prim that isn't there was copied");
}

// Animation keeps its length in seconds (§8): samples at 24 frames a second, in a stage of 30.
// And the whole copy is one undo step.
USDCC_TEST(prim_copy_scales_time_to_the_frame_rate) {
    const StageRefPtr from = stageOf(R"((timeCodesPerSecond = 24)
        def Xform "World" {
            def Xform "Chair" {
                double3 xformOp:translate.timeSamples = { 0: (0, 0, 0), 24: (1, 0, 0), 48: (2, 0, 0) }
                uniform token[] xformOpOrder = ["xformOp:translate"]
            }
        })");
    CHECK(from != nullptr, "the source didn't parse");
    for (const Form form : kForms) {
        const StageRefPtr to = stageOf(R"((timeCodesPerSecond = 30)
            def Xform "Set" {})");
        std::string before;
        to->usdStage()->GetRootLayer()->ExportToString(&before);
        UndoManager undo;
        const Copied copied = copyPrims(undo, to, copySnapshot(from, {SdfPath("/World/Chair")}, form), SdfPath("/Set"));
        CHECK(copied.ok(), "%s: not copied: %s", name(form), qPrintable(copied.error));
        std::vector<double> times;
        primAt(to, "/Set/Chair").GetAttribute(TfToken("xformOp:translate")).GetTimeSamples(&times);
        CHECK(times == std::vector<double>({0.0, 30.0, 60.0}), "%s: %zu samples, the last at %g", name(form), times.size(),
              times.empty() ? -1.0 : times.back());
        GfVec3d value(0.0);
        primAt(to, "/Set/Chair").GetAttribute(TfToken("xformOp:translate")).Get(&value, UsdTimeCode(30.0));
        CHECK(sameSpot(value, GfVec3d(1, 0, 0)), "%s: after one second it is at %s", name(form), text(value).c_str());

        QUndoStack* stack = undo.stack(to);
        CHECK(stack && stack->count() == 1 && stack->text(0) == "Paste Chair", "%s: not one undo step named for the prim",
              name(form));
        if (stack) {
            stack->undo();
            std::string after;
            to->usdStage()->GetRootLayer()->ExportToString(&after);
            CHECK(after == before && !primAt(to, "/Set/Chair"), "%s: undo didn't take the copy back", name(form));
        }
    }
    // The same rate on both sides: the samples stay where they are.
    const StageRefPtr same = stageOf(R"((timeCodesPerSecond = 24)
        def Xform "Set" {})");
    UndoManager undo;
    CHECK(copyPrims(undo, same, copySnapshot(from, {SdfPath("/World/Chair")}), SdfPath("/Set")).ok(), "not copied");
    std::vector<double> times;
    primAt(same, "/Set/Chair").GetAttribute(TfToken("xformOp:translate")).GetTimeSamples(&times);
    CHECK(times == std::vector<double>({0.0, 24.0, 48.0}), "the samples moved between two stages of one frame rate");
}

// The three places a copy can land (§8.1), from under a moved parent to under another one.
USDCC_TEST(prim_copy_places) {
    const char* source = R"(def Xform "World" {
        def Xform "Set" {
            double3 xformOp:translate = (10, 0, 0)
            uniform token[] xformOpOrder = ["xformOp:translate"]
            def Xform "Chair" {
                double3 xformOp:translate = (1, 2, 3)
                uniform token[] xformOpOrder = ["xformOp:translate"]
            }
            def Xform "Table" {
                double3 xformOp:translate = (4, 2, 3)
                uniform token[] xformOpOrder = ["xformOp:translate"]
            }
        }
    })";
    const char* target = R"(def Xform "Room" {
        double3 xformOp:translate = (0, 5, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    })";
    const StageRefPtr from = stageOf(source);
    CHECK(from != nullptr, "the source didn't parse");
    const std::vector<SdfPath> both = {SdfPath("/World/Set/Chair"), SdfPath("/World/Set/Table")};
    for (const Form form : kForms) {
        const Snapshot snapshot = copySnapshot(from, both, form);
        CHECK(snapshot.ok() && snapshot.roots.size() == 2, "%s: no snapshot: %s", name(form), qPrintable(snapshot.error));
        {
            const StageRefPtr to = stageOf(target);
            UndoManager undo;
            Options options;
            options.place = Place::World;
            const Copied copied = copyPrims(undo, to, snapshot, SdfPath("/Room"), options);
            CHECK(copied.ok() && copied.notes.empty(), "%s: not copied where it stood: %s", name(form), qPrintable(copied.error));
            CHECK(sameSpot(worldPlace(to, "/Room/Chair"), GfVec3d(11, 2, 3)) && sameSpot(localPlace(to, "/Room/Chair"), GfVec3d(11, -3, 3)),
                  "%s: where it stood is %s in the world", name(form), text(worldPlace(to, "/Room/Chair")).c_str());
            CHECK(sameSpot(worldPlace(to, "/Room/Table"), GfVec3d(14, 2, 3)), "%s: the table is at %s in the world", name(form),
                  text(worldPlace(to, "/Room/Table")).c_str());
        }
        {
            const StageRefPtr to = stageOf(target);
            UndoManager undo;
            Options options;
            options.place = Place::Local;
            CHECK(copyPrims(undo, to, snapshot, SdfPath("/Room"), options).ok(), "%s: not copied with its own transform", name(form));
            CHECK(sameSpot(localPlace(to, "/Room/Chair"), GfVec3d(1, 2, 3)), "%s: its own transform is %s", name(form),
                  text(localPlace(to, "/Room/Chair")).c_str());
        }
        {
            const StageRefPtr to = stageOf(target);
            UndoManager undo;
            Options options;
            options.place = Place::Origin;
            CHECK(copyPrims(undo, to, snapshot, SdfPath("/Room"), options).ok(), "%s: not copied to the origin", name(form));
            // The first is at the parent's origin, the second keeps its place from the first.
            CHECK(sameSpot(localPlace(to, "/Room/Chair"), GfVec3d(0, 0, 0)) && sameSpot(localPlace(to, "/Room/Table"), GfVec3d(3, 0, 0)),
                  "%s: at the origin the chair is at %s and the table at %s", name(form), text(localPlace(to, "/Room/Chair")).c_str(),
                  text(localPlace(to, "/Room/Table")).c_str());
        }
    }

    // Under an animated parent: its own ops stay, and one op ahead of them places it for the
    // frame shown, with a line to say so.
    const StageRefPtr moving = stageOf(R"(def Xform "World" {
        def Xform "Set" {
            double3 xformOp:translate.timeSamples = { 0: (10, 0, 0), 10: (20, 0, 0) }
            uniform token[] xformOpOrder = ["xformOp:translate"]
            def Xform "Chair" {
                double3 xformOp:translate = (1, 2, 3)
                uniform token[] xformOpOrder = ["xformOp:translate"]
            }
        }
    })");
    const StageRefPtr to = stageOf(target);
    UndoManager undo;
    const Copied copied = copyPrims(undo, to, copySnapshot(moving, {SdfPath("/World/Set/Chair")}), SdfPath("/Room"));
    CHECK(copied.ok() && copied.notes.size() == 1, "an animated parent: %zu notes, %s", copied.notes.size(), qPrintable(copied.error));
    VtTokenArray order;
    primAt(to, "/Room/Chair").GetAttribute(UsdGeomTokens->xformOpOrder).Get(&order);
    CHECK(order.size() == 2 && order[0] == "xformOp:transform:placement" && order[1] == "xformOp:translate",
          "the placement isn't an op of its own ahead of the prim's");
    CHECK(sameSpot(worldPlace(to, "/Room/Chair"), GfVec3d(11, 2, 3)), "under an animated parent it lands at %s",
          text(worldPlace(to, "/Room/Chair")).c_str());
}

// A copy keeps the same references (§4.1): the reference and the overrides on it, and the
// geometry itself only when flattening was asked for.
USDCC_TEST(prim_copy_keeps_references) {
    const SdfLayerRefPtr asset = SdfLayer::CreateAnonymous("asset.usda");
    CHECK(asset->ImportFromString(usda(R"(def Xform "Asset" {
            def Sphere "Ball" {
                double radius = 3
                custom int tag = 7
            }
        })")),
          "the asset didn't parse");
    const StageRefPtr from = stageOf(TfStringPrintf(R"(def Xform "World" {
        def "Hero" (references = @%s@</Asset>) {
            over "Ball" { double radius = 5 }
        }
        def "Lost" (references = @./nowhere.usda@</Gone>) {}
    })",
                                                    asset->GetIdentifier().c_str()));
    CHECK(from && primAt(from, "/World/Hero/Ball"), "the source doesn't compose");

    const auto radiusAndTag = [](const StageRefPtr& stage, const char* path) {
        double radius = 0;
        int tag = 0;
        const UsdPrim ball = primAt(stage, path);
        if (ball) {
            ball.GetAttribute(TfToken("radius")).Get(&radius);
            ball.GetAttribute(TfToken("tag")).Get(&tag);
        }
        return std::make_pair(radius, tag);
    };
    {
        const StageRefPtr to = stageOf(R"(def Xform "Set" {})");
        UndoManager undo;
        const Copied copied = copyPrims(undo, to, copySnapshot(from, {SdfPath("/World/Hero")}), SdfPath("/Set"));
        CHECK(copied.ok(), "as authored: %s", qPrintable(copied.error));
        const SdfLayerHandle layer = to->usdStage()->GetRootLayer();
        const SdfPrimSpecHandle hero = layer->GetPrimAtPath(SdfPath("/Set/Hero"));
        CHECK(hero && hero->HasReferences(), "as authored: the copy has no reference");
        const SdfPrimSpecHandle ball = layer->GetPrimAtPath(SdfPath("/Set/Hero/Ball"));
        CHECK(ball && ball->GetSpecifier() == SdfSpecifierOver && !layer->GetAttributeAtPath(SdfPath("/Set/Hero/Ball.tag")),
              "as authored: the referenced geometry was written out");
        CHECK(radiusAndTag(to, "/Set/Hero/Ball") == std::make_pair(5.0, 7), "as authored: the override or the asset is missing");
    }
    {
        const StageRefPtr to = stageOf(R"(def Xform "Set" {})");
        UndoManager undo;
        const Copied copied = copyPrims(undo, to, copySnapshot(from, {SdfPath("/World/Hero")}, Form::Flattened), SdfPath("/Set"));
        CHECK(copied.ok(), "flattened: %s", qPrintable(copied.error));
        const SdfLayerHandle layer = to->usdStage()->GetRootLayer();
        const SdfPrimSpecHandle hero = layer->GetPrimAtPath(SdfPath("/Set/Hero"));
        CHECK(hero && !hero->HasReferences() && layer->GetAttributeAtPath(SdfPath("/Set/Hero/Ball.tag")),
              "flattened: the copy still leans on the asset");
        CHECK(radiusAndTag(to, "/Set/Hero/Ball") == std::make_pair(5.0, 7), "flattened: a value is missing");
    }
    {
        // A reference the source itself can't find is copied as it is, not refused.
        const StageRefPtr to = stageOf(R"(def Xform "Set" {})");
        UndoManager undo;
        const Snapshot snapshot = copySnapshot(from, {SdfPath("/World/Lost")});
        CHECK(snapshot.ok() && snapshot.missingFiles.size() == 1, "the broken reference isn't noted: %zu", snapshot.missingFiles.size());
        const Copied copied = copyPrims(undo, to, snapshot, SdfPath("/Set"));
        const SdfPrimSpecHandle lost = to->usdStage()->GetRootLayer()->GetPrimAtPath(SdfPath("/Set/Lost"));
        CHECK(copied.ok() && lost && lost->HasReferences(), "a reference broken in the source wasn't copied: %s",
              qPrintable(copied.error));
    }
}

// A prop inside a referenced set has no reference of its own to keep: what the set's file
// says of it is merged with the stage's overrides, as nothing above it comes along.
USDCC_TEST(prim_copy_merges_what_comes_from_above) {
    const SdfLayerRefPtr set = SdfLayer::CreateAnonymous("set.usda");
    CHECK(set->ImportFromString(usda(R"(def Xform "Set" {
            def Xform "Chair" {
                rel proxy = </Set/Table>
                rel geo = </Set/Chair/Geo>
                def Cube "Geo" { double size = 2 }
            }
            def Xform "Table" {}
        })")),
          "the set didn't parse");
    const StageRefPtr from = stageOf(TfStringPrintf(R"(def Xform "World" {
        def "Set" (references = @%s@</Set>) {
            over "Chair" {
                double3 xformOp:translate = (1, 0, 0)
                uniform token[] xformOpOrder = ["xformOp:translate"]
            }
        }
    })",
                                                    set->GetIdentifier().c_str()));
    CHECK(from && primAt(from, "/World/Set/Chair/Geo"), "the source doesn't compose");
    const Snapshot snapshot = copySnapshot(from, {SdfPath("/World/Set/Chair")});
    CHECK(snapshot.ok() && has(snapshot.outside, "/World/Set/Table") && snapshot.outside.size() == 1,
          "the snapshot doesn't say what it points at outside: %s", qPrintable(snapshot.error));

    const StageRefPtr to = stageOf(R"(def Xform "Dest" {})");
    UndoManager undo;
    const Copied copied = copyPrims(undo, to, snapshot, SdfPath("/Dest"));
    CHECK(copied.ok(), "not copied: %s", qPrintable(copied.error));
    const SdfLayerHandle layer = to->usdStage()->GetRootLayer();
    const SdfPrimSpecHandle chair = layer->GetPrimAtPath(SdfPath("/Dest/Chair"));
    CHECK(chair && chair->GetSpecifier() == SdfSpecifierDef && chair->GetTypeName() == "Xform" && !chair->HasReferences(),
          "the copy isn't a prim of its own");
    double size = 0;
    CHECK(primAt(to, "/Dest/Chair/Geo") && primAt(to, "/Dest/Chair/Geo").GetAttribute(TfToken("size")).Get(&size) && size == 2,
          "what the set's file says didn't come along");
    CHECK(sameSpot(localPlace(to, "/Dest/Chair"), GfVec3d(1, 0, 0)), "the stage's override didn't come along");
    // A path into the copy follows it; one to a prim left behind is the source's, kept.
    CHECK(targetsOf(to, "/Dest/Chair", "geo") == std::vector<SdfPath>({SdfPath("/Dest/Chair/Geo")}), "a path inside the copy didn't follow it");
    CHECK(targetsOf(to, "/Dest/Chair", "proxy") == std::vector<SdfPath>({SdfPath("/World/Set/Table")}) &&
              copied.outside == std::vector<SdfPath>({SdfPath("/World/Set/Table")}),
          "a path out of the copy isn't the source's");

    const StageRefPtr cleared = stageOf(R"(def Xform "Dest" {})");
    Options options;
    options.outside = Outside::Clear;
    const Copied second = copyPrims(undo, cleared, snapshot, SdfPath("/Dest"), options);
    CHECK(second.ok() && second.outside.empty() && targetsOf(cleared, "/Dest/Chair", "proxy").empty() &&
              targetsOf(cleared, "/Dest/Chair", "geo").size() == 1,
          "Outside::Clear left a path out of the copy, or took one inside it");
}

// Paths between the copied prims follow them, a name that is taken gets a number, and what
// the prims need comes along: the class they inherit, and the material they're bound to.
USDCC_TEST(prim_copy_paths_follow_and_names_are_free) {
    const char* source = R"(def Xform "World" {
        def Scope "Looks" {
            def Material "Wood" {
                token outputs:surface.connect = </World/Looks/Wood/Surface.outputs:surface>
                def Shader "Surface" { token outputs:surface }
            }
        }
        def Xform "A" (inherits = </_class_A>) {
            double size = 1
            rel friend = </World/B>
            rel material:binding = </World/Looks/Wood>
            rel stranger = </World/Other>
            def Cube "Leg" {}
        }
        def Xform "B" { double size.connect = </World/A.size> }
        def Xform "Other" {}
    }
    class "_class_A" { custom int tag = 4 })";
    const StageRefPtr from = stageOf(source);
    CHECK(from != nullptr, "the source didn't parse");
    // /World/A/Leg is under /World/A: it comes with it, not twice.
    const std::vector<SdfPath> picked = {SdfPath("/World/A"), SdfPath("/World/A/Leg"), SdfPath("/World/B")};
    for (const Form form : kForms) {
        const Snapshot snapshot = copySnapshot(from, picked, form);
        CHECK(snapshot.ok() && snapshot.roots.size() == 2 && snapshot.materials.size() == 1, "%s: %zu roots, %zu materials: %s",
              name(form), snapshot.roots.size(), snapshot.materials.size(), qPrintable(snapshot.error));
        const StageRefPtr to = stageOf(R"(def Xform "Set" { def Cube "A" {} })");
        UndoManager undo;
        const Copied copied = copyPrims(undo, to, snapshot, SdfPath("/Set"));
        CHECK(copied.ok() && copied.prims == std::vector<SdfPath>({SdfPath("/Set/A1"), SdfPath("/Set/B")}),
              "%s: not copied to A1 and B: %s", name(form), qPrintable(copied.error));
        CHECK(primAt(to, "/Set/A").GetTypeName() == "Cube" && primAt(to, "/Set/A1/Leg"), "%s: the stage's own A changed", name(form));
        CHECK(targetsOf(to, "/Set/A1", "friend") == std::vector<SdfPath>({SdfPath("/Set/B")}), "%s: A's path to B didn't follow",
              name(form));
        SdfPathVector connections;
        primAt(to, "/Set/B").GetAttribute(TfToken("size")).GetConnections(&connections);
        CHECK(connections == SdfPathVector({SdfPath("/Set/A1.size")}), "%s: B's connection to A didn't follow", name(form));
        CHECK(targetsOf(to, "/Set/A1", "stranger") == std::vector<SdfPath>({SdfPath("/World/Other")}) &&
                  has(copied.outside, "/World/Other"),
              "%s: the path to a prim left behind changed", name(form));
        // The material is beside the prims, its own connection inside it.
        CHECK(targetsOf(to, "/Set/A1", "material:binding") == std::vector<SdfPath>({SdfPath("/Set/Wood")}) &&
                  has(copied.companions, "/Set/Wood"),
              "%s: the material didn't come along", name(form));
        connections.clear();
        primAt(to, "/Set/Wood").GetAttribute(TfToken("outputs:surface")).GetConnections(&connections);
        CHECK(connections == SdfPathVector({SdfPath("/Set/Wood/Surface.outputs:surface")}), "%s: the material's own connection broke",
              name(form));
        int tag = 0;
        CHECK(primAt(to, "/Set/A1").GetAttribute(TfToken("tag")).Get(&tag) && tag == 4, "%s: what A inherits is missing", name(form));
        if (form == Form::Authored) {
            CHECK(has(copied.companions, "/Set/_class_A") && primAt(to, "/Set/A1").HasAuthoredInherits(),
                  "as authored: the class didn't come along as a class");
        }

        // Without the materials the binding is a path out of the copy.
        const StageRefPtr bare = stageOf(R"(def Xform "Set" {})");
        Options options;
        options.copyMaterials = false;
        const Copied second = copyPrims(undo, bare, snapshot, SdfPath("/Set"), options);
        CHECK(second.ok() && !primAt(bare, "/Set/Wood") &&
                  targetsOf(bare, "/Set/A", "material:binding") == std::vector<SdfPath>({SdfPath("/World/Looks/Wood")}) &&
                  has(second.outside, "/World/Looks/Wood"),
              "%s: without materials the binding isn't the source's path", name(form));
    }
}

// A prim keeps its size between stages of different units (§8).
USDCC_TEST(prim_copy_corrects_units) {
    const StageRefPtr from = stageOf(R"((metersPerUnit = 1
        upAxis = "Y")
        def Xform "Chair" {
            double3 xformOp:translate = (1, 0, 0)
            uniform token[] xformOpOrder = ["xformOp:translate"]
        })");
    CHECK(from != nullptr, "the source didn't parse");
    const char* target = R"((metersPerUnit = 0.01
        upAxis = "Y")
        def Xform "Set" {})";
    const Snapshot snapshot = copySnapshot(from, {SdfPath("/Chair")});
    CHECK(snapshot.ok() && snapshot.metersPerUnit == 1.0, "no snapshot in metres: %s", qPrintable(snapshot.error));
    for (const Place place : {Place::World, Place::Local}) {
        const StageRefPtr to = stageOf(target);
        UndoManager undo;
        Options options;
        options.place = place;
        CHECK(copyPrims(undo, to, snapshot, SdfPath("/Set"), options).ok(), "not copied");
        GfMatrix4d local(1.0);
        bool resets = false;
        UsdGeomXformable(primAt(to, "/Set/Chair")).GetLocalTransformation(&local, &resets, UsdTimeCode(0.0));
        CHECK(sameSpot(local.ExtractTranslation(), GfVec3d(100, 0, 0)) && std::abs(local[1][1] - 100.0) < 1e-6,
              "a metre isn't a hundred centimetres: at %s, scaled by %g", text(local.ExtractTranslation()).c_str(), local[1][1]);
    }
    const StageRefPtr to = stageOf(target);
    UndoManager undo;
    Options options;
    options.fixUnits = false;
    CHECK(copyPrims(undo, to, snapshot, SdfPath("/Set"), options).ok() && sameSpot(localPlace(to, "/Set/Chair"), GfVec3d(1, 0, 0)),
          "the units were corrected without being asked");
}

// The snapshot's text is the snapshot (§3): it copies as the one it was written from does.
// Text from anywhere else is prims at the root.
USDCC_TEST(prim_copy_text_round_trip) {
    const StageRefPtr from = stageOf(R"(def Xform "World" {
        double3 xformOp:translate = (10, 0, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
        def Xform "Chair" {
            double3 xformOp:translate = (1, 2, 3)
            uniform token[] xformOpOrder = ["xformOp:translate"]
            rel stranger = </World/Other>
        }
        def Xform "Other" {}
    })");
    const Snapshot taken = copySnapshot(from, {SdfPath("/World/Chair")});
    const std::string written = snapshotText(taken);
    CHECK(taken.ok() && !written.empty(), "no text: %s", qPrintable(taken.error));
    const Snapshot read = snapshotFromText(written);
    CHECK(read.ok() && read.roots == taken.roots && read.sourcePaths == taken.sourcePaths && read.outside == taken.outside &&
              read.form == taken.form && read.source == taken.source && read.upAxis == taken.upAxis &&
              read.timeCodesPerSecond == taken.timeCodesPerSecond,
          "the text says less than the snapshot: %s", qPrintable(read.error));

    const StageRefPtr to = stageOf(R"(def Xform "Set" {})");
    UndoManager undo;
    const Copied copied = copyPrims(undo, to, read, SdfPath("/Set"));
    CHECK(copied.ok() && sameSpot(worldPlace(to, "/Set/Chair"), GfVec3d(11, 2, 3)), "the text doesn't land where the prim stood: %s",
          qPrintable(copied.error));

    // At the root, from text nobody wrote for this.
    const Snapshot plain = snapshotFromText(usda(R"(def Cube "Box" { double size = 4 })"));
    const Copied atRoot = copyPrims(undo, to, plain, SdfPath::AbsoluteRootPath());
    CHECK(plain.ok() && atRoot.ok() && primAt(to, "/Box").GetTypeName() == "Cube", "plain text wasn't copied to the root: %s",
          qPrintable(atRoot.error));
    CHECK(!snapshotFromText("not usda at all").ok() && !snapshotFromText("#usda 1.0\n").ok(), "junk made a snapshot");
    CHECK(!copyPrims(undo, to, plain, SdfPath("/Nowhere")).ok(), "copied under a prim that isn't there");
}

// Asset paths are written for the layer they land in (docs/in-progress/COPY_AND_FLATTEN.md §3.3): a
// file named relative to the source's layer is the same file from the target's.
USDCC_TEST(prim_copy_rewrites_asset_paths) {
    QTemporaryDir temp;
    CHECK(temp.isValid(), "no temporary folder");
    const QString base = QDir(temp.path()).canonicalPath();
    CHECK(writeFile(base + "/a/assets/chair.usda", "#usda 1.0\ndef Xform \"Chair\" {\n    asset tex = @./tex/wood.png@\n}\n") &&
              writeFile(base + "/a/shot.usda",
                        "#usda 1.0\ndef Xform \"World\" {\n    def \"Hero\" (references = @./assets/chair.usda@</Chair>) {\n"
                        "        asset map = @./maps/a.png@\n    }\n}\n") &&
              writeFile(base + "/b/other.usda", "#usda 1.0\ndef Xform \"Set\" {}\n"),
          "couldn't write the files");
    const UsdStageRefPtr shot = UsdStage::Open((base + "/a/shot.usda").toStdString());
    CHECK(shot && shot->GetPrimAtPath(SdfPath("/World/Hero")).GetAttribute(TfToken("tex")), "the shot doesn't compose");
    const StageRefPtr from = std::make_shared<Stage>(shot);
    const std::string chairFile = (base + "/a/assets/chair.usda").toStdString();
    const std::string mapFile = (base + "/a/maps/a.png").toStdString();
    const std::string texFile = (base + "/a/assets/tex/wood.png").toStdString();

    for (const Form form : kForms) {
        const UsdStageRefPtr other = UsdStage::Open((base + "/b/other.usda").toStdString());
        other->Reload();
        const StageRefPtr to = std::make_shared<Stage>(other);
        const SdfLayerHandle layer = other->GetRootLayer();
        UndoManager undo;
        const Copied copied = copyPrims(undo, to, copySnapshot(from, {SdfPath("/World/Hero")}, form), SdfPath("/Set"));
        CHECK(copied.ok(), "%s: not copied: %s", name(form), qPrintable(copied.error));
        const UsdPrim hero = primAt(to, "/Set/Hero");
        SdfAssetPath map;
        CHECK(hero && hero.GetAttribute(TfToken("map")).Get(&map) && map.GetAssetPath() == "../a/maps/a.png" &&
                  SdfComputeAssetPathRelativeToLayer(layer, map.GetAssetPath()) == mapFile,
              "%s: the stage's own asset path is @%s@", name(form), map.GetAssetPath().c_str());
        SdfAssetPath tex;
        CHECK(hero && hero.GetAttribute(TfToken("tex")).Get(&tex), "%s: the asset's attribute is missing", name(form));
        if (form == Form::Authored) {
            const SdfPrimSpecHandle spec = layer->GetPrimAtPath(SdfPath("/Set/Hero"));
            SdfReferenceVector references;
            if (spec) spec->GetReferenceList().ApplyEditsToList(&references);
            CHECK(references.size() == 1 && references[0].GetAssetPath() == "../a/assets/chair.usda" &&
                      SdfComputeAssetPathRelativeToLayer(layer, references[0].GetAssetPath()) == chairFile,
                  "as authored: the reference isn't the same file from the new layer");
        } else {
            CHECK(SdfComputeAssetPathRelativeToLayer(layer, tex.GetAssetPath()) == texFile,
                  "flattened: the asset's own path is @%s@", tex.GetAssetPath().c_str());
        }
    }
}

// A copy is refused when the stage it goes to can't find a file it references (§4.1): it is
// never flattened unasked.
USDCC_TEST(prim_copy_refuses_a_reference_the_target_cannot_find) {
    QTemporaryDir temp;
    const QString base = QDir(temp.path()).canonicalPath();
    CHECK(writeFile(base + "/lib/prop.usda", "#usda 1.0\ndef Xform \"Prop\" {\n    def Cube \"Geo\" {}\n}\n") &&
              writeFile(base + "/a/shot.usda", "#usda 1.0\ndef Xform \"World\" {\n    def \"Hero\" (references = @prop.usda@</Prop>) {}\n}\n"),
          "couldn't write the files");
    // The source finds "prop.usda" through a search path the target doesn't have.
    const ArDefaultResolverContext context({(base + "/lib").toStdString()});
    const UsdStageRefPtr shot = UsdStage::Open(SdfLayer::FindOrOpen((base + "/a/shot.usda").toStdString()), ArResolverContext(context));
    CHECK(shot && shot->GetPrimAtPath(SdfPath("/World/Hero/Geo")), "the source doesn't find its prop");
    const StageRefPtr from = std::make_shared<Stage>(shot);
    const Snapshot snapshot = copySnapshot(from, {SdfPath("/World/Hero")});
    CHECK(snapshot.ok() && snapshot.missingFiles.empty(), "the snapshot calls a reference it finds broken");

    const StageRefPtr to = stageOf(R"(def Xform "Set" {})");
    UndoManager undo;
    const Copied refused = copyPrims(undo, to, snapshot, SdfPath("/Set"));
    CHECK(!refused.ok() && refused.error.contains("prop.usda") && !primAt(to, "/Set/Hero") && undo.stack(to)->count() == 0,
          "a reference the stage can't find was copied: %s", qPrintable(refused.error));
    const Copied flat = copyPrims(undo, to, copySnapshot(from, {SdfPath("/World/Hero")}, Form::Flattened), SdfPath("/Set"));
    CHECK(flat.ok() && primAt(to, "/Set/Hero/Geo").GetTypeName() == "Cube", "flattened, it still wasn't copied: %s",
          qPrintable(flat.error));
}

// Variant sets are kept as authored and gone when flattened, and a prim taken out of a
// variant of its parent is what that variant says of it.
USDCC_TEST(prim_copy_variants) {
    const StageRefPtr from = stageOf(R"(def Xform "World" {
        def Xform "Chair" (
            variants = { string look = "red" }
            prepend variantSets = "look"
        ) {
            variantSet "look" = {
                "red" {
                    def Cube "Seat" {
                        rel back = </World/Chair>
                        rel out = </World/Other>
                    }
                }
                "blue" {
                    def Sphere "Seat" {}
                }
            }
        }
        def Xform "Other" {}
    })");
    CHECK(from && primAt(from, "/World/Chair/Seat").GetTypeName() == "Cube", "the source doesn't compose");
    {
        const StageRefPtr to = stageOf(R"(def Xform "Set" {})");
        UndoManager undo;
        const Copied copied = copyPrims(undo, to, copySnapshot(from, {SdfPath("/World/Chair")}), SdfPath("/Set"));
        const UsdPrim chair = primAt(to, "/Set/Chair");
        CHECK(copied.ok() && chair && chair.HasVariantSets() && primAt(to, "/Set/Chair/Seat").GetTypeName() == "Cube",
              "as authored: the variant set didn't come along: %s", qPrintable(copied.error));
        CHECK(targetsOf(to, "/Set/Chair/Seat", "back") == std::vector<SdfPath>({SdfPath("/Set/Chair")}) &&
                  targetsOf(to, "/Set/Chair/Seat", "out") == std::vector<SdfPath>({SdfPath("/World/Other")}),
              "as authored: the paths inside a variant weren't followed");
        if (chair) chair.GetVariantSet("look").SetVariantSelection("blue");
        CHECK(primAt(to, "/Set/Chair/Seat").GetTypeName() == "Sphere", "as authored: the other variant is missing");
    }
    {
        const StageRefPtr to = stageOf(R"(def Xform "Set" {})");
        UndoManager undo;
        const Copied copied = copyPrims(undo, to, copySnapshot(from, {SdfPath("/World/Chair")}, Form::Flattened), SdfPath("/Set"));
        const UsdPrim chair = primAt(to, "/Set/Chair");
        CHECK(copied.ok() && chair && !chair.HasVariantSets() && primAt(to, "/Set/Chair/Seat").GetTypeName() == "Cube",
              "flattened: the variant set is still there: %s", qPrintable(copied.error));
    }
    {
        const StageRefPtr to = stageOf(R"(def Xform "Set" {})");
        UndoManager undo;
        const Copied copied = copyPrims(undo, to, copySnapshot(from, {SdfPath("/World/Chair/Seat")}), SdfPath("/Set"));
        const SdfPrimSpecHandle seat = to->usdStage()->GetRootLayer()->GetPrimAtPath(SdfPath("/Set/Seat"));
        CHECK(copied.ok() && seat && seat->GetTypeName() == "Cube" && seat->GetSpecifier() == SdfSpecifierDef,
              "a prim inside a variant wasn't copied as that variant has it: %s", qPrintable(copied.error));
        CHECK(targetsOf(to, "/Set/Seat", "back") == std::vector<SdfPath>({SdfPath("/World/Chair")}),
              "its path to the prim above it isn't the source's");
    }
}

// What a prim's arcs point at inside its stage comes along to another stage, and stays
// where it is for a copy inside the stage it was taken from, as does its material.
USDCC_TEST(prim_copy_companions_and_duplicates) {
    const char* source = R"(def Xform "World" {
        def Xform "Proto" { def Cube "Geo" {} }
        def Material "Wood" {}
        def "Chair" (references = </World/Proto>) {
            rel material:binding = </World/Wood>
            double3 xformOp:translate = (1, 2, 3)
            uniform token[] xformOpOrder = ["xformOp:translate"]
        }
    })";
    const StageRefPtr from = stageOf(source);
    CHECK(from && primAt(from, "/World/Chair/Geo"), "the source doesn't compose");
    const Snapshot snapshot = copySnapshot(from, {SdfPath("/World/Chair")});
    CHECK(snapshot.ok() && snapshot.companions.size() == 1 && snapshot.materials.size() == 1, "%zu companions, %zu materials: %s",
          snapshot.companions.size(), snapshot.materials.size(), qPrintable(snapshot.error));

    const StageRefPtr to = stageOf(R"(def Xform "Set" {})");
    UndoManager undo;
    const Copied copied = copyPrims(undo, to, snapshot, SdfPath("/Set"));
    CHECK(copied.ok() && has(copied.companions, "/Set/Proto") && has(copied.companions, "/Set/Wood") &&
              primAt(to, "/Set/Chair/Geo").GetTypeName() == "Cube",
          "the internal reference's target didn't come along: %s", qPrintable(copied.error));

    // Back into its own stage: a second chair on the same prototype and material.
    const Copied twin = copyPrims(undo, from, snapshot, SdfPath("/World"));
    CHECK(twin.ok() && twin.prims == std::vector<SdfPath>({SdfPath("/World/Chair1")}) && twin.companions.empty() &&
              !primAt(from, "/World/Proto1") && !primAt(from, "/World/Wood1"),
          "a duplicate brought its own prototype or material: %s", qPrintable(twin.error));
    CHECK(primAt(from, "/World/Chair1/Geo").GetTypeName() == "Cube" &&
              targetsOf(from, "/World/Chair1", "material:binding") == std::vector<SdfPath>({SdfPath("/World/Wood")}) &&
              sameSpot(localPlace(from, "/World/Chair1"), GfVec3d(1, 2, 3)),
          "the duplicate isn't the chair again");
}

// Times are the stage's: an offset on the way in is in the samples of the copy, and one on
// the layer the copy is written to is taken out of them.
USDCC_TEST(prim_copy_time_offsets) {
    const SdfLayerRefPtr set = SdfLayer::CreateAnonymous("set.usda");
    CHECK(set->ImportFromString(usda(R"(def Xform "Set" {
            def Xform "Chair" {
                double3 xformOp:translate.timeSamples = { 0: (0, 0, 0), 24: (1, 0, 0) }
                uniform token[] xformOpOrder = ["xformOp:translate"]
            }
        })")),
          "the set didn't parse");
    const StageRefPtr from = stageOf(TfStringPrintf(R"(def Xform "World" {
        def "Set" (references = @%s@</Set> (offset = 10)) {}
    })",
                                                    set->GetIdentifier().c_str()));
    const auto samples = [](const StageRefPtr& stage, const char* path) {
        std::vector<double> times;
        const UsdPrim prim = primAt(stage, path);
        if (prim) prim.GetAttribute(TfToken("xformOp:translate")).GetTimeSamples(&times);
        return times;
    };
    CHECK(from && samples(from, "/World/Set/Chair") == std::vector<double>({10.0, 34.0}), "the source doesn't compose with its offset");
    for (const Form form : kForms) {
        const StageRefPtr to = stageOf(R"(def Xform "Dest" {})");
        UndoManager undo;
        const Copied copied = copyPrims(undo, to, copySnapshot(from, {SdfPath("/World/Set/Chair")}, form), SdfPath("/Dest"));
        CHECK(copied.ok() && samples(to, "/Dest/Chair") == std::vector<double>({10.0, 34.0}), "%s: the reference's offset is lost: %s",
              name(form), qPrintable(copied.error));
    }

    // Written to a sublayer that is itself shifted: the stage still shows the same times.
    const SdfLayerRefPtr sub = SdfLayer::CreateAnonymous("sub.usda");
    const StageRefPtr to = stageOf(R"(def Xform "Dest" {})");
    const SdfLayerHandle root = to->usdStage()->GetRootLayer();
    root->InsertSubLayerPath(sub->GetIdentifier());
    root->SetSubLayerOffset(SdfLayerOffset(5.0), 0);
    to->usdStage()->SetEditTarget(to->usdStage()->GetEditTargetForLocalLayer(sub));
    UndoManager undo;
    const Copied copied = copyPrims(undo, to, copySnapshot(from, {SdfPath("/World/Set/Chair")}), SdfPath("/Dest"));
    CHECK(copied.ok() && sub->GetPrimAtPath(SdfPath("/Dest/Chair")) && samples(to, "/Dest/Chair") == std::vector<double>({10.0, 34.0}),
          "through a shifted sublayer the stage shows other times: %s", qPrintable(copied.error));
}
