// Flattening that keeps variant sets (docs/in-progress/COPY_AND_FLATTEN.md §6): every combination
// of variants shows the same after it as before.

#include "stage_shown.h"
#include "test_harness.h"

#include "usdcc/usd/variant_flatten.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/variantSetSpec.h>
#include <pxr/usd/sdf/variantSpec.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/editContext.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/relationship.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/variantSets.h>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <map>
#include <sstream>
#include <string>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE

using namespace usdcc::usd::variant_flatten;
using usdcc::test::select;
using usdcc::test::shown;
using usdcc::test::writeFile;

namespace {

// A chair with two sets, one nested inside a variant of the first, a value from a
// reference that a variant changes, and a class it inherits.
const char* const kBase = R"(#usda 1.0
(
    defaultPrim = "Base"
)
def Xform "Base"
{
    color3f color = (0.5, 0.5, 0.5)
    double weight = 3
    def Scope "Frame"
    {
        int bolts = 4
    }
}
)";

const char* const kAsset = R"(#usda 1.0
(
    defaultPrim = "Chair"
)
class "_look"
{
    token finish = "matte"
}
def Xform "Chair" (
    inherits = </_look>
    prepend references = @./base.usda@
    variants = {
        string lod = "high"
        string look = "red"
    }
    prepend variantSets = ["lod", "look"]
)
{
    double size = 1
    rel frame = </Chair/Frame>
    variantSet "lod" = {
        "high" (
            variants = {
                string detail = "fine"
            }
            prepend variantSets = "detail"
        ) {
            def Mesh "Geo"
            {
                int faces = 1000
                asset map = @./wood.png@
            }
            variantSet "detail" = {
                "fine" {
                    over "Geo"
                    {
                        int faces = 4000
                    }
                    def Mesh "Screws"
                    {
                    }
                }
                "coarse" {
                    over "Geo"
                    {
                        float crease = 0.5
                    }
                }
            }
        }
        "low" {
            def Mesh "Geo"
            {
                int faces = 10
            }
            over "Frame"
            {
                int bolts = 0
            }
        }
    }
    variantSet "look" = {
        "red" {
            color3f color = (1, 0, 0)
            over "Geo"
            {
                token look = "red"
            }
        }
        "blue" {
            color3f color = (0, 0, 1)
            double size = 2
            double weight.timeSamples = {
                1: 4,
                10: 6,
            }
        }
    }
}
)";

const char* const kShot = R"(#usda 1.0
def Xform "World"
{
    def "Chair" (
        references = @./asset.usda@
    )
    {
        double size = 5
        token finish = "gloss"
    }
    def Scope "Other"
    {
        int untouched = 1
    }
}
)";

struct Project {
    QTemporaryDir dir;
    UsdStageRefPtr stage;

    Project() {
        if (!writeFile(dir.filePath("base.usda"), kBase) || !writeFile(dir.filePath("asset.usda"), kAsset) ||
            !writeFile(dir.filePath("shot.usda"), kShot)) {
            return;
        }
        stage = UsdStage::Open(dir.filePath("shot.usda").toStdString());
    }
};

// Every combination of the chair's sets.
std::vector<std::map<std::string, std::string>> combinations() {
    std::vector<std::map<std::string, std::string>> all;
    for (const char* look : {"red", "blue"}) {
        all.push_back({{"lod", "low"}, {"look", look}});
        for (const char* detail : {"fine", "coarse"}) all.push_back({{"lod", "high"}, {"look", look}, {"detail", detail}});
    }
    return all;
}

}  // namespace

USDCC_TEST(variant_flatten_keeps_every_variant) {
    Project project;
    CHECK(project.stage, "the shot opens");
    if (!project.stage) return;

    const Flattened flat = flattenStage(project.stage);
    CHECK(flat.ok(), "flattened: %s", qPrintable(flat.error));
    if (!flat.ok()) return;
    CHECK(flat.variantSets == 3, "three sets are kept (%d)", flat.variantSets);
    CHECK(flat.bakedSets == 0 && flat.unselectedSets == 0 && flat.plainInstances == 0, "and nothing else happened");

    // One layer that needs no other.
    CHECK(flat.layer->GetExternalReferences().empty(), "it names no other layer (%zu)", flat.layer->GetExternalReferences().size());
    const SdfPrimSpecHandle chair = flat.layer->GetPrimAtPath(SdfPath("/World/Chair"));
    CHECK(chair && !chair->HasReferences() && !chair->HasInheritPaths(), "the chair has no arc");
    CHECK(chair && chair->GetVariantSets().size() == 2, "and its two sets");
    CHECK(flat.layer->GetPrimAtPath(SdfPath("/World/Other")), "a prim without sets is there too");

    const UsdStageRefPtr after = UsdStage::Open(flat.layer);
    CHECK(after, "the layer opens");
    if (!after) return;
    CHECK(shown(after, "/World") == shown(project.stage, "/World"), "it shows the same as it is:\n%s\nbefore:\n%s",
          shown(after, "/World").c_str(), shown(project.stage, "/World").c_str());
    for (const auto& selections : combinations()) {
        select(project.stage, "/World/Chair", selections);
        select(after, "/World/Chair", selections);
        std::string name;
        for (const auto& [set, variant] : selections) name += set + "=" + variant + " ";
        const std::string before = shown(project.stage, "/World/Chair");
        const std::string now = shown(after, "/World/Chair");
        CHECK(before == now, "%sshows the same:\n%s\nbefore:\n%s", name.c_str(), now.c_str(), before.c_str());
    }

    // A variant that changes a value the reference sets still wins, and the prim's own
    // override wins over a variant.
    select(after, "/World/Chair", {{"lod", "low"}, {"look", "blue"}});
    const UsdPrim prim = after->GetPrimAtPath(SdfPath("/World/Chair"));
    GfVec3f color(0.0f);
    prim.GetAttribute(TfToken("color")).Get(&color);
    CHECK(color == GfVec3f(0, 0, 1), "blue's color wins over the reference's");
    double size = 0.0;
    prim.GetAttribute(TfToken("size")).Get(&size);
    CHECK(size == 5.0, "the shot's size wins over blue's (%g)", size);
    int bolts = -1;
    after->GetPrimAtPath(SdfPath("/World/Chair/Frame")).GetAttribute(TfToken("bolts")).Get(&bolts);
    CHECK(bolts == 0, "low takes the referenced frame's bolts (%d)", bolts);
}

USDCC_TEST(variant_flatten_one_prim_and_baked) {
    Project project;
    if (!project.stage) return;
    select(project.stage, "/World/Chair", {{"lod", "low"}, {"look", "blue"}});

    const Flattened prim = flattenPrim(project.stage, SdfPath("/World/Chair"));
    CHECK(prim.ok(), "one prim: %s", qPrintable(prim.error));
    if (!prim.ok()) return;
    CHECK(!prim.layer->GetPrimAtPath(SdfPath("/World/Other")), "nothing beside it comes along");
    const SdfPrimSpecHandle world = prim.layer->GetPrimAtPath(SdfPath("/World"));
    CHECK(world && world->GetSpecifier() == SdfSpecifierOver, "what is above it is an over");
    const SdfPrimSpecHandle chair = prim.layer->GetPrimAtPath(SdfPath("/World/Chair"));
    const std::map<std::string, std::string> selected = chair ? chair->GetVariantSelections() : SdfVariantSelectionMap();
    CHECK(selected == (std::map<std::string, std::string>{{"lod", "low"}, {"look", "blue"}}), "the selections stay as they are");
    const UsdStageRefPtr after = UsdStage::Open(prim.layer);
    CHECK(after && shown(after, "/World/Chair") == shown(project.stage, "/World/Chair"), "and it shows the same");

    Options options;
    options.keepVariants = false;
    const Flattened baked = flattenPrim(project.stage, SdfPath("/World/Chair"), options);
    CHECK(baked.ok() && baked.variantSets == 0 && baked.compositions == 0, "baked makes no composition for a variant");
    if (!baked.ok()) return;
    const SdfPrimSpecHandle plain = baked.layer->GetPrimAtPath(SdfPath("/World/Chair"));
    CHECK(plain && plain->GetVariantSets().empty() && plain->GetVariantSelections().empty(), "and leaves no set");
    const UsdStageRefPtr bakedStage = UsdStage::Open(baked.layer);
    CHECK(bakedStage && shown(bakedStage, "/World/Chair") == shown(project.stage, "/World/Chair"), "it shows the selection");

    CHECK(!flattenPrim(project.stage, SdfPath("/World/Nothing")).ok(), "a prim that isn't there is refused");
    CHECK(!flattenStage(nullptr).ok(), "and no stage");
}

USDCC_TEST(variant_flatten_progress_cancel_and_limit) {
    Project project;
    if (!project.stage) return;

    int calls = 0;
    int last = 0;
    Options counting;
    counting.progress = [&](int done, int total) {
        ++calls;
        last = total;
        return done <= total;
    };
    const Flattened counted = flattenStage(project.stage, counting);
    CHECK(counted.ok() && calls == counted.compositions && last >= calls, "progress is called once per composition (%d of %d)", calls,
          counted.compositions);

    Options cancelling;
    cancelling.progress = [](int done, int) { return done < 2; };
    const Flattened cancelled = flattenStage(project.stage, cancelling);
    CHECK(cancelled.cancelled && !cancelled.ok() && !cancelled.layer, "a cancelled run gives no layer");

    // With room for the first set alone, the others are baked at their selection.
    Options limited;
    limited.maxCompositions = 2;
    const Flattened few = flattenStage(project.stage, limited);
    CHECK(few.ok() && few.variantSets == 1 && few.bakedSets >= 1, "one set kept, the rest baked (%d, %d)", few.variantSets, few.bakedSets);
    if (!few.ok()) return;
    const UsdStageRefPtr after = UsdStage::Open(few.layer);
    CHECK(shown(after, "/World/Chair") == shown(project.stage, "/World/Chair"), "it shows the same as it is");
    select(project.stage, "/World/Chair", {{"lod", "low"}});
    select(after, "/World/Chair", {{"lod", "low"}});
    CHECK(shown(after, "/World/Chair") == shown(project.stage, "/World/Chair"), "and the kept set switches");
}

USDCC_TEST(variant_flatten_unselected_and_instances) {
    QTemporaryDir dir;
    CHECK(writeFile(dir.filePath("part.usda"), R"(#usda 1.0
(
    defaultPrim = "Part"
)
def Xform "Part"
{
    def Mesh "Shape"
    {
        int sides = 6
    }
}
def "Counted"
{
    int count = 1
}
)"),
          "the part is written");
    CHECK(writeFile(dir.filePath("set.usda"), R"(#usda 1.0
def Xform "Set" (
    references = @./part.usda@</Counted>
    prepend variantSets = "size"
)
{
    int always = 1
    def "PartA" (
        instanceable = true
        references = @./part.usda@
    )
    {
    }
    variantSet "size" = {
        "big" {
            int count = 9
            def "PartB" (
                instanceable = true
                references = @./part.usda@
            )
            {
            }
        }
        "small" {
        }
    }
}
def "Loose" (
    instanceable = true
    references = @./part.usda@
)
{
}
)"),
          "the set is written");
    const UsdStageRefPtr stage = UsdStage::Open(dir.filePath("set.usda").toStdString());
    CHECK(stage, "it opens");
    if (!stage) return;

    const Flattened flat = flattenStage(stage);
    CHECK(flat.ok(), "flattened: %s", qPrintable(flat.error));
    if (!flat.ok()) return;
    CHECK(flat.unselectedSets == 1, "the set has nothing selected (%d)", flat.unselectedSets);
    CHECK(flat.plainInstances == 2, "the two instances inside it became plain prims (%d)", flat.plainInstances);
    const SdfPrimSpecHandle set = flat.layer->GetPrimAtPath(SdfPath("/Set"));
    CHECK(set && set->GetVariantSelections().empty(), "and still has nothing selected");

    const UsdStageRefPtr after = UsdStage::Open(flat.layer);
    CHECK(after, "the layer opens");
    if (!after) return;
    const UsdPrim prim = after->GetPrimAtPath(SdfPath("/Set"));
    CHECK(prim.GetAttribute(TfToken("always")), "what every variant agrees on is there with nothing selected");
    CHECK(!prim.GetAttribute(TfToken("count")).HasValue(), "what one of them changes has no value then");
    CHECK(after->GetPrimAtPath(SdfPath("/Set/PartA/Shape")) && !after->GetPrimAtPath(SdfPath("/Set/PartA")).IsInstance(),
          "an instance in it is a plain prim with its children");
    CHECK(after->GetPrimAtPath(SdfPath("/Loose")).IsInstance(), "one outside it is still an instance");
    int prototypes = 0;
    for (const SdfPrimSpecHandle& root : flat.layer->GetRootPrims()) {
        if (TfStringStartsWith(root->GetName(), "Flattened_Prototype_")) ++prototypes;
    }
    CHECK(prototypes == 1, "and one prototype is left for it (%d)", prototypes);

    for (const char* size : {"big", "small"}) {
        select(stage, "/Set", {{"size", size}});
        select(after, "/Set", {{"size", size}});
        int before = 0;
        int now = 0;
        stage->GetPrimAtPath(SdfPath("/Set")).GetAttribute(TfToken("count")).Get(&before);
        prim.GetAttribute(TfToken("count")).Get(&now);
        CHECK(before == now, "%s has its count (%d, %d)", size, now, before);
        CHECK(bool(after->GetPrimAtPath(SdfPath("/Set/PartB/Shape"))) == bool(stage->GetPrimAtPath(SdfPath("/Set/PartB"))),
              "and its part, or none");
    }
}

USDCC_TEST(variant_flatten_writes_asset_paths_for_a_folder) {
    Project project;
    if (!project.stage) return;
    CHECK(writeFile(project.dir.filePath("wood.png"), "png"), "the texture is there");
    const Flattened flat = flattenStage(project.stage);
    if (!flat.ok()) return;
    const SdfPath map("/World/Chair{lod=high}Geo.map");
    const SdfAssetPath full = flat.layer->GetFieldAs<SdfAssetPath>(map, SdfFieldKeys->Default);
    CHECK(QDir::isAbsolutePath(QString::fromStdString(full.GetAssetPath())), "a flattened layer names files in full: %s",
          full.GetAssetPath().c_str());

    QDir(project.dir.path()).mkdir("out");
    writeAssetPathsFor(flat.layer, project.dir.filePath("out"));
    const SdfAssetPath beside = flat.layer->GetFieldAs<SdfAssetPath>(map, SdfFieldKeys->Default);
    CHECK(beside.GetAssetPath() == "../wood.png", "and for a folder, from that folder: %s", beside.GetAssetPath().c_str());
    writeAssetPathsFor(flat.layer, project.dir.path());
    CHECK(flat.layer->GetFieldAs<SdfAssetPath>(map, SdfFieldKeys->Default).GetAssetPath() == "../wood.png",
          "a path that is relative already stays");
}
