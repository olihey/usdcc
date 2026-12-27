// A reference made a payload and back (docs/done/COMPOSITION_ARCS.md §9): prim_actions'
// convertArc() keeps the entry's part of the list op, its index and its fields, loads the
// payload it makes and is one undo step; convertArcs() does many and counts what it left
// alone; and the three menus offer it: an arc's in the Attribute Editor, the Outliner's
// Composition submenu and a file's row in the Dependencies panel. Runs in usdcc_ui_tests.
#include "dependency_files.h"
#include "test_harness.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/arc_convert.h"
#include "usdcc/usd/attributes_view_panel.h"
#include "usdcc/usd/composition_arcs.h"
#include "usdcc/usd/dependencies.h"
#include "usdcc/usd/dependencies_view_panel.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/payload.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/usd/editTarget.h>
#include <pxr/usd/usd/payloads.h>
#include <pxr/usd/usd/references.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/stageLoadRules.h>

#include <QApplication>
#include <QElapsedTimer>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QUndoStack>

#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>

using usdcc::usd::ArcInfo;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
namespace prim_actions = usdcc::usd::prim_actions;
namespace arc_convert = usdcc::usd::arc_convert;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
std::vector<ArcInfo> arcsOf(const StageRefPtr& stage, const char* path, ArcInfo::Type type) {
    std::vector<ArcInfo> arcs = usdcc::usd::compositionArcs(stage->usdStage()->GetPrimAtPath(SdfPath(path)));
    arcs.erase(std::remove_if(arcs.begin(), arcs.end(), [type](const ArcInfo& a) { return a.type != type; }), arcs.end());
    return arcs;
}

// The arc of `path` to `file`, of whichever kind.
ArcInfo arcTo(const StageRefPtr& stage, const char* path, const char* file) {
    for (const ArcInfo& arc : usdcc::usd::compositionArcs(stage->usdStage()->GetPrimAtPath(SdfPath(path)))) {
        if (arc.assetPath == file) return arc;
    }
    ArcInfo none;
    none.type = ArcInfo::Type::Variant;
    return none;
}

// "a b | c": a list's prepended files, then its appended ones; "= a b" for an explicit list.
template <typename Proxy>
std::string written(const Proxy& list) {
    std::string text;
    auto add = [&text](const auto& items) {
        for (std::size_t i = 0; i < items.size(); ++i) {
            const auto item = items[i];
            if (!text.empty() && text.back() != ' ') text += ' ';
            text += std::string(item.GetAssetPath()).empty() ? "<" + item.GetPrimPath().GetString() + ">" : item.GetAssetPath();
        }
    };
    if (list.IsExplicit()) {
        text = "= ";
        add(list.GetExplicitItems());
        return text;
    }
    add(list.GetPrependedItems());
    text += " | ";
    add(list.GetAppendedItems());
    return text;
}

void settle(int ms = 60) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) QApplication::processEvents();
}

// Until `done`, for up to five seconds: on a busy machine a panel's refresh can take longer.
bool settleUntil(const std::function<bool()>& done) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 5000) QApplication::processEvents();
    return done();
}

QAction* entry(const QMenu* menu, const QString& text) {
    for (QAction* action : menu->actions()) {
        if (action->text() == text) return action;
    }
    return nullptr;
}

// Answers the question box that opens next: its Change button, or Cancel.
void answerNext(bool change, QString* text) {
    QTimer::singleShot(0, qApp, [change, text]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box) return;
        if (text) *text = box->text();
        box->button(change ? QMessageBox::Yes : QMessageBox::Cancel)->click();
    });
}
}  // namespace

USDCC_TEST(arc_convert_keeps_place_and_fields) {
    StageManager stages;
    UndoManager undo;
    const StageRefPtr stage = stages.createStage();
    const UsdStageRefPtr& s = stage->usdStage();
    s->DefinePrim(SdfPath("/Chair"), TfToken("Xform"));
    s->DefinePrim(SdfPath("/_class"), TfToken("Xform"));
    const SdfPath chair("/Chair");
    const SdfPrimSpecHandle spec = s->GetRootLayer()->GetPrimAtPath(chair);
    QUndoStack* stack = undo.stack(stage);

    // References: a, b</Seat> with an offset, prepended; c appended. A payload p, prepended.
    spec->GetReferenceList().GetPrependedItems().push_back(SdfReference("./a.usda"));
    spec->GetReferenceList().GetPrependedItems().push_back(SdfReference("./b.usda", SdfPath("/Seat"), SdfLayerOffset(10.0, 2.0)));
    spec->GetReferenceList().GetAppendedItems().push_back(SdfReference("./c.usda"));
    spec->GetPayloadList().GetPrependedItems().push_back(SdfPayload("./p.usda"));
    CHECK(written(spec->GetReferenceList()) == "./a.usda ./b.usda | ./c.usda", "%s", written(spec->GetReferenceList()).c_str());

    // The second prepended reference becomes the second prepended payload, with its fields.
    const ArcInfo b = arcTo(stage, "/Chair", "./b.usda");
    CHECK(prim_actions::whyNotConvertArc(stage, chair, b).isEmpty(), "an arc of the edit target can be converted");
    CHECK(prim_actions::convertArc(undo, stage, chair, b), "reference to payload");
    CHECK(written(spec->GetReferenceList()) == "./a.usda | ./c.usda", "it left the references: %s",
          written(spec->GetReferenceList()).c_str());
    CHECK(written(spec->GetPayloadList()) == "./p.usda ./b.usda | ", "and is a payload at the same index: %s",
          written(spec->GetPayloadList()).c_str());
    const std::vector<ArcInfo> payloads = arcsOf(stage, "/Chair", ArcInfo::Type::Payload);
    const auto made = std::find_if(payloads.begin(), payloads.end(), [](const ArcInfo& a) { return a.assetPath == "./b.usda"; });
    CHECK(made != payloads.end() && made->primPath == SdfPath("/Seat") && made->layerOffset == SdfLayerOffset(10.0, 2.0),
          "with its prim and its offset");
    CHECK(stack->count() == 1 && stack->undoText() == "Change Reference to Payload on Chair", "one step: [%s]",
          qPrintable(stack->undoText()));
    stack->undo();
    CHECK(written(spec->GetReferenceList()) == "./a.usda ./b.usda | ./c.usda" && written(spec->GetPayloadList()) == "./p.usda | ",
          "undone: %s / %s", written(spec->GetReferenceList()).c_str(), written(spec->GetPayloadList()).c_str());
    stack->redo();
    CHECK(written(spec->GetPayloadList()) == "./p.usda ./b.usda | ", "redone");

    // An appended one stays appended.
    CHECK(prim_actions::convertArc(undo, stage, chair, arcTo(stage, "/Chair", "./c.usda")), "an appended reference");
    CHECK(written(spec->GetPayloadList()) == "./p.usda ./b.usda | ./c.usda", "%s", written(spec->GetPayloadList()).c_str());

    // And back: the first prepended payload is the first prepended reference.
    const ArcInfo p = arcTo(stage, "/Chair", "./p.usda");
    CHECK(p.type == ArcInfo::Type::Payload && prim_actions::convertArc(undo, stage, chair, p), "payload to reference");
    CHECK(written(spec->GetReferenceList()) == "./p.usda ./a.usda | ", "%s", written(spec->GetReferenceList()).c_str());
    CHECK(stack->undoText() == "Change Payload to Reference on Chair", "[%s]", qPrintable(stack->undoText()));

    // An explicit list: into an empty list as explicit, into one with entries as prepended,
    // which keeps them.
    s->DefinePrim(SdfPath("/Explicit"), TfToken("Xform"));
    const SdfPrimSpecHandle explicitSpec = s->GetRootLayer()->GetPrimAtPath(SdfPath("/Explicit"));
    explicitSpec->GetReferenceList().GetExplicitItems().push_back(SdfReference("./x.usda"));
    explicitSpec->GetReferenceList().GetExplicitItems().push_back(SdfReference("./y.usda"));
    explicitSpec->GetReferenceList().GetExplicitItems().push_back(SdfReference("./z.usda"));
    CHECK(prim_actions::convertArc(undo, stage, SdfPath("/Explicit"), arcTo(stage, "/Explicit", "./y.usda")), "an explicit one");
    CHECK(written(explicitSpec->GetReferenceList()) == "= ./x.usda ./z.usda" && written(explicitSpec->GetPayloadList()) == "= ./y.usda",
          "explicit there too: %s / %s", written(explicitSpec->GetReferenceList()).c_str(),
          written(explicitSpec->GetPayloadList()).c_str());
    CHECK(prim_actions::convertArc(undo, stage, SdfPath("/Explicit"), arcTo(stage, "/Explicit", "./x.usda")), "a second");
    CHECK(written(explicitSpec->GetPayloadList()) == "= ./x.usda ./y.usda", "at its index among the explicit items: %s",
          written(explicitSpec->GetPayloadList()).c_str());
    // The last one: an explicit list left empty would say `references = None`. It's cleared,
    // unless a weaker layer has references for it to block.
    CHECK(prim_actions::convertArc(undo, stage, SdfPath("/Explicit"), arcTo(stage, "/Explicit", "./z.usda")), "the last");
    CHECK(!explicitSpec->HasInfo(SdfFieldKeys->References), "no empty explicit list is left behind");
    {
        const SdfLayerRefPtr weaker = SdfLayer::CreateAnonymous("weaker.usda");
        SdfCreatePrimInLayer(weaker, SdfPath("/Blocking"))->GetReferenceList().GetPrependedItems().push_back(SdfReference("./w.usda"));
        s->GetRootLayer()->InsertSubLayerPath(weaker->GetIdentifier());
        s->DefinePrim(SdfPath("/Blocking"), TfToken("Xform"));
        const SdfPrimSpecHandle blocking = s->GetRootLayer()->GetPrimAtPath(SdfPath("/Blocking"));
        blocking->GetReferenceList().GetExplicitItems().push_back(SdfReference("./only.usda"));
        CHECK(arcsOf(stage, "/Blocking", ArcInfo::Type::Reference).size() == 2, "the weaker layer's reference is listed");
        CHECK(prim_actions::convertArc(undo, stage, SdfPath("/Blocking"), arcTo(stage, "/Blocking", "./only.usda")), "over a weaker one");
        CHECK(blocking->HasInfo(SdfFieldKeys->References) && blocking->GetReferenceList().IsExplicit() &&
                  blocking->GetReferenceList().GetExplicitItems().size() == 0,
              "the empty explicit list stays, still blocking it");
        stack->undo();
        s->GetRootLayer()->RemoveSubLayerPath(0);
    }
    s->DefinePrim(SdfPath("/Mixed"), TfToken("Xform"));
    const SdfPrimSpecHandle mixed = s->GetRootLayer()->GetPrimAtPath(SdfPath("/Mixed"));
    mixed->GetReferenceList().GetExplicitItems().push_back(SdfReference("./x.usda"));
    mixed->GetPayloadList().GetAppendedItems().push_back(SdfPayload("./q.usda"));
    CHECK(prim_actions::convertArc(undo, stage, SdfPath("/Mixed"), arcTo(stage, "/Mixed", "./x.usda")), "into a list with entries");
    CHECK(written(mixed->GetPayloadList()) == "./x.usda | ./q.usda", "which keeps them: %s", written(mixed->GetPayloadList()).c_str());

    // An internal reference becomes an internal payload.
    CHECK(prim_actions::addArc(undo, stage, SdfPath("/Mixed"), ArcInfo::Type::Reference, "", SdfPath("/_class")), "this file");
    std::vector<ArcInfo> internal = arcsOf(stage, "/Mixed", ArcInfo::Type::Reference);
    CHECK(internal.size() == 1 && internal[0].assetPath.empty() && prim_actions::convertArc(undo, stage, SdfPath("/Mixed"), internal[0]),
          "an internal reference");
    CHECK(written(mixed->GetPayloadList()) == "</_class> ./x.usda | ./q.usda", "%s", written(mixed->GetPayloadList()).c_str());

    // Custom data: a payload has none. convertArc() says what goes and converts; many skip it.
    s->DefinePrim(SdfPath("/Noted"), TfToken("Xform"));
    SdfReference noted("./n.usda");
    noted.SetCustomData(VtDictionary{{"note", VtValue(std::string("keep me"))}, {"author", VtValue(std::string("me"))}});
    s->GetRootLayer()->GetPrimAtPath(SdfPath("/Noted"))->GetReferenceList().GetPrependedItems().push_back(noted);
    const ArcInfo n = arcTo(stage, "/Noted", "./n.usda");
    CHECK(prim_actions::arcCustomDataKeys(stage, SdfPath("/Noted"), n) == std::vector<std::string>({"author", "note"}),
          "the keys it would lose, sorted");
    CHECK(prim_actions::arcCustomDataKeys(stage, chair, arcTo(stage, "/Chair", "./a.usda")).empty(), "none on a plain one");
    const prim_actions::ArcConversion skipped =
        prim_actions::convertArcs(undo, stage, prim_actions::arcsOfKind(stage, {SdfPath("/Noted")}, ArcInfo::Type::Reference));
    CHECK(skipped.converted == 0 && skipped.customData == 1 && arcsOf(stage, "/Noted", ArcInfo::Type::Reference).size() == 1,
          "many leave it a reference");
    CHECK(skipped.summary(ArcInfo::Type::Reference) ==
              "No reference was converted\n1 kept as a reference: a payload can't carry its custom data",
          "%s", qPrintable(skipped.summary(ArcInfo::Type::Reference)));

    // Other kinds of arc, and arcs another layer writes.
    CHECK(prim_actions::addArc(undo, stage, chair, ArcInfo::Type::Inherit, "", SdfPath("/_class")), "an inherit");
    const std::vector<ArcInfo> inherits = arcsOf(stage, "/Chair", ArcInfo::Type::Inherit);
    CHECK(inherits.size() == 1 && !prim_actions::whyNotConvertArc(stage, chair, inherits[0]).isEmpty() &&
              !prim_actions::convertArc(undo, stage, chair, inherits[0]),
          "an inherit isn't converted");
    const SdfLayerRefPtr session = s->GetSessionLayer();
    s->SetEditTarget(UsdEditTarget(session));
    const ArcInfo fromRoot = arcTo(stage, "/Chair", "./a.usda");
    const int steps = stack->count();
    CHECK(!fromRoot.editable && prim_actions::whyNotConvertArc(stage, chair, fromRoot).contains("another layer") &&
              !prim_actions::convertArc(undo, stage, chair, fromRoot) && stack->count() == steps,
          "an arc of another layer is refused: %s", qPrintable(prim_actions::whyNotConvertArc(stage, chair, fromRoot)));
    s->SetEditTarget(UsdEditTarget(s->GetRootLayer()));
}

USDCC_TEST(arc_convert_loads_the_payload_and_does_many) {
    QTemporaryDir dir;
    usdcc::test::writeDependencyFiles(dir);
    StageManager stages;
    UndoManager undo;
    const StageRefPtr stage = stages.openStage(dir.filePath(QStringLiteral("root.usda")).toStdString());
    CHECK(stage, "the stage opens");
    if (!stage) return;
    const UsdStageRefPtr& s = stage->usdStage();
    QUndoStack* stack = undo.stack(stage);
    const SdfPath a("/A");

    // A stage that loads nothing: the new payload is loaded all the same, and undo puts the
    // rules back.
    s->SetLoadRules(UsdStageLoadRules::LoadNone());
    const UsdStageLoadRules before = s->GetLoadRules();
    CHECK(s->GetPrimAtPath(SdfPath("/A/Leg")), "the reference's contents are there");
    CHECK(prim_actions::convertArc(undo, stage, a, arcTo(stage, "/A", "./chair.usda")), "to a payload");
    CHECK(s->GetPrimAtPath(a).HasAuthoredPayloads() && !s->GetPrimAtPath(a).HasAuthoredReferences(), "it's a payload");
    CHECK(s->GetPrimAtPath(SdfPath("/A/Leg")) && s->GetLoadRules().IsLoaded(a), "and loaded: the viewport doesn't empty");
    CHECK(!s->GetLoadRules().IsLoaded(SdfPath("/P")), "nothing else is");
    CHECK(stack->count() == 1, "one step for the arc and the load");
    stack->undo();
    CHECK(s->GetPrimAtPath(a).HasAuthoredReferences() && s->GetLoadRules() == before && s->GetPrimAtPath(SdfPath("/A/Leg")),
          "undone, the rules as they were");
    stack->redo();
    CHECK(s->GetPrimAtPath(a).HasAuthoredPayloads() && s->GetLoadRules().IsLoaded(a) && s->GetPrimAtPath(SdfPath("/A/Leg")),
          "redone, loaded again");
    stack->undo();
    s->SetLoadRules(UsdStageLoadRules::LoadAll());

    // Many: the selection's references, as one step. /FromSub's is written in sub.usda.
    const std::vector<SdfPath> selection = {SdfPath("/A"), SdfPath("/B"), SdfPath("/P"), SdfPath("/FromSub"), SdfPath("/T")};
    const std::vector<prim_actions::PrimArc> references = prim_actions::arcsOfKind(stage, selection, ArcInfo::Type::Reference);
    CHECK(references.size() == 3, "A's, B's and FromSub's: %zu", references.size());
    const int steps = stack->index();
    const prim_actions::ArcConversion done = prim_actions::convertArcs(undo, stage, references);
    CHECK(done.converted == 2 && done.prims == 2 && done.customData == 0 && done.otherLayers == 1, "%d %d %d %d", done.converted,
          done.prims, done.customData, done.otherLayers);
    CHECK(done.summary(ArcInfo::Type::Reference) ==
              "Converted 2 references on 2 prims\n1 left alone: written in another layer, or inside another arc",
          "%s", qPrintable(done.summary(ArcInfo::Type::Reference)));
    CHECK(s->GetPrimAtPath(a).HasAuthoredPayloads() && s->GetPrimAtPath(SdfPath("/B")).HasAuthoredPayloads() &&
              s->GetPrimAtPath(SdfPath("/B/Leg")),
          "both are payloads, loaded");
    CHECK(stack->index() == steps + 1 && stack->undoText() == "Convert References to Payloads", "one step: [%s]",
          qPrintable(stack->undoText()));

    // And back, by the file: every payload that names chair.usda, P's heavy.usda left alone.
    const std::vector<usdcc::usd::Dependency> files = usdcc::usd::stageDependencies(s);
    const auto chair = std::find_if(files.begin(), files.end(), [](const usdcc::usd::Dependency& file) {
        return file.assetPath.find("chair.usda") != std::string::npos;
    });
    CHECK(chair != files.end(), "chair.usda is a dependency");
    if (chair == files.end()) return;
    CHECK((chair->kinds & usdcc::usd::Dependency::Payload) && (chair->kinds & usdcc::usd::Dependency::Reference),
          "both a reference and a payload now");
    std::vector<prim_actions::PrimArc> toChair;
    for (auto& [prim, arc] : usdcc::usd::dependencyArcs(s, *chair, ArcInfo::Type::Payload)) toChair.push_back({prim, arc});
    CHECK(toChair.size() == 2, "the two payloads to it: %zu", toChair.size());
    const prim_actions::ArcConversion back = prim_actions::convertArcs(undo, stage, toChair);
    CHECK(back.converted == 2 && back.summary(ArcInfo::Type::Payload) == "Converted 2 payloads on 2 prims", "%s",
          qPrintable(back.summary(ArcInfo::Type::Payload)));
    CHECK(s->GetPrimAtPath(a).HasAuthoredReferences() && !s->GetPrimAtPath(a).HasAuthoredPayloads() &&
              s->GetPrimAtPath(SdfPath("/P")).HasAuthoredPayloads(),
          "references again, the other payload untouched");
    CHECK(stack->undoText() == "Convert Payloads to References", "[%s]", qPrintable(stack->undoText()));
    CHECK(prim_actions::convertArcs(undo, stage, {}).converted == 0, "nothing given, nothing done");
}

USDCC_TEST(arc_convert_menus) {
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir settings;
    const usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                             settings.filePath(QStringLiteral("ui.ini")));
    QTemporaryDir dir;
    usdcc::test::writeDependencyFiles(dir);
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr stage = stages.openStage(dir.filePath(QStringLiteral("root.usda")).toStdString());
    CHECK(stage, "the stage opens");
    if (!stage) return;
    const UsdStageRefPtr& s = stage->usdStage();
    QUndoStack* stack = undo->stack(stage);

    // The Attribute Editor: an arc's ⋮ menu, after Remove.
    {
        usdcc::usd::AttributesViewPanel panel(&stages, stage, undo, QStringLiteral("Attributes"));
        panel.resize(500, 800);
        panel.show();
        stages.setSelectedPaths(stage, {SdfPath("/A")});
        auto arcMenu = [&panel](const char* tip) -> QMenu* {
            for (QToolButton* button : panel.findChildren<QToolButton*>()) {
                if (button->toolTip() == tip && button->menu()) {
                    Q_EMIT button->menu()->aboutToShow();
                    return button->menu();
                }
            }
            return nullptr;
        };
        settleUntil([&]() { return arcMenu("Reference actions") != nullptr; });
        QMenu* menu = arcMenu("Reference actions");
        CHECK(menu && menu->actions().size() > 1 && menu->actions()[0]->text() == "Remove" &&
                  menu->actions()[1]->text() == "Change to Payload" && menu->actions()[1]->isEnabled(),
              "a reference's menu has Change to Payload, next to Remove");
        if (menu && entry(menu, "Change to Payload")) entry(menu, "Change to Payload")->trigger();
        settleUntil([&]() { return arcMenu("Payload actions") != nullptr; });
        CHECK(s->GetPrimAtPath(SdfPath("/A")).HasAuthoredPayloads() && stack->undoText() == "Change Reference to Payload on A",
              "which converts it: [%s]", qPrintable(stack->undoText()));
        menu = arcMenu("Payload actions");
        CHECK(menu && entry(menu, "Change to Reference") && !entry(menu, "Change to Payload"), "the payload's has Change to Reference");
        if (menu && entry(menu, "Change to Reference")) entry(menu, "Change to Reference")->trigger();
        settleUntil([&]() { return arcMenu("Reference actions") != nullptr; });
        CHECK(s->GetPrimAtPath(SdfPath("/A")).HasAuthoredReferences() && !s->GetPrimAtPath(SdfPath("/A")).HasAuthoredPayloads(),
              "and back");

        // An arc another layer writes: there, greyed out, with why.
        stages.setSelectedPaths(stage, {SdfPath("/FromSub")});
        // The panel has A's arc until it follows the selection.
        settleUntil([&]() {
            QMenu* shown = arcMenu("Reference actions");
            const QAction* change = shown ? entry(shown, "Change to Payload") : nullptr;
            return change && !change->isEnabled();
        });
        menu = arcMenu("Reference actions");
        QAction* other = menu ? entry(menu, "Change to Payload") : nullptr;
        CHECK(other && !other->isEnabled() && other->toolTip().contains("another layer"), "greyed out for another layer's arc: %s",
              other ? qPrintable(other->toolTip()) : "no entry");
    }

    // Custom data is asked about, naming the keys.
    {
        SdfReference noted("./leg.usda");
        noted.SetCustomData(VtDictionary{{"note", VtValue(std::string("keep me"))}});
        s->DefinePrim(SdfPath("/Noted"), TfToken("Xform"));
        s->GetRootLayer()->GetPrimAtPath(SdfPath("/Noted"))->GetReferenceList().GetPrependedItems().push_back(noted);
        const ArcInfo arc = arcTo(stage, "/Noted", "./leg.usda");
        QString asked;
        answerNext(false, &asked);
        CHECK(!arc_convert::convertAsking(*undo, stage, SdfPath("/Noted"), arc, nullptr), "cancelled");
        CHECK(asked.contains("note") && asked.contains("custom data"), "it names what goes: %s", qPrintable(asked));
        CHECK(s->GetPrimAtPath(SdfPath("/Noted")).HasAuthoredReferences(), "and nothing changed");
        answerNext(true, nullptr);
        CHECK(arc_convert::convertAsking(*undo, stage, SdfPath("/Noted"), arc, nullptr) &&
                  s->GetPrimAtPath(SdfPath("/Noted")).HasAuthoredPayloads(),
              "agreed to, it converts");
        stack->undo();
    }

    // The Outliner's menu: the Composition submenu ends with the pair, for the selection.
    {
        QMenu menu;
        usdcc::usd::PrimMenuContext context;
        context.undo = undo.get();
        context.stageManager = &stages;
        context.stage = stage;
        context.clicked = SdfPath("/T");  // a prim with no arc of its own
        context.paths = {SdfPath("/T"), SdfPath("/A"), SdfPath("/B"), SdfPath("/P")};
        usdcc::usd::populatePrimMenu(&menu, context);
        QMenu* composition = nullptr;
        for (QAction* action : menu.actions()) {
            if (action->menu() && action->text() == "Composition") composition = action->menu();
        }
        CHECK(composition, "the submenu is there for a selection with arcs");
        QAction* toPayloads = composition ? entry(composition, "Convert References to Payloads") : nullptr;
        QAction* toReferences = composition ? entry(composition, "Convert Payloads to References") : nullptr;
        CHECK(toPayloads && toPayloads->isEnabled() && toReferences && toReferences->isEnabled(), "with both entries");
        const int steps = stack->index();
        if (toPayloads) toPayloads->trigger();
        CHECK(s->GetPrimAtPath(SdfPath("/A")).HasAuthoredPayloads() && s->GetPrimAtPath(SdfPath("/B")).HasAuthoredPayloads() &&
                  stack->index() == steps + 1,
              "the selection's references, as one step");
        stack->undo();

        // A selection with nothing to convert has no entries.
        QMenu plain;
        context.clicked = SdfPath("/T");
        context.paths = {SdfPath("/T")};
        usdcc::usd::populatePrimMenu(&plain, context);
        bool any = false;
        for (QAction* action : plain.actions()) any = any || (action->menu() && action->text() == "Composition");
        CHECK(!any, "no Composition submenu for a prim without arcs");
    }

    // The Dependencies panel: a file's row.
    {
        usdcc::usd::DependenciesViewPanel panel(&stages, stage, undo);
        panel.setShowAssetAttributes(false);
        panel.resize(800, 500);
        panel.show();
        settle(300);
        auto row = [&panel](const char* name) {
            for (int i = 0; i < int(panel.dependencies().size()); ++i) {
                const std::string& path = panel.dependencies()[i].resolvedPath;
                if (path.size() >= strlen(name) && path.compare(path.size() - strlen(name), std::string::npos, name) == 0) return i;
            }
            return -1;
        };
        const int chair = row("chair.usda");
        const int heavy = row("heavy.usda");
        CHECK(chair >= 0 && heavy >= 0, "both files are listed");
        QMenu menu;
        if (chair >= 0) panel.populateFileMenu(&menu, chair);
        QAction* toPayloads = entry(&menu, "Convert References to Payloads");
        QAction* toReferences = entry(&menu, "Convert Payloads to References");
        CHECK(toPayloads && toPayloads->isEnabled(), "a referenced file's references can be converted");
        CHECK(toReferences && !toReferences->isEnabled() && !toReferences->toolTip().isEmpty(), "it has no payload: greyed out");
        const int steps = stack->index();
        if (toPayloads) toPayloads->trigger();
        // A, B and the two instances are written in root.usda; FromSub's is in sub.usda.
        int payloads = 0;
        for (const char* path : {"/A", "/B", "/I1", "/I2"}) payloads += s->GetPrimAtPath(SdfPath(path)).HasAuthoredPayloads() ? 1 : 0;
        CHECK(payloads == 4 && s->GetPrimAtPath(SdfPath("/FromSub")).HasAuthoredReferences() && stack->index() == steps + 1,
              "every arc to the file the edit target writes, as one step: %d", payloads);
        stack->undo();

        QMenu heavyMenu;
        if (heavy >= 0) panel.populateFileMenu(&heavyMenu, heavy);
        QAction* back = entry(&heavyMenu, "Convert Payloads to References");
        CHECK(back && back->isEnabled(), "a payload's file offers the way back");
        if (back) back->trigger();
        CHECK(s->GetPrimAtPath(SdfPath("/P")).HasAuthoredReferences() && !s->GetPrimAtPath(SdfPath("/P")).HasAuthoredPayloads(),
              "which makes it a reference");
    }
    QStandardPaths::setTestModeEnabled(false);
}
