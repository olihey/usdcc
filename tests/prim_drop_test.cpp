// Prims dragged from one stage into another (docs/in-progress/CROSS_STAGE.md §3 to §6): what the
// keys mean, the copy with its placements, the reference with its placement op and what it needs of
// its source, the refusals, the move, the menu's entries, Paste Special, and the three places a
// drag lands: another stage's Outliner, a viewport and the Attribute Editor's Composition section.
// Runs in usdcc_ui_tests (Qt's offscreen platform), with the model's own calls and the events a
// drag sends, as Qt's drag runs a loop of its own.
#include "test_harness.h"

#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/category_section.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/attributes_view_panel.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/prim_clipboard.h"
#include "usdcc/usd/prim_drop.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usd_prim_tree_model.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/base/gf/ray.h>
#include <pxr/base/gf/vec2d.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/payload.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/xformable.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QSortFilterProxyModel>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTreeView>
#include <QUndoStack>

#include <algorithm>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using usdcc::usd::OutlinerViewPanel;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
using usdcc::usd::UsdPrimTreeModel;
namespace prim_drop = usdcc::usd::prim_drop;
namespace prim_copy = usdcc::usd::prim_copy;
using prim_copy::Place;
using prim_drop::Kind;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
void settle() {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 60) QApplication::processEvents();
}

const char* const kHead = "#usda 1.0\n(\n    defaultPrim = \"World\"\n    metersPerUnit = 0.01\n    upAxis = \"Y\"\n)\n\n";

// Two stages saved beside each other. set.usda has /World moved to (10, 0, 0) with a
// Chair at (1, 2, 3) and a Table at (5, 0, 0) in it; shot.usda has /World at the origin
// and /Set moved as the set's World is.
struct Scene {
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale{*static_cast<QApplication*>(QCoreApplication::instance()), settings.filePath(QStringLiteral("ui.ini"))};
    QTemporaryDir dir;
    StageManager manager;
    std::shared_ptr<UndoManager> undo = std::make_shared<UndoManager>();
    StageRefPtr set;
    StageRefPtr shot;

    Scene() {
        QStandardPaths::setTestModeEnabled(true);
        usdcc::ui::appSettings().remove(QStringLiteral("Outliner/placeFromOtherStage"));
        undo->trackSelection(manager);
        write("set.usda", std::string(kHead) +
                              "def Xform \"World\"\n{\n    double3 xformOp:translate = (10, 0, 0)\n"
                              "    uniform token[] xformOpOrder = [\"xformOp:translate\"]\n\n"
                              "    def Xform \"Chair\"\n    {\n        double3 xformOp:translate = (1, 2, 3)\n"
                              "        uniform token[] xformOpOrder = [\"xformOp:translate\"]\n\n"
                              "        def Cube \"Seat\"\n        {\n        }\n    }\n\n"
                              "    def Xform \"Table\"\n    {\n        double3 xformOp:translate = (5, 0, 0)\n"
                              "        uniform token[] xformOpOrder = [\"xformOp:translate\"]\n\n"
                              "        def Cube \"Top\"\n        {\n        }\n    }\n}\n");
        write("shot.usda", std::string(kHead) +
                               "def Xform \"World\"\n{\n    def Xform \"Props\"\n    {\n    }\n}\n\n"
                               "def Xform \"Set\"\n{\n    double3 xformOp:translate = (10, 0, 0)\n"
                               "    uniform token[] xformOpOrder = [\"xformOp:translate\"]\n}\n");
        set = manager.openStage(path("set.usda"));
        shot = manager.openStage(path("shot.usda"));
    }
    ~Scene() { QStandardPaths::setTestModeEnabled(false); }
    std::string path(const char* name) const { return dir.filePath(QString::fromUtf8(name)).toStdString(); }
    void write(const char* name, const std::string& text) const {
        std::ofstream out(path(name));
        out << text;
    }
    bool has(const char* primPath) const { return static_cast<bool>(shot->usdStage()->GetPrimAtPath(SdfPath(primPath))); }
    GfVec3d at(const char* primPath) const {
        const UsdGeomXformable xformable(shot->usdStage()->GetPrimAtPath(SdfPath(primPath)));
        return xformable ? xformable.ComputeLocalToWorldTransform(UsdTimeCode::Default()).ExtractTranslation() : GfVec3d(-999.0);
    }
    // The set's prims as a drag's source.
    prim_drop::Source source(const std::vector<const char*>& prims, const StageRefPtr& from = {}) const {
        const StageRefPtr stage = from ? from : set;
        std::vector<SdfPath> paths;
        for (const char* prim : prims) paths.emplace_back(prim);
        QMimeData mime;
        mime.setData(QString::fromLatin1(usdcc::usd::prim_clipboard::kOriginMimeType),
                     usdcc::usd::prim_clipboard::originData(usdcc::usd::prim_clipboard::originFor(stage->usdStage(), paths)));
        return prim_drop::sourceOf(&mime, &manager);
    }
    QUndoStack* stack() const { return undo->stack(shot); }
};

prim_drop::Target under(const char* parent, int row = -1) {
    prim_drop::Target target;
    target.parent = SdfPath(parent);
    target.row = row;
    return target;
}

bool closeTo(const GfVec3d& a, const GfVec3d& b) { return (a - b).GetLength() < 1e-6; }

// The first reference or payload written on the prim in the shot's root layer, as
// "asset<prim>".
std::string arcOf(const Scene& s, const char* primPath, bool payload = false) {
    const SdfPrimSpecHandle spec = s.shot->usdStage()->GetRootLayer()->GetPrimAtPath(SdfPath(primPath));
    if (!spec) return "no spec";
    std::string asset;
    SdfPath prim;
    if (payload) {
        if (spec->GetPayloadList().GetPrependedItems().empty()) return "none";
        const SdfPayload arc = spec->GetPayloadList().GetPrependedItems()[0];
        asset = arc.GetAssetPath();
        prim = arc.GetPrimPath();
    } else {
        if (spec->GetReferenceList().GetPrependedItems().empty()) return "none";
        const SdfReference arc = spec->GetReferenceList().GetPrependedItems()[0];
        asset = arc.GetAssetPath();
        prim = arc.GetPrimPath();
    }
    return asset + (prim.IsEmpty() ? "" : "<" + prim.GetString() + ">");
}

std::string opOrder(const Scene& s, const char* primPath) {
    VtTokenArray order;
    s.shot->usdStage()->GetPrimAtPath(SdfPath(primPath)).GetAttribute(TfToken("xformOpOrder")).Get(&order);
    std::string text;
    for (const TfToken& op : order) text += (text.empty() ? "" : " ") + op.GetString();
    return text;
}
}  // namespace

USDCC_TEST(prim_drop_keys) {
    using prim_drop::Keys;
    CHECK(prim_drop::keysFor(Qt::NoModifier) == Keys::Copy, "a plain drop copies");
    CHECK(prim_drop::keysFor(Qt::ShiftModifier) == Keys::Copy, "Shift alone is a file's payload, not a prim's");
    CHECK(prim_drop::keysFor(Qt::ControlModifier | Qt::ShiftModifier) == Keys::Reference, "Ctrl+Shift references");
    CHECK(prim_drop::keysFor(Qt::AltModifier) == Keys::Menu, "Alt alone opens the menu");
    CHECK(prim_drop::keysFor(Qt::AltModifier | Qt::ShiftModifier) == Keys::Copy, "Alt with another key isn't the menu");
#ifdef Q_OS_MACOS
    CHECK(prim_drop::keysFor(Qt::AltModifier | Qt::ControlModifier) == Keys::Reference, "Option+Command references on macOS");
#else
    CHECK(prim_drop::keysFor(Qt::AltModifier | Qt::ControlModifier) == Keys::Copy, "Alt+Ctrl means nothing elsewhere");
#endif
    QStandardPaths::setTestModeEnabled(true);
    usdcc::ui::appSettings().remove(QStringLiteral("Outliner/placeFromOtherStage"));
    CHECK(prim_drop::defaultPlace() == Place::World, "where it stood, unless the setting says otherwise");
    usdcc::ui::appSettings().setValue(QStringLiteral("Outliner/placeFromOtherStage"), QStringLiteral("origin"));
    CHECK(prim_drop::defaultPlace() == Place::Origin, "the setting's placement");
    usdcc::ui::appSettings().remove(QStringLiteral("Outliner/placeFromOtherStage"));
    QStandardPaths::setTestModeEnabled(false);
}

USDCC_TEST(prim_drop_copies_between_stages) {
    Scene s;
    const prim_drop::Source chair = s.source({"/World/Chair"});
    CHECK(chair.known() && chair.stage == s.set && chair.paths.size() == 1 && chair.named() == "Chair", "the drag names its stage and prim");

    // What it will do, and then that.
    prim_drop::Plan plan = prim_drop::plan(chair, s.shot, under("/World/Props"), Kind::Copy, Place::World);
    CHECK(plan.ok() && plan.note == QString::fromUtf8("Copy \"Chair\" from set.usda \xE2\x86\x92 /World/Props, where it stood"), "%s",
          qPrintable(plan.ok() ? plan.note : plan.refusal));
    s.manager.setCurrentStage(s.set);
    prim_drop::Dropped dropped = prim_drop::drop(s.manager, *s.undo, chair, s.shot, under("/World/Props"), Kind::Copy, Place::World);
    CHECK(dropped.ok() && dropped.prims == std::vector<SdfPath>{SdfPath("/World/Props/Chair")}, "a copy under the row: %s",
          qPrintable(dropped.error));
    CHECK(s.has("/World/Props/Chair/Seat") && arcOf(s, "/World/Props/Chair") == "none", "the prim itself, not a reference");
    CHECK(closeTo(s.at("/World/Props/Chair"), GfVec3d(11, 2, 3)), "where it stood in the set");
    CHECK(s.manager.currentStage() == s.shot && s.manager.selectedPaths(s.shot) == dropped.prims, "the target is current, the copy selected");
    CHECK(s.stack()->undoText() == "Copy Chair from set.usda", "[%s]", qPrintable(s.stack()->undoText()));
    CHECK(s.set->usdStage()->GetPrimAtPath(SdfPath("/World/Chair")) && s.undo->stack(s.set)->index() == 0, "the source is left alone");
    s.stack()->undo();
    CHECK(!s.has("/World/Props/Chair"), "one undo takes it away");

    // The other two placements.
    dropped = prim_drop::drop(s.manager, *s.undo, chair, s.shot, under("/World"), Kind::Copy, Place::Local);
    CHECK(dropped.ok() && closeTo(s.at("/World/Chair"), GfVec3d(1, 2, 3)), "with its own transform");
    s.stack()->undo();
    dropped = prim_drop::drop(s.manager, *s.undo, chair, s.shot, under("/World"), Kind::Copy, Place::Origin);
    CHECK(dropped.ok() && closeTo(s.at("/World/Chair"), GfVec3d(0, 0, 0)), "at the parent's origin");
    s.stack()->undo();

    // Between rows: before row 0 of the root. A name that's taken gets the next one.
    dropped = prim_drop::drop(s.manager, *s.undo, s.source({"/World"}), s.shot, under("/", 0), Kind::Copy, Place::World);
    std::vector<std::string> names;
    for (const UsdPrim& child : s.shot->usdStage()->GetPseudoRoot().GetAllChildren()) names.push_back(child.GetName());
    CHECK(dropped.ok() && names == std::vector<std::string>({"World1", "World", "Set"}), "at the row dropped on, as World1: %zu", names.size());
    CHECK(!s.has("/World/Chair"), "the shot's own World is untouched");
    s.stack()->undo();

    // At a point (a viewport): the first prim there, the next keeping its place from it.
    prim_drop::Target point = under("/World");
    point.point = GfVec3d(100, 0, 50);
    const prim_drop::Source two = s.source({"/World/Chair", "/World/Table"});
    plan = prim_drop::plan(two, s.shot, point, Kind::Copy, Place::World);
    CHECK(plan.ok() && plan.note == QString::fromUtf8("Copy 2 prims from set.usda \xE2\x86\x92 /World  at (100, 0, 50)"), "%s",
          qPrintable(plan.note));
    const int before = s.stack()->index();
    dropped = prim_drop::drop(s.manager, *s.undo, two, s.shot, point, Kind::Copy, Place::World);
    CHECK(dropped.ok() && closeTo(s.at("/World/Chair"), GfVec3d(100, 0, 50)), "the first at the point");
    CHECK(closeTo(s.at("/World/Table"), GfVec3d(104, -2, 47)), "the second where it was from the first");
    CHECK(s.stack()->index() == before + 1 && s.stack()->undoText() == "Copy 2 Prims from set.usda", "one step: [%s]",
          qPrintable(s.stack()->undoText()));
    s.stack()->undo();

    // A refused drop changes nothing.
    s.shot->usdStage()->GetPrimAtPath(SdfPath("/World/Props")).SetActive(false);
    const int steps = s.stack()->index();
    dropped = prim_drop::drop(s.manager, *s.undo, chair, s.shot, under("/World/Props"), Kind::Copy, Place::World);
    CHECK(!dropped.ok() && s.stack()->index() == steps, "not under an inactive prim: %s", qPrintable(dropped.error));
}

USDCC_TEST(prim_drop_references) {
    Scene s;
    const prim_drop::Source chair = s.source({"/World/Chair"});

    // Under a parent that stands elsewhere than the set's: one op ahead of the file's own.
    prim_drop::Plan plan = prim_drop::plan(chair, s.shot, under("/World/Props"), Kind::Reference, Place::World);
    CHECK(plan.ok() && plan.save == prim_drop::Save::None &&
              plan.note == QString::fromUtf8("Reference \"Chair\" as saved in set.usda \xE2\x86\x92 /World/Props, where it stood"),
          "%s", qPrintable(plan.ok() ? plan.note : plan.refusal));
    prim_drop::Dropped dropped = prim_drop::drop(s.manager, *s.undo, chair, s.shot, under("/World/Props"), Kind::Reference, Place::World);
    CHECK(dropped.ok() && dropped.prims == std::vector<SdfPath>{SdfPath("/World/Props/Chair")}, "%s", qPrintable(dropped.error));
    CHECK(arcOf(s, "/World/Props/Chair") == "./set.usda</World/Chair>", "a relative path, and the prim: %s", arcOf(s, "/World/Props/Chair").c_str());
    const UsdPrim made = s.shot->usdStage()->GetPrimAtPath(SdfPath("/World/Props/Chair"));
    CHECK(made.GetTypeName() == TfToken("Xform") && s.shot->usdStage()->GetRootLayer()->GetPrimAtPath(made.GetPath())->GetTypeName().IsEmpty(),
          "no type of its own: the source's comes through");
    CHECK(s.has("/World/Props/Chair/Seat") && closeTo(s.at("/World/Props/Chair"), GfVec3d(11, 2, 3)), "where it stood");
    CHECK(opOrder(s, "/World/Props/Chair") == "xformOp:transform:placement xformOp:translate", "%s", opOrder(s, "/World/Props/Chair").c_str());
    CHECK(s.stack()->undoText() == "Reference Chair from set.usda", "[%s]", qPrintable(s.stack()->undoText()));
    CHECK(s.manager.selectedPaths(s.shot) == dropped.prims, "and selected");

    // §5.1: both stages hold the same layer, so an edit in the set shows here at once.
    s.set->usdStage()->GetPrimAtPath(SdfPath("/World/Chair")).GetAttribute(TfToken("xformOp:translate")).Set(GfVec3d(1, 7, 3));
    CHECK(closeTo(s.at("/World/Props/Chair"), GfVec3d(11, 7, 3)), "an unsaved edit of the source shows in the target");
    s.set->usdStage()->GetRootLayer()->Reload(/*force=*/true);
    s.stack()->undo();
    CHECK(!s.has("/World/Props/Chair"), "one undo takes it away");

    // Under a parent that stands where the set's does: no op, and nothing but the arc.
    dropped = prim_drop::drop(s.manager, *s.undo, chair, s.shot, under("/Set"), Kind::Reference, Place::World);
    CHECK(dropped.ok() && closeTo(s.at("/Set/Chair"), GfVec3d(11, 2, 3)) &&
              !s.shot->usdStage()->GetRootLayer()->GetAttributeAtPath(SdfPath("/Set/Chair.xformOpOrder")),
          "none when its parents don't move it");
    s.stack()->undo();

    // The other placements, and a payload.
    dropped = prim_drop::drop(s.manager, *s.undo, chair, s.shot, under("/World"), Kind::Reference, Place::Local);
    CHECK(dropped.ok() && closeTo(s.at("/World/Chair"), GfVec3d(1, 2, 3)) && opOrder(s, "/World/Chair") == "xformOp:translate",
          "with its own transform: no op");
    s.stack()->undo();
    dropped = prim_drop::drop(s.manager, *s.undo, chair, s.shot, under("/World"), Kind::Payload, Place::Origin);
    CHECK(dropped.ok() && closeTo(s.at("/World/Chair"), GfVec3d(0, 0, 0)) && arcOf(s, "/World/Chair", true) == "./set.usda</World/Chair>",
          "a payload at the origin: %s", arcOf(s, "/World/Chair", true).c_str());
    CHECK(s.has("/World/Chair/Seat") && s.stack()->undoText() == "Payload Chair from set.usda", "loaded: [%s]", qPrintable(s.stack()->undoText()));
    s.stack()->undo();

    // The file's default prim needs no prim path.
    dropped = prim_drop::drop(s.manager, *s.undo, s.source({"/World"}), s.shot, under("/World/Props"), Kind::Reference, Place::Local);
    CHECK(dropped.ok() && arcOf(s, "/World/Props/World") == "./set.usda", "%s", arcOf(s, "/World/Props/World").c_str());
    s.stack()->undo();

    // At a point.
    prim_drop::Target point = under("/Set");
    point.point = GfVec3d(100, 0, 50);
    dropped = prim_drop::drop(s.manager, *s.undo, s.source({"/World/Chair", "/World/Table"}), s.shot, point, Kind::Reference, Place::World);
    CHECK(dropped.ok() && closeTo(s.at("/Set/Chair"), GfVec3d(100, 0, 50)) && closeTo(s.at("/Set/Table"), GfVec3d(104, -2, 47)),
          "the first at the point, the second keeping its place from it");
    s.stack()->undo();

    // The arc on a prim that exists: no new prim.
    plan = prim_drop::plan(chair, s.shot, under("/World/Props"), Kind::ReferenceOnto, Place::World, SdfPath("/World/Props"));
    CHECK(plan.ok() && plan.note == "Add reference to Props: \"Chair\" as saved in set.usda", "%s", qPrintable(plan.note));
    dropped = prim_drop::drop(s.manager, *s.undo, chair, s.shot, under("/World/Props"), Kind::ReferenceOnto, Place::World, SdfPath("/World/Props"));
    CHECK(dropped.ok() && arcOf(s, "/World/Props") == "./set.usda</World/Chair>" && s.has("/World/Props/Seat") && !s.has("/World/Props/Chair"),
          "the arc on the prim: %s", arcOf(s, "/World/Props").c_str());
    CHECK(s.stack()->undoText() == "Add Reference to Props", "[%s]", qPrintable(s.stack()->undoText()));
}

USDCC_TEST(prim_drop_source_must_be_saved) {
    Scene s;
    // Unsaved changes: only saving makes the reference possible.
    s.set->usdStage()->DefinePrim(SdfPath("/World/Lamp"), TfToken("Xform"));
    prim_drop::Source lamp = s.source({"/World/Lamp"});
    prim_drop::Plan plan = prim_drop::plan(lamp, s.shot, under("/World"), Kind::Reference, Place::Local);
    CHECK(plan.ok() && plan.save == prim_drop::Save::Save && plan.note.contains("(save it first)"), "%s", qPrintable(plan.note));
    prim_drop::Dropped dropped = prim_drop::drop(s.manager, *s.undo, lamp, s.shot, under("/World"), Kind::Reference, Place::Local);
    CHECK(!dropped.ok() && dropped.error == "set.usda has unsaved changes. Save it before referencing it." && !s.has("/World/Lamp"), "%s",
          qPrintable(dropped.error));
    CHECK(prim_drop::plan(lamp, s.shot, under("/World"), Kind::Copy, Place::Local).save == prim_drop::Save::None, "a copy needs nothing saved");
    QString error;
    CHECK(prim_drop::saveSource(s.manager, &lamp, prim_drop::Save::Save, QString(), &error), "saved: %s", qPrintable(error));
    dropped = prim_drop::drop(s.manager, *s.undo, lamp, s.shot, under("/World"), Kind::Reference, Place::Local);
    CHECK(dropped.ok() && arcOf(s, "/World/Lamp") == "./set.usda</World/Lamp>", "then it's referenced: %s", qPrintable(dropped.error));

    // Never saved: Save As, and the drop goes on with the stage that takes its place.
    const StageRefPtr fresh = s.manager.createStage();
    fresh->usdStage()->DefinePrim(SdfPath("/Rig"), TfToken("Xform"));
    prim_drop::Source rig = s.source({"/Rig"}, fresh);
    plan = prim_drop::plan(rig, s.shot, under("/World"), Kind::Reference, Place::Local);
    CHECK(plan.ok() && plan.save == prim_drop::Save::SaveAs, "an unsaved stage must be saved as a file");
    dropped = prim_drop::drop(s.manager, *s.undo, rig, s.shot, under("/World"), Kind::Reference, Place::Local);
    CHECK(!dropped.ok() && dropped.error.startsWith("Save ") && dropped.error.endsWith(" before referencing it."), "%s", qPrintable(dropped.error));
    const prim_drop::Choices menu = prim_drop::choices(rig, s.shot, under("/World"), SdfPath(), Place::World);
    bool says = false;
    for (const prim_drop::Choice& choice : menu.entries) {
        if (choice.kind == Kind::Reference) says = choice.enabled && choice.label.startsWith("Reference as child (save ") && choice.label.endsWith(" first)");
    }
    CHECK(says, "the menu's entry says so beforehand");
    CHECK(prim_drop::saveSource(s.manager, &rig, prim_drop::Save::SaveAs, QString::fromStdString(s.path("rig.usda")), &error), "saved as: %s",
          qPrintable(error));
    CHECK(rig.stage && rig.stage != fresh && rig.usd == rig.stage->usdStage() && !rig.usd->GetRootLayer()->IsAnonymous(),
          "the source is the stage that took its place");
    dropped = prim_drop::drop(s.manager, *s.undo, rig, s.shot, under("/World"), Kind::Reference, Place::Local);
    CHECK(dropped.ok() && arcOf(s, "/World/Rig") == "./rig.usda</Rig>", "and it's referenced: %s %s", qPrintable(dropped.error),
          arcOf(s, "/World/Rig").c_str());
}

USDCC_TEST(prim_drop_refusals_menu_and_move) {
    Scene s;
    const prim_drop::Source chair = s.source({"/World/Chair"});

    // A cycle: the shot already uses the set, so the set can't reference the shot.
    s.shot->usdStage()->GetPrimAtPath(SdfPath("/World/Props")).GetReferences().AddReference("./set.usda", SdfPath("/World/Table"));
    const prim_drop::Source props = s.source({"/World/Props"}, s.shot);
    prim_drop::Plan plan = prim_drop::plan(props, s.set, under("/World"), Kind::Reference, Place::World);
    CHECK(!plan.ok() && plan.refusal == "Can't drop here: shot.usda already uses set.usda", "%s", qPrintable(plan.refusal));
    CHECK(prim_drop::plan(props, s.set, under("/World"), Kind::Copy, Place::World).ok(), "a copy is still possible");
    // §5.3: a prim that is itself a reference.
    s.shot->usdStage()->GetRootLayer()->Save();
    const StageRefPtr third = s.manager.createStage();
    third->usdStage()->DefinePrim(SdfPath("/World"), TfToken("Xform"));
    plan = prim_drop::plan(props, third, under("/World"), Kind::Reference, Place::World);
    CHECK(plan.ok() && plan.note.contains("Props is a reference to set.usda in shot.usda. A copy keeps that reference."), "%s",
          qPrintable(plan.ok() ? plan.note : plan.refusal));

    // The same stage, another usdcc, a drag that says nothing.
    CHECK(!prim_drop::plan(s.source({"/World"}, s.shot), s.shot, under("/Set"), Kind::Copy, Place::World).ok(), "not into its own stage");
    prim_drop::Source elsewhere = chair;
    elsewhere.origin.process += 1;
    QMimeData remote;
    remote.setData(QString::fromLatin1(usdcc::usd::prim_clipboard::kOriginMimeType), usdcc::usd::prim_clipboard::originData(elsewhere.origin));
    const prim_drop::Source other = prim_drop::sourceOf(&remote, &s.manager);
    plan = prim_drop::plan(other, s.shot, under("/World"), Kind::Copy, Place::World);
    CHECK(!other.usd && !plan.ok() && plan.refusal == "Copy and paste to bring prims from another usdcc", "%s", qPrintable(plan.refusal));
    QMimeData bare;
    CHECK(!prim_drop::plan(prim_drop::sourceOf(&bare, &s.manager), s.shot, under("/World"), Kind::Copy, Place::World).ok(), "no origin, no drop");

    // The menu: on a row, and where there's no prim dropped on.
    auto labels = [](const prim_drop::Choices& choices) {
        std::string text;
        for (const prim_drop::Choice& choice : choices.entries) {
            if (!text.empty()) text += choice.separated ? " | " : ", ";
            text += std::string(choice.plain ? "*" : "") + (choice.enabled ? "" : "(") + choice.label.toStdString() + (choice.enabled ? "" : ")");
        }
        return text;
    };
    prim_drop::Choices menu = prim_drop::choices(chair, s.shot, under("/Set"), SdfPath("/Set"), Place::World);
    CHECK(menu.title == "Drop \"Chair\" from set.usda on /Set" && menu.places, "%s", qPrintable(menu.title));
    CHECK(labels(menu) ==
              "*Copy as child, Copy flattened as child | Reference as child, Payload as child, Add reference to Set, "
              "Add payload to Set | Move here",
          "%s", labels(menu).c_str());
    prim_drop::Target point = under("/World");
    point.point = GfVec3d(1, 0, 1);
    menu = prim_drop::choices(chair, s.shot, point, SdfPath(), Place::World);
    CHECK(menu.title == "Drop \"Chair\" from set.usda in /World" && !menu.places &&
              labels(menu) == "*Copy as child, Copy flattened as child | Reference as child, Payload as child | Move here",
          "%s: %s", qPrintable(menu.title), labels(menu).c_str());
    // With Alt the hover says the menu comes.
    plan = prim_drop::planFor(chair, s.shot, under("/Set"), Qt::AltModifier, SdfPath("/Set"));
    CHECK(plan.ok() && plan.note == QString::fromUtf8("Choose what to do with \"Chair\" from set.usda \xE2\x86\x92 /Set"), "%s", qPrintable(plan.note));
    CHECK(prim_drop::planFor(chair, s.shot, under("/Set"), Qt::ControlModifier | Qt::ShiftModifier).note.startsWith("Reference "),
          "with Ctrl+Shift a reference");

    // A flattened copy has no arc left. The shot's Props is a reference to the set's Table.
    prim_drop::Dropped dropped = prim_drop::drop(s.manager, *s.undo, props, third, under("/World"), Kind::CopyFlattened, Place::Local);
    const SdfPrimSpecHandle flat = third->usdStage()->GetRootLayer()->GetPrimAtPath(SdfPath("/World/Props"));
    CHECK(dropped.ok() && flat && !flat->HasReferences() && third->usdStage()->GetPrimAtPath(SdfPath("/World/Props/Top")), "%s",
          qPrintable(dropped.error));
    dropped = prim_drop::drop(s.manager, *s.undo, props, third, under("/"), Kind::Copy, Place::Local);
    const SdfPrimSpecHandle kept = third->usdStage()->GetRootLayer()->GetPrimAtPath(SdfPath("/Props"));
    CHECK(dropped.ok() && kept && kept->HasReferences(), "a plain copy keeps the reference: %s", qPrintable(dropped.error));

    // A move: the copy here, and a cut on the source's own stack.
    dropped = prim_drop::drop(s.manager, *s.undo, chair, s.shot, under("/Set"), Kind::Move, Place::World);
    CHECK(dropped.ok() && dropped.moved == "Moved Chair to shot.usda" && s.has("/Set/Chair/Seat"), "%s", qPrintable(dropped.error));
    const UsdPrim gone = s.set->usdStage()->GetPrimAtPath(SdfPath("/World/Chair"));
    CHECK(!gone || !gone.IsActive(), "the set no longer has it");
    CHECK(s.undo->stack(s.set)->undoText() == "Cut Chair" && s.stack()->undoText() == "Move Chair from set.usda", "[%s] [%s]",
          qPrintable(s.undo->stack(s.set)->undoText()), qPrintable(s.stack()->undoText()));
    s.undo->stack(s.set)->undo();
    CHECK(s.set->usdStage()->GetPrimAtPath(SdfPath("/World/Chair")).IsActive() && s.has("/Set/Chair"), "undoing the cut leaves the copy");
}

USDCC_TEST(prim_drop_paste_special) {
    Scene s;
    using prim_drop::Special;
    QApplication::clipboard()->clear();
    CHECK(!prim_drop::whyNotPasteSpecial(Special::Reference, s.manager, s.shot).isEmpty(), "nothing to paste from an empty clipboard");

    CHECK(usdcc::usd::prim_clipboard::copy(s.set, {SdfPath("/World/Chair")}).isEmpty(), "the chair is copied");
    s.manager.setSelectedPaths(s.shot, {SdfPath("/World/Props")});
    CHECK(prim_drop::whyNotPasteSpecial(Special::Reference, s.manager, s.shot).isEmpty() &&
              prim_drop::whyNotPasteSpecial(Special::Flattened, s.manager, s.shot).isEmpty(),
          "it can be pasted as a reference and flattened");
    prim_drop::Dropped pasted = prim_drop::pasteSpecial(Special::Reference, s.manager, *s.undo, s.shot, Place::World);
    CHECK(pasted.ok() && arcOf(s, "/World/Props/Chair") == "./set.usda</World/Chair>" && closeTo(s.at("/World/Props/Chair"), GfVec3d(11, 2, 3)),
          "a reference under the selected prim, where it stood: %s", qPrintable(pasted.error));
    s.stack()->undo();
    s.manager.setSelectedPaths(s.shot, {SdfPath("/World/Props")});
    pasted = prim_drop::pasteSpecial(Special::Payload, s.manager, *s.undo, s.shot, Place::Origin);
    CHECK(pasted.ok() && arcOf(s, "/World/Props/Chair", true) == "./set.usda</World/Chair>" && closeTo(s.at("/World/Props/Chair"), GfVec3d(0, 0, 0)),
          "a payload, with the placement chosen: %s", qPrintable(pasted.error));
    s.stack()->undo();

    // Flattened: the set's Lamp is a reference, and arrives as what it shows.
    s.write("lamp.usda", std::string(kHead) + "def Xform \"World\"\n{\n    def Sphere \"Bulb\"\n    {\n    }\n}\n");
    s.set->usdStage()->DefinePrim(SdfPath("/World/Lamp")).GetReferences().AddReference("./lamp.usda");
    CHECK(usdcc::usd::prim_clipboard::copy(s.set, {SdfPath("/World/Lamp")}).isEmpty(), "the lamp is copied");
    s.manager.setSelectedPaths(s.shot, {SdfPath("/World/Props")});
    pasted = prim_drop::pasteSpecial(Special::Flattened, s.manager, *s.undo, s.shot, Place::Local);
    const SdfPrimSpecHandle flat = s.shot->usdStage()->GetRootLayer()->GetPrimAtPath(SdfPath("/World/Props/Lamp"));
    CHECK(pasted.ok() && flat && !flat->HasReferences() && s.has("/World/Props/Lamp/Bulb"), "flattened: %s", qPrintable(pasted.error));

    // Text that says nothing of its stage can't be referenced.
    QApplication::clipboard()->setText(QStringLiteral("#usda 1.0\n\ndef Xform \"Loose\"\n{\n}\n"));
    CHECK(prim_drop::whyNotPasteSpecial(Special::Reference, s.manager, s.shot) == "The clipboard doesn't say which stage its prims are from",
          "%s", qPrintable(prim_drop::whyNotPasteSpecial(Special::Reference, s.manager, s.shot)));
    QApplication::clipboard()->clear();
}

// The three places a drag of another stage's rows lands.
USDCC_TEST(prim_drop_onto_outliner_viewport_and_composition_section) {
    Scene s;
    OutlinerViewPanel from(&s.manager, s.set, s.undo, QStringLiteral("Outliner"));
    OutlinerViewPanel panel(&s.manager, s.shot, s.undo, QStringLiteral("Outliner"));
    panel.resize(400, 400);
    panel.show();
    settle();
    auto modelOf = [](OutlinerViewPanel& outliner) {
        auto* proxy = static_cast<QSortFilterProxyModel*>(outliner.findChild<QTreeView*>()->model());
        return static_cast<UsdPrimTreeModel*>(proxy->sourceModel());
    };
    UsdPrimTreeModel* source = modelOf(from);
    UsdPrimTreeModel* model = modelOf(panel);
    QLabel* note = nullptr;
    for (auto* label : panel.findChildren<QLabel*>(QStringLiteral("propertyNote"))) note = label;
    if (!note) return;
    std::unique_ptr<QMimeData> chair(source->mimeData({source->fetchPath(SdfPath("/World/Chair"))}));
    const QModelIndex props = model->fetchPath(SdfPath("/World/Props"));

    // The Outliner: the drag offers a move, and the drop is a copy all the same.
    CHECK(model->canDropMimeData(chair.get(), Qt::MoveAction, -1, 0, props), "another stage's row can be dropped on a row");
    CHECK(note->isVisible() && note->text() == QString::fromUtf8("Copy \"Chair\" from set.usda \xE2\x86\x92 /World/Props, where it stood"), "%s",
          qPrintable(note->text()));
    CHECK(model->dropMimeData(chair.get(), Qt::MoveAction, -1, 0, props), "the drop's accepted");
    settle();
    CHECK(s.has("/World/Props/Chair/Seat") && arcOf(s, "/World/Props/Chair") == "none", "a copy under the row");
    CHECK(s.set->usdStage()->GetPrimAtPath(SdfPath("/World/Chair")).IsActive() && s.undo->stack(s.set)->index() == 0, "and the set keeps its own");
    s.stack()->undo();
    settle();

    // The same paths as the shot's own prims: the shot's are never moved by it.
    std::unique_ptr<QMimeData> world(source->mimeData({source->fetchPath(SdfPath("/World"))}));
    CHECK(model->dropMimeData(world.get(), Qt::MoveAction, -1, 0, model->fetchPath(SdfPath("/Set"))), "the set's World onto the shot's Set");
    settle();
    CHECK(s.has("/World/Props") && s.has("/Set/World/Chair"), "the shot's own World stays, the set's is copied");
    s.stack()->undo();
    settle();

    // Ctrl+Shift references, between rows too; the empty space is the root.
    model->setDropModifiers(Qt::ControlModifier | Qt::ShiftModifier);
    CHECK(model->canDropMimeData(chair.get(), Qt::MoveAction, 0, 0, QModelIndex()) &&
              note->text() == QString::fromUtf8("Reference \"Chair\" as saved in set.usda \xE2\x86\x92 the root, where it stood"),
          "%s", qPrintable(note->text()));
    CHECK(model->dropMimeData(chair.get(), Qt::MoveAction, 0, 0, QModelIndex()), "dropped before the first row");
    settle();
    CHECK(arcOf(s, "/Chair") == "./set.usda</World/Chair>" && s.shot->usdStage()->GetPseudoRoot().GetAllChildren().front().GetName() == "Chair",
          "a reference, at the row dropped on: %s", arcOf(s, "/Chair").c_str());
    s.stack()->undo();
    settle();

    // Alt opens the menu, with the placements; an entry does what it says.
    model->setDropModifiers(Qt::AltModifier);
    CHECK(model->dropMimeData(chair.get(), Qt::MoveAction, -1, 0, props), "an Alt drop is accepted");
    model->setDropModifiers(Qt::NoModifier);
    settle();
    QMenu* menu = nullptr;
    for (QMenu* candidate : panel.findChildren<QMenu*>()) {
        if (candidate->isVisible()) menu = candidate;
    }
    CHECK(menu && !s.has("/World/Props/Chair"), "the menu is open, and nothing is done yet");
    if (!menu) return;
    QStringList texts;
    QAction* onto = nullptr;
    QAction* origin = nullptr;
    for (QAction* action : menu->actions()) {
        if (action->isSeparator()) continue;
        texts << action->text();
        if (action->text() == QStringLiteral("Copy as child")) onto = action;
        if (action->text() == QStringLiteral("At the Parent's Origin")) origin = action;
    }
    CHECK(texts.size() == 11 && texts.front() == "Drop \"Chair\" from set.usda on /World/Props" && texts.contains("Move here") &&
              texts.contains("Where It Stood"),
          "%s", qPrintable(texts.join(QStringLiteral(" | "))));
    CHECK(onto && origin && origin->isCheckable() && !origin->isChecked(), "the placements are choices, the setting's one checked");
    if (!onto || !origin) return;
    origin->trigger();
    onto->trigger();
    menu->close();
    settle();
    CHECK(s.has("/World/Props/Chair") && closeTo(s.at("/World/Props/Chair"), GfVec3d(0, 0, 0)), "copied with the placement chosen in the menu");
    s.stack()->undo();
    settle();

    // The Attribute Editor's Composition section: a reference on the prim shown.
    usdcc::usd::AttributesViewPanel attributes(&s.manager, s.shot, s.undo, QStringLiteral("Attributes"));
    attributes.resize(500, 800);
    attributes.show();
    s.manager.setSelectedPaths(s.shot, {SdfPath("/World/Props")});
    settle();
    usdcc::ui::CategorySection* section = nullptr;
    for (usdcc::ui::CategorySection* candidate : attributes.findChildren<usdcc::ui::CategorySection*>()) {
        if (candidate->key() == QStringLiteral("composition")) section = candidate;
    }
    CHECK(section, "the Composition section");
    if (!section) return;
    QDragEnterEvent overSection(QPoint(10, 5), Qt::MoveAction, chair.get(), Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(section, &overSection);
    CHECK(overSection.isAccepted() && overSection.dropAction() == Qt::MoveAction, "the section takes the row, as the move the drag offers");
    QDropEvent onSection(QPoint(10, 5), Qt::MoveAction, chair.get(), Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(section, &onSection);
    settle();
    CHECK(arcOf(s, "/World/Props") == "./set.usda</World/Chair>" && s.has("/World/Props/Seat") && !s.has("/World/Props/Chair"),
          "the arc on the prim shown: %s", arcOf(s, "/World/Props").c_str());
    CHECK(s.set->usdStage()->GetPrimAtPath(SdfPath("/World/Chair")).IsActive(), "and the set keeps its chair");
    // The shot's own rows mean nothing to it.
    std::unique_ptr<QMimeData> own(model->mimeData({model->fetchPath(SdfPath("/Set"))}));
    QDragEnterEvent ownRow(QPoint(10, 5), Qt::MoveAction, own.get(), Qt::LeftButton, Qt::NoModifier);
    ownRow.ignore();
    for (usdcc::ui::CategorySection* candidate : attributes.findChildren<usdcc::ui::CategorySection*>()) {
        if (candidate->key() == QStringLiteral("composition")) section = candidate;
    }
    QApplication::sendEvent(section, &ownRow);
    CHECK(!ownRow.isAccepted(), "a row of its own stage isn't taken");
    s.stack()->undo();
    settle();

    // A viewport: a copy under the default prim, at the point under the cursor.
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto viewport = std::make_unique<usdcc::usd::ViewportViewPanel>(&s.manager, s.shot, toolSet, s.undo);
    usdcc::usd::HydraViewportWindow* window = viewport->hydraWindow();
    window->setGeometry(0, 0, 400, 300);
    settle();
    const double width = std::max(1, window->width());
    const double height = std::max(1, window->height());
    // Below the middle: the default camera looks down at the ground there. No Hydra
    // here, so the point is the ground under the cursor.
    const QPoint at(int(width / 2.0), int(height * 0.75));
    const GfRay ray = window->frustum().ComputePickRay(GfVec2d(2.0 * at.x() / width - 1.0, 1.0 - 2.0 * at.y() / height));
    const GfVec3d ground = usdcc::usd::file_drop::dropPoint(std::nullopt, ray, UsdGeomGetStageUpAxis(s.shot->usdStage()));
    QDragEnterEvent enter(at, Qt::MoveAction, chair.get(), Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &enter);
    CHECK(enter.isAccepted() && enter.dropAction() == Qt::MoveAction, "the viewport takes the row");
    CHECK(window->hudInput().dropNote.startsWith(QString::fromUtf8("Copy \"Chair\" from set.usda \xE2\x86\x92 /World  at (")) &&
              !window->hudInput().dropRefused,
          "%s", qPrintable(window->hudInput().dropNote));
    QDropEvent dropEvent(at, Qt::MoveAction, chair.get(), Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &dropEvent);
    settle();
    CHECK(s.has("/World/Chair/Seat") && closeTo(s.at("/World/Chair"), ground), "a copy at the point under the cursor");
    QDragEnterEvent ownOverViewport(at, Qt::MoveAction, own.get(), Qt::LeftButton, Qt::NoModifier);
    ownOverViewport.ignore();
    QCoreApplication::sendEvent(window, &ownOverViewport);
    CHECK(!ownOverViewport.isAccepted(), "the shot's own rows aren't taken by its viewport");
}
