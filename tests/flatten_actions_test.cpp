// Make Local, Flatten Variant Set and Export Flattened (docs/in-progress/COPY_AND_FLATTEN.md §5.1
// and §6): a reference made local keeps what the prim shows and the prim's own overrides, one set
// baked leaves the others switching, and the exported layer needs no other. Runs in usdcc_ui_tests.
#include "stage_shown.h"
#include "test_harness.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/attributes_view_panel.h"
#include "usdcc/usd/composition_arcs.h"
#include "usdcc/usd/flatten_actions.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/payload.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/sdf/variantSetSpec.h>
#include <pxr/usd/usd/stage.h>

#include <QAbstractButton>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QMenu>
#include <QMessageBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QUndoStack>

#include <map>
#include <memory>
#include <string>
#include <vector>

using usdcc::test::select;
using usdcc::test::shown;
using usdcc::test::writeFile;
using usdcc::usd::ArcInfo;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
namespace flatten_actions = usdcc::usd::flatten_actions;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {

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

// At 24 frames a second, which the shot's 48 doubles.
const char* const kChair = R"(#usda 1.0
(
    defaultPrim = "Chair"
)
def Xform "Chair" (
    prepend references = @./base.usda@
    variants = {
        string lod = "high"
        string look = "red"
    }
    prepend variantSets = ["lod", "look"]
)
{
    double size = 1
    double swing.timeSamples = {
        0: 0,
        24: 1,
    }
    rel frame = </Chair/Frame>
    variantSet "lod" = {
        "high" {
            def Mesh "Geo"
            {
                int faces = 1000
                asset map = @./wood.png@
            }
        }
        "low" {
            def Mesh "Geo"
            {
                int faces = 10
                asset map = @./wood.png@
            }
        }
    }
    variantSet "look" = {
        "red" {
            color3f color = (1, 0, 0)
        }
        "blue" {
            color3f color = (0, 0, 1)
            double size = 2
        }
    }
}
)";

const char* const kShot = R"(#usda 1.0
(
    timeCodesPerSecond = 48
)
def Xform "World"
{
    def "Chair" (
        references = @./assets/chair.usda@ (offset = 10)
        variants = {
            string lod = "low"
        }
    )
    {
        double size = 5
    }
    def "Stool" (
        payload = @./assets/chair.usda@
    )
    {
    }
    def "Inside" (
        references = </World/Chair>
    )
    {
    }
}
)";

// A prop whose sets are written in the root layer, over a weaker layer that says some of
// what a variant says too.
const char* const kWeak = R"(#usda 1.0
over "Prop"
{
    int fromWeak = 7
    over "Geo"
    {
        int faces = 99
    }
}
over "Both" (
    prepend variantSets = "s"
)
{
    variantSet "s" = {
        "a" {
            int weak = 1
        }
    }
}
)";

const char* const kProp = R"(#usda 1.0
(
    subLayers = [
        @./weak.usda@
    ]
)
def Xform "Prop" (
    variants = {
        string lod = "high"
        string look = "red"
    }
    prepend variantSets = ["lod", "look"]
)
{
    int own = 1
    def Scope "Own"
    {
    }
    variantSet "lod" = {
        "high" (
            variants = {
                string detail = "fine"
            }
            prepend variantSets = "detail"
        ) {
            int own = 2
            int fromWeak = 8
            int fromVariant = 3
            double moving.timeSamples = {
                1: 1,
                2: 2,
            }
            def Mesh "Geo"
            {
                int faces = 1000
                int sides = 4
            }
            variantSet "detail" = {
                "fine" {
                    int detail = 1
                }
                "coarse" {
                    int detail = 0
                }
            }
        }
        "low" {
            def Mesh "Geo"
            {
                int faces = 10
            }
        }
    }
    variantSet "look" = {
        "red" {
            token c = "red"
        }
        "blue" {
            token c = "blue"
        }
    }
}
def "Both" (
    variants = {
        string s = "a"
    }
    prepend variantSets = "s"
)
{
    variantSet "s" = {
        "a" {
            int root = 1
        }
    }
}
def "FromFile" (
    references = @./assets/chair.usda@
)
{
}
)";

struct Project {
    QTemporaryDir dir;
    StageManager stages;
    std::shared_ptr<UndoManager> undo = std::make_shared<UndoManager>();
    StageRefPtr stage;

    explicit Project(const char* root) {
        QDir(dir.path()).mkdir("assets");
        if (!writeFile(dir.filePath("assets/base.usda"), kBase) || !writeFile(dir.filePath("assets/chair.usda"), kChair) ||
            !writeFile(dir.filePath("assets/wood.png"), "png") || !writeFile(dir.filePath("shot.usda"), kShot) ||
            !writeFile(dir.filePath("weak.usda"), kWeak) || !writeFile(dir.filePath("prop.usda"), kProp)) {
            return;
        }
        stage = stages.openStage(dir.filePath(root).toStdString());
    }
    const UsdStageRefPtr& usd() const { return stage->usdStage(); }
};

// The arc of `path` to `file`, of whichever kind; a variant when there is none.
ArcInfo arcTo(const StageRefPtr& stage, const char* path, const char* file) {
    for (const ArcInfo& arc : usdcc::usd::compositionArcs(stage->usdStage()->GetPrimAtPath(SdfPath(path)))) {
        if (arc.assetPath == file && (arc.type == ArcInfo::Type::Reference || arc.type == ArcInfo::Type::Payload)) return arc;
    }
    ArcInfo none;
    none.type = ArcInfo::Type::Variant;
    return none;
}

void settle(int ms = 60) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) QApplication::processEvents();
}

QAction* entry(const QMenu* menu, const QString& text) {
    for (QAction* action : menu->actions()) {
        if (action->text() == text) return action;
    }
    return nullptr;
}

// Clicks `buttons` in the question boxes that open, one each, and notes what they asked.
struct Answers {
    QTimer timer;
    QStringList buttons;
    QStringList asked;

    explicit Answers(QStringList clicks) : buttons(std::move(clicks)) {
        QObject::connect(&timer, &QTimer::timeout, &timer, [this]() {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box || buttons.isEmpty()) return;
            const QString wanted = buttons.takeFirst();
            asked << box->text() + QLatin1Char('\n') + box->informativeText();
            for (QAbstractButton* button : box->buttons()) {
                if (button->text() != wanted) continue;
                button->click();
                return;
            }
            box->reject();
        });
        timer.start(10);
    }
};

}  // namespace

USDCC_TEST(flatten_actions_make_local) {
    Project project("shot.usda");
    CHECK(project.stage, "the shot opens");
    if (!project.stage) return;
    const UsdStageRefPtr& s = project.usd();
    const SdfLayerHandle layer = s->GetRootLayer();
    QUndoStack* stack = project.undo->stack(project.stage);
    const SdfPath chair("/World/Chair");
    const SdfPath local("/__Flattened/World_Chair");

    const ArcInfo arc = arcTo(project.stage, "/World/Chair", "./assets/chair.usda");
    CHECK(arc.type == ArcInfo::Type::Reference && flatten_actions::whyNotMakeLocal(project.stage, chair, arc).isEmpty(),
          "a reference to a file can be made local: %s", qPrintable(flatten_actions::whyNotMakeLocal(project.stage, chair, arc)));
    for (const ArcInfo& inside : usdcc::usd::compositionArcs(s->GetPrimAtPath(SdfPath("/World/Inside")))) {
        if (inside.type != ArcInfo::Type::Reference || inside.nested) continue;
        CHECK(flatten_actions::whyNotMakeLocal(project.stage, SdfPath("/World/Inside"), inside).contains("this file"),
              "one to this file is local already");
    }
    CHECK(flatten_actions::variantPrimsBroughtIn(project.stage, chair, arc) == 1, "the chair brings one prim with variant sets");

    const std::string before = shown(s, "/World/Chair");
    select(s, "/World/Chair", {{"lod", "high"}, {"look", "blue"}});
    const std::string beforeHighBlue = shown(s, "/World/Chair");
    s->GetSessionLayer()->Clear();
    CHECK(before != beforeHighBlue && before.find("[10: 0] [58: 1]") != std::string::npos,
          "the samples are at the offset and twice as far apart:\n%s", before.c_str());

    // As composed: what is selected, baked.
    const flatten_actions::LocalContent content = flatten_actions::localContent(project.stage, chair, arc);
    CHECK(content.ok() && content.prims == 3 && content.bytes > 0 && content.variantSets == 0, "what it brings: %d prims, %lld bytes: %s",
          content.prims, static_cast<long long>(content.bytes), qPrintable(content.error));
    SdfPath made;
    CHECK(flatten_actions::makeLocal(*project.undo, project.stage, chair, arc, content, &made) && made == local, "made local at %s",
          made.GetText());
    CHECK(stack->undoText() == "Make Reference Local on Chair", "one step: [%s]", qPrintable(stack->undoText()));
    CHECK(shown(s, "/World/Chair") == before, "the chair shows the same:\n%s\nbefore:\n%s", shown(s, "/World/Chair").c_str(),
          before.c_str());
    std::vector<SdfReference> items;
    layer->GetFieldAs<SdfReferenceListOp>(chair, SdfFieldKeys->References).ApplyOperations(&items);
    CHECK(items.size() == 1 && items[0].GetAssetPath().empty() && items[0].GetPrimPath() == local &&
              items[0].GetLayerOffset() == SdfLayerOffset(10.0),
          "its reference is to the prim made, with the offset it had");
    CHECK(layer->GetPrimAtPath(local) && layer->GetPrimAtPath(local)->GetSpecifier() == SdfSpecifierDef &&
              layer->GetPrimAtPath(SdfPath("/__Flattened"))->GetSpecifier() == SdfSpecifierClass,
          "which is a definition under a class");
    CHECK(layer->GetPrimAtPath(local)->GetVariantSets().empty(), "with no variant set");
    const SdfAssetPath map = layer->GetFieldAs<SdfAssetPath>(local.AppendChild(TfToken("Geo")).AppendProperty(TfToken("map")),
                                                             SdfFieldKeys->Default);
    CHECK(map.GetAssetPath() == "./assets/wood.png", "a texture is named from the shot's folder: %s", map.GetAssetPath().c_str());
    double size = 0.0;
    s->GetPrimAtPath(chair).GetAttribute(TfToken("size")).Get(&size);
    CHECK(size == 5.0, "the prim's own override still wins");
    SdfPathVector targets;
    s->GetPrimAtPath(chair).GetRelationship(TfToken("frame")).GetTargets(&targets);
    CHECK(targets == SdfPathVector{SdfPath("/World/Chair/Frame")}, "a path inside it leads to the prim");

    stack->undo();
    CHECK(shown(s, "/World/Chair") == before && !layer->GetPrimAtPath(SdfPath("/__Flattened")) &&
              arcTo(project.stage, "/World/Chair", "./assets/chair.usda").type == ArcInfo::Type::Reference,
          "undo brings the file's reference back");

    // Keeping the variants.
    flatten_actions::LocalOptions keeping;
    keeping.keepVariants = true;
    const flatten_actions::LocalContent switching = flatten_actions::localContent(project.stage, chair, arc, keeping);
    CHECK(switching.ok() && switching.variantSets == 2, "kept: %d sets: %s", switching.variantSets, qPrintable(switching.error));
    CHECK(flatten_actions::makeLocal(*project.undo, project.stage, chair, arc, switching), "made local with them");
    CHECK(shown(s, "/World/Chair") == before, "it shows the same:\n%s\nbefore:\n%s", shown(s, "/World/Chair").c_str(), before.c_str());
    select(s, "/World/Chair", {{"lod", "high"}, {"look", "blue"}});
    CHECK(shown(s, "/World/Chair") == beforeHighBlue, "and its sets switch as before:\n%s\nbefore:\n%s",
          shown(s, "/World/Chair").c_str(), beforeHighBlue.c_str());
    s->GetSessionLayer()->Clear();

    // A payload stays one, and still unloads.
    const SdfPath stool("/World/Stool");
    const ArcInfo payload = arcTo(project.stage, "/World/Stool", "./assets/chair.usda");
    const std::string stoolBefore = shown(s, "/World/Stool");
    const flatten_actions::LocalContent stoolContent = flatten_actions::localContent(project.stage, stool, payload);
    CHECK(payload.type == ArcInfo::Type::Payload && stoolContent.ok() &&
              flatten_actions::makeLocal(*project.undo, project.stage, stool, payload, stoolContent, &made),
          "a payload is made local");
    CHECK(made == SdfPath("/__Flattened/World_Stool") && shown(s, "/World/Stool") == stoolBefore, "and shows the same");
    std::vector<SdfPayload> payloadItems;
    layer->GetFieldAs<SdfPayloadListOp>(stool, SdfFieldKeys->Payload).ApplyOperations(&payloadItems);
    CHECK(payloadItems.size() == 1 && payloadItems[0].GetAssetPath().empty() && payloadItems[0].GetPrimPath() == made,
          "its payload is to the prim made");
    s->Unload(stool);
    CHECK(!s->GetPrimAtPath(SdfPath("/World/Stool/Geo")), "unloaded, its children are gone");
    s->Load(stool);
    CHECK(s->GetPrimAtPath(SdfPath("/World/Stool/Geo")), "and loaded, back");
    std::string named;
    for (const std::string& each : layer->GetExternalReferences()) named += each;
    CHECK(named.empty(), "the shot names no other layer now: [%s]", named.c_str());
}

// A prim that is only an over is defined by the file it references, and still is afterwards.
USDCC_TEST(flatten_actions_make_local_on_an_over) {
    Project project("shot.usda");
    if (!project.stage) return;
    const UsdStageRefPtr& s = project.usd();
    const SdfPath path("/World/Chair");
    s->GetRootLayer()->GetPrimAtPath(path)->SetSpecifier(SdfSpecifierOver);
    const std::string before = shown(s, "/World/Chair");
    CHECK(s->GetPrimAtPath(path).IsDefined() && !s->GetPrimAtPath(path).IsAbstract(), "the file defines it");
    const ArcInfo arc = arcTo(project.stage, "/World/Chair", "./assets/chair.usda");
    SdfPath made;
    CHECK(flatten_actions::makeLocal(*project.undo, project.stage, path, arc, flatten_actions::localContent(project.stage, path, arc), &made),
          "made local");
    const UsdPrim prim = s->GetPrimAtPath(path);
    CHECK(prim.IsDefined() && !prim.IsAbstract() && shown(s, "/World/Chair") == before, "it is still defined, and shows the same");
    CHECK(s->GetPrimAtPath(made).IsAbstract(), "what it was given isn't drawn at its own path");
}

USDCC_TEST(flatten_actions_make_local_asks) {
    QStandardPaths::setTestModeEnabled(true);
    Project project("shot.usda");
    if (!project.stage) return;
    const UsdStageRefPtr& s = project.usd();
    const SdfPath chair("/World/Chair");
    const ArcInfo arc = arcTo(project.stage, "/World/Chair", "./assets/chair.usda");
    const std::string before = shown(s, "/World/Chair");

    {
        Answers answers({"Cancel"});
        CHECK(!flatten_actions::makeLocalAsking(*project.undo, project.stage, chair, arc, nullptr), "cancelled at the first question");
        CHECK(answers.asked.size() == 1 && answers.asked[0].contains("variant sets"), "which is about the variant sets: %s",
              qPrintable(answers.asked.join(" | ")));
    }
    {
        Answers answers({"Bake Selection", "Cancel"});
        CHECK(!flatten_actions::makeLocalAsking(*project.undo, project.stage, chair, arc, nullptr), "cancelled at the second");
        CHECK(answers.asked.size() == 2 && answers.asked[1].contains("3 prim") && answers.asked[1].contains("shot.usda"),
              "which says how much is written, and where: %s", qPrintable(answers.asked.value(1)));
        CHECK(!s->GetRootLayer()->GetPrimAtPath(SdfPath("/__Flattened")), "and nothing is written");
    }
    {
        Answers answers({"Keep Variants", "Make Local"});
        CHECK(flatten_actions::makeLocalAsking(*project.undo, project.stage, chair, arc, nullptr), "made local");
        CHECK(shown(s, "/World/Chair") == before, "it shows the same");
        const SdfPrimSpecHandle local = s->GetRootLayer()->GetPrimAtPath(SdfPath("/__Flattened/World_Chair"));
        CHECK(local && local->GetVariantSets().size() == 2, "with its two sets");
    }

    // The menu entry: for a file's arc, greyed out with why when it can't be.
    QMenu menu;
    const ArcInfo payload = arcTo(project.stage, "/World/Stool", "./assets/chair.usda");
    QAction* action = flatten_actions::addMakeLocalEntry(&menu, &menu, project.undo.get(), project.stage, SdfPath("/World/Stool"), payload, nullptr);
    CHECK(action && action->text() == "Make Local..." && action->isEnabled(), "a payload's menu has Make Local");
    for (const ArcInfo& inside : usdcc::usd::compositionArcs(s->GetPrimAtPath(SdfPath("/World/Inside")))) {
        if (inside.type != ArcInfo::Type::Reference) continue;
        QAction* none = flatten_actions::addMakeLocalEntry(&menu, &menu, project.undo.get(), project.stage, SdfPath("/World/Inside"), inside, nullptr);
        CHECK(inside.assetPath.empty() ? none == nullptr : (none && !none->isEnabled() && !none->toolTip().isEmpty()),
              "an internal reference has none, one from inside another arc is greyed out");
    }
}

USDCC_TEST(flatten_actions_variant_set) {
    Project project("prop.usda");
    CHECK(project.stage, "the prop opens");
    if (!project.stage) return;
    const UsdStageRefPtr& s = project.usd();
    const SdfLayerHandle layer = s->GetRootLayer();
    QUndoStack* stack = project.undo->stack(project.stage);
    const SdfPath prop("/Prop");

    CHECK(flatten_actions::whyNotFlattenVariantSet(project.stage, prop, "lod").isEmpty(), "a set of the root layer can be flattened: %s",
          qPrintable(flatten_actions::whyNotFlattenVariantSet(project.stage, prop, "lod")));
    CHECK(flatten_actions::whyNotFlattenVariantSet(project.stage, SdfPath("/FromFile"), "lod").contains("isn't written"),
          "one a file brings can't");
    CHECK(flatten_actions::whyNotFlattenVariantSet(project.stage, SdfPath("/Both"), "s").contains("weak.usda"),
          "nor one another layer adds to: %s", qPrintable(flatten_actions::whyNotFlattenVariantSet(project.stage, SdfPath("/Both"), "s")));
    CHECK(!flatten_actions::flattenVariantSet(*project.undo, project.stage, SdfPath("/Both"), "s") && stack->count() == 0,
          "and it is refused");

    const std::string before = shown(s, "/Prop");
    select(s, "/Prop", {{"detail", "coarse"}, {"look", "blue"}});
    const std::string beforeCoarseBlue = shown(s, "/Prop");
    s->GetSessionLayer()->Clear();

    CHECK(flatten_actions::flattenVariantSet(*project.undo, project.stage, prop, "lod"), "flattened");
    CHECK(stack->undoText() == "Flatten Variant Set lod on Prop", "one step: [%s]", qPrintable(stack->undoText()));
    CHECK(shown(s, "/Prop") == before, "the prop shows the same:\n%s\nbefore:\n%s", shown(s, "/Prop").c_str(), before.c_str());

    const SdfPrimSpecHandle spec = layer->GetPrimAtPath(prop);
    std::vector<std::string> sets;
    for (const auto& each : spec->GetVariantSets()) sets.push_back(each.first);
    std::string setText;
    for (const std::string& each : sets) setText += each + " ";
    CHECK(sets == (std::vector<std::string>{"look", "detail"}), "the set is gone, and the one nested in it is the prim's: %s", setText.c_str());
    std::vector<std::string> names;
    layer->GetFieldAs<SdfStringListOp>(prop, SdfFieldKeys->VariantSetNames).ApplyOperations(&names);
    std::string nameText;
    for (const std::string& each : names) nameText += each + " ";
    CHECK(names == (std::vector<std::string>{"detail", "look"}), "the prim names both: %s", nameText.c_str());
    const std::map<std::string, std::string> selections = spec->GetVariantSelections();
    CHECK(selections == (std::map<std::string, std::string>{{"detail", "fine"}, {"look", "red"}}), "and selects what it did");
    CHECK(layer->GetFieldAs<int>(SdfPath("/Prop.own"), SdfFieldKeys->Default) == 1, "the prim's own value stays");
    CHECK(!layer->HasSpec(SdfPath("/Prop.fromWeak")), "a value a weaker layer overrides isn't written");
    CHECK(layer->GetFieldAs<int>(SdfPath("/Prop.fromVariant"), SdfFieldKeys->Default) == 3, "the variant's own is");
    CHECK(layer->HasField(SdfPath("/Prop.moving"), SdfFieldKeys->TimeSamples), "with its samples");
    CHECK(layer->HasSpec(SdfPath("/Prop/Geo.sides")) && !layer->HasSpec(SdfPath("/Prop/Geo.faces")), "below it too");

    select(s, "/Prop", {{"detail", "coarse"}, {"look", "blue"}});
    CHECK(shown(s, "/Prop") == beforeCoarseBlue, "the other sets switch as before:\n%s\nbefore:\n%s", shown(s, "/Prop").c_str(),
          beforeCoarseBlue.c_str());
    s->GetSessionLayer()->Clear();

    stack->undo();
    CHECK(shown(s, "/Prop") == before && layer->GetPrimAtPath(prop)->GetVariantSets().size() == 2 &&
              layer->HasSpec(SdfPath("/Prop{lod=low}Geo")),
          "undo brings the set back");

    // In the prim's menu, greyed out with why.
    QMenu menu;
    QAction* can = flatten_actions::addFlattenVariantSetEntry(&menu, &menu, project.undo.get(), project.stage, prop, "look");
    QAction* cannot = flatten_actions::addFlattenVariantSetEntry(&menu, &menu, project.undo.get(), project.stage, SdfPath("/FromFile"), "lod");
    CHECK(can && can->isEnabled() && cannot && !cannot->isEnabled() && cannot->toolTip().contains("isn't written"),
          "the entry is there, and greyed out for a file's set");
    can->trigger();
    CHECK(stack->undoText() == "Flatten Variant Set look on Prop" && layer->GetPrimAtPath(prop)->GetVariantSets().size() == 1,
          "and flattens: [%s]", qPrintable(stack->undoText()));
    CHECK(shown(s, "/Prop") == before, "the prop still shows the same");
}

USDCC_TEST(flatten_actions_export) {
    Project project("shot.usda");
    if (!project.stage) return;
    const UsdStageRefPtr& s = project.usd();
    QDir(project.dir.path()).mkdir("out");
    const QString file = project.dir.filePath("out/flat.usda");

    CHECK(flatten_actions::variantPrims(project.stage) == 3, "three prims have variant sets (%d)", flatten_actions::variantPrims(project.stage));
    const flatten_actions::Exported out = flatten_actions::exportFlattened(project.stage, file);
    CHECK(out.ok() && out.bytes > 0 && out.variantSets == 6, "written: %d sets, %lld bytes: %s", out.variantSets,
          static_cast<long long>(out.bytes), qPrintable(out.error));
    CHECK(out.summary().contains("6 variant set"), "and says so: %s", qPrintable(out.summary()));

    const SdfLayerRefPtr flat = SdfLayer::FindOrOpen(file.toStdString());
    CHECK(flat && flat->GetExternalReferences().empty(), "the file names no other layer, not itself either");
    if (!flat) return;
    CHECK(flat->GetFieldAs<double>(SdfPath::AbsoluteRootPath(), SdfFieldKeys->TimeCodesPerSecond) == 48.0, "and has the stage's frame rate");
    const SdfAssetPath map = flat->GetFieldAs<SdfAssetPath>(SdfPath("/World/Chair/Geo.map"), SdfFieldKeys->Default);
    CHECK(map.GetAssetPath() == "../assets/wood.png", "a texture is named from the file's folder: %s", map.GetAssetPath().c_str());
    const UsdStageRefPtr after = UsdStage::Open(flat);
    CHECK(after && shown(after, "/World") == shown(s, "/World"), "it shows the same");
    for (const char* lod : {"high", "low"}) {
        for (const char* look : {"red", "blue"}) {
            select(s, "/World/Chair", {{"lod", lod}, {"look", look}});
            select(after, "/World/Chair", {{"lod", lod}, {"look", look}});
            CHECK(shown(after, "/World/Chair") == shown(s, "/World/Chair"), "%s %s shows the same", lod, look);
        }
    }
    s->GetSessionLayer()->Clear();

    flatten_actions::ExportOptions baked;
    baked.keepVariants = false;
    const QString plain = project.dir.filePath("out/baked.usdc");
    const flatten_actions::Exported bakedOut = flatten_actions::exportFlattened(project.stage, plain, baked);
    const SdfLayerRefPtr bakedLayer = bakedOut.ok() ? SdfLayer::FindOrOpen(plain.toStdString()) : SdfLayerRefPtr();
    CHECK(bakedLayer && bakedOut.variantSets == 0 && bakedLayer->GetPrimAtPath(SdfPath("/World/Chair"))->GetVariantSets().empty(),
          "baked, it has no set");

    CHECK(!flatten_actions::exportFlattened(project.stage, file).ok(), "a file that is open as a layer is refused");
    CHECK(!flatten_actions::exportFlattened(project.stage, project.dir.filePath("out/flat.txt")).ok(), "and a name that isn't USD's");
    CHECK(!flatten_actions::exportFlattened(nullptr, project.dir.filePath("out/none.usda")).ok(), "and no stage");
}

USDCC_TEST(flatten_actions_in_the_attribute_editor) {
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir settings;
    const usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                             settings.filePath(QStringLiteral("ui.ini")));
    Project project("shot.usda");
    if (!project.stage) return;
    usdcc::usd::AttributesViewPanel panel(&project.stages, project.stage, project.undo, QStringLiteral("Attributes"));
    panel.resize(500, 800);
    panel.show();
    project.stages.setSelectedPaths(project.stage, {SdfPath("/World/Chair")});
    settle();
    QMenu* menu = nullptr;
    for (QToolButton* button : panel.findChildren<QToolButton*>()) {
        if (button->toolTip() != "Reference actions" || !button->menu()) continue;
        Q_EMIT button->menu()->aboutToShow();
        menu = button->menu();
        break;
    }
    QAction* action = menu ? entry(menu, "Make Local...") : nullptr;
    CHECK(action && action->isEnabled(), "a reference's menu has Make Local");
    if (!action) return;
    const std::string before = shown(project.usd(), "/World/Chair");
    Answers answers({"Bake Selection", "Make Local"});
    action->trigger();
    settle(200);
    CHECK(project.usd()->GetRootLayer()->GetPrimAtPath(SdfPath("/__Flattened/World_Chair")) && shown(project.usd(), "/World/Chair") == before,
          "which makes it local once the menu has closed");
}
