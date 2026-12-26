// The Outliner on large stages: an edit updates only the rows under the resynced prims
// (UsdPrimTreeModel::resync()), with no model reset, so expansion and selection stay put
// elsewhere and follow renamed and moved prims; and selecting ~100k prims takes well under
// a second (contiguous selection ranges, a path-to-row hash in the model).
// Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/prim_tree_filter.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usd_prim_tree_model.h"

#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primFlags.h>
#include <pxr/usd/usd/references.h>
#include <pxr/usd/usd/stage.h>

#include <QAbstractItemModelTester>
#include <QApplication>
#include <QElapsedTimer>
#include <QItemSelectionModel>
#include <QPersistentModelIndex>
#include <QSortFilterProxyModel>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTreeView>
#include <QUndoStack>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using usdcc::usd::OutlinerViewPanel;
using usdcc::usd::PrimTreeFilterBar;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
using usdcc::usd::UsdPrimTreeModel;
namespace prim_actions = usdcc::usd::prim_actions;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
void settle() {
    QElapsedTimer timer;
    timer.start();
    // Some rounds however slow they are: a refresh queues its next step, and on a busy machine one
    // round alone can take the 60 ms.
    for (int round = 0; round < 10 || timer.elapsed() < 60; ++round) QApplication::processEvents();
}

// QAbstractItemModelTester's complaints, counted.
int g_modelTestFailures = 0;
QtMessageHandler g_previousHandler = nullptr;
void countModelTestFailures(QtMsgType type, const QMessageLogContext& context, const QString& message) {
    if (context.category && std::string(context.category) == "qt.modeltest" && type != QtDebugMsg && type != QtInfoMsg) {
        ++g_modelTestFailures;
        std::fprintf(stderr, "model tester: %s\n", qPrintable(message));
    }
    if (g_previousHandler) g_previousHandler(type, context, message);
}
struct ModelTester {
    QAbstractItemModelTester tester;
    explicit ModelTester(QAbstractItemModel* model) : tester(model, QAbstractItemModelTester::FailureReportingMode::Warning) {
        g_modelTestFailures = 0;
        g_previousHandler = qInstallMessageHandler(countModelTestFailures);
    }
    ~ModelTester() { qInstallMessageHandler(g_previousHandler); }
};

// Every loaded row is the stage's child at that row, with parent(), indexForPath() and the
// row count agreeing; unloaded instances are skipped.
bool matchesStage(UsdPrimTreeModel* model, const QModelIndex& parent, const SdfPath& parentPath, size_t* count, std::string* why) {
    if (model->canFetchMore(parent)) return true;
    const UsdPrim prim = model->stage()->GetPrimAtPath(parentPath);
    std::vector<SdfPath> wanted;
    for (const UsdPrim& child : prim.GetFilteredChildren(UsdTraverseInstanceProxies(UsdPrimAllPrimsPredicate))) wanted.push_back(child.GetPath());
    if (model->rowCount(parent) != static_cast<int>(wanted.size())) {
        *why = parentPath.GetString() + ": " + std::to_string(model->rowCount(parent)) + " rows, the stage has " + std::to_string(wanted.size());
        return false;
    }
    for (int row = 0; row < static_cast<int>(wanted.size()); ++row) {
        const QModelIndex index = model->index(row, 0, parent);
        const SdfPath path = model->pathForIndex(index);
        if (path != wanted[row]) {
            *why = parentPath.GetString() + " row " + std::to_string(row) + " is " + path.GetString() + ", not " + wanted[row].GetString();
            return false;
        }
        if (model->parent(index) != parent || model->indexForPath(path) != index) {
            *why = path.GetString() + ": parent() or indexForPath() disagrees";
            return false;
        }
        ++*count;
        if (!matchesStage(model, index, path, count, why)) return false;
    }
    return true;
}

bool matchesStage(UsdPrimTreeModel* model, std::string* why) {
    size_t count = 0;
    if (!matchesStage(model, QModelIndex(), SdfPath::AbsoluteRootPath(), &count, why)) return false;
    if (count != model->loadedCount()) {
        *why = "the path hash has " + std::to_string(model->loadedCount()) + " prims, the tree " + std::to_string(count);
        return false;
    }
    return true;
}

// /World/G<g> for each group, each with these children, each of those with a Leaf.
UsdStageRefPtr groupsStage(int groups, std::initializer_list<const char*> children) {
    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    const SdfLayerHandle layer = stage->GetRootLayer();
    SdfChangeBlock block;
    SdfPrimSpecHandle world = SdfPrimSpec::New(layer, "World", SdfSpecifierDef, "Xform");
    for (int g = 0; g < groups; ++g) {
        SdfPrimSpecHandle group = SdfPrimSpec::New(world, "G" + std::to_string(g), SdfSpecifierDef, "Xform");
        for (const char* name : children) SdfPrimSpec::New(SdfPrimSpec::New(group, name, SdfSpecifierDef, "Xform"), "Leaf", SdfSpecifierDef, "Xform");
    }
    return stage;
}

// Removes these children of every group, or puts them back (with their Leaf) at the end,
// in one change block, as a delete and its undo do; returns their paths.
std::vector<SdfPath> editGroups(const UsdStageRefPtr& stage, int groups, std::initializer_list<const char*> children, bool add) {
    std::vector<SdfPath> paths;
    const SdfLayerHandle layer = stage->GetRootLayer();
    SdfChangeBlock block;
    for (int g = 0; g < groups; ++g) {
        const SdfPath group("/World/G" + std::to_string(g));
        SdfPrimSpecHandle spec = layer->GetPrimAtPath(group);
        for (const char* name : children) {
            paths.push_back(group.AppendChild(TfToken(name)));
            if (add) {
                SdfPrimSpec::New(SdfPrimSpec::New(spec, name, SdfSpecifierDef, "Xform"), "Leaf", SdfSpecifierDef, "Xform");
            } else {
                spec->RemoveNameChild(layer->GetPrimAtPath(paths.back()));
            }
        }
    }
    return paths;
}

UsdStageRefPtr stageWith(std::initializer_list<const char*> paths) {
    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    for (const char* path : paths) stage->DefinePrim(SdfPath(path), TfToken("Xform"));
    return stage;
}

struct Scene {
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale{*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini"))};
    StageManager manager;
    std::shared_ptr<UndoManager> undo = std::make_shared<UndoManager>();
    StageRefPtr stage;
    Scene() {
        QStandardPaths::setTestModeEnabled(true);
        usdcc::ui::appSettings().setValue(QStringLiteral("Outliner/expandToSelection"), true);
        usdcc::ui::appSettings().remove(QStringLiteral("Outliner/askBeforeMovingAcrossLayers"));
        stage = manager.createStage();
        manager.setCurrentStage(stage);
    }
    ~Scene() { QStandardPaths::setTestModeEnabled(false); }
    UsdStageRefPtr usd() const { return stage->usdStage(); }
    void define(const char* path) { usd()->DefinePrim(SdfPath(path), TfToken("Xform")); }
};

// The panel's tree, and its rows by prim path.
struct Tree {
    QTreeView* view;
    QSortFilterProxyModel* proxy;
    UsdPrimTreeModel* model;
    explicit Tree(OutlinerViewPanel& panel) : view(panel.findChild<QTreeView*>()) {
        proxy = static_cast<QSortFilterProxyModel*>(view->model());
        model = static_cast<UsdPrimTreeModel*>(proxy->sourceModel());
    }
    QModelIndex row(const char* path) const { return proxy->mapFromSource(model->fetchPath(SdfPath(path))); }
    bool expanded(const char* path) const { return row(path).isValid() && view->isExpanded(row(path)); }
    bool selected(const char* path) const { return row(path).isValid() && view->selectionModel()->isSelected(row(path)); }
};
}  // namespace

// The model alone, resynced by hand as a change notice would: rows added, removed, renamed,
// reparented and reordered, with the model tester watching every signal.
USDCC_TEST(prim_tree_model_resync_updates_rows) {
    const UsdStageRefPtr stage = stageWith({"/World", "/World/A", "/World/A/A1", "/World/B", "/World/B/B1", "/World/C", "/Other"});
    UsdPrimTreeModel model;
    model.setStage(stage);
    ModelTester tester(&model);
    int resets = 0;
    QObject::connect(&model, &QAbstractItemModel::modelReset, [&resets]() { ++resets; });
    std::string why;
    CHECK(matchesStage(&model, &why), "built: %s", why.c_str());
    const QPersistentModelIndex b = model.indexForPath(SdfPath("/World/B"));
    const QPersistentModelIndex b1 = model.indexForPath(SdfPath("/World/B/B1"));
    const QPersistentModelIndex other = model.indexForPath(SdfPath("/Other"));

    // Added, also several at once under one parent, and a new subtree.
    stage->DefinePrim(SdfPath("/World/A/A0"), TfToken("Xform"));
    stage->DefinePrim(SdfPath("/World/D/D1"), TfToken("Xform"));
    stage->DefinePrim(SdfPath("/World/E"), TfToken("Xform"));
    model.resync({SdfPath("/World/A/A0"), SdfPath("/World/D"), SdfPath("/World/D/D1"), SdfPath("/World/E")});
    CHECK(matchesStage(&model, &why), "added: %s", why.c_str());
    CHECK(model.indexForPath(SdfPath("/World/D/D1")).isValid(), "the new subtree is loaded all the way down");

    // Removed.
    stage->RemovePrim(SdfPath("/World/C"));
    model.resync({SdfPath("/World/C")});
    CHECK(matchesStage(&model, &why), "removed: %s", why.c_str());
    CHECK(!model.indexForPath(SdfPath("/World/C")).isValid(), "and gone from the path hash");
    CHECK(b.isValid() && model.pathForIndex(b) == SdfPath("/World/B"), "other rows keep their indexes");

    // Renamed: the old path goes, the new one comes, with its children.
    {
        const SdfLayerHandle layer = stage->GetRootLayer();
        SdfPrimSpecHandle spec = layer->GetPrimAtPath(SdfPath("/World/A"));
        spec->SetName("Z");
    }
    model.resync({SdfPath("/World/A"), SdfPath("/World/Z")});
    CHECK(matchesStage(&model, &why), "renamed: %s", why.c_str());
    CHECK(model.indexForPath(SdfPath("/World/Z/A1")).isValid() && !model.indexForPath(SdfPath("/World/A")).isValid(), "under its new name");

    // Reparented.
    {
        const SdfLayerHandle layer = stage->GetRootLayer();
        SdfChangeBlock block;
        SdfPrimSpecHandle spec = layer->GetPrimAtPath(SdfPath("/World/Z"));
        layer->GetPrimAtPath(SdfPath("/Other"))->InsertNameChild(spec);
    }
    model.resync({SdfPath("/World/Z"), SdfPath("/Other/Z")});
    CHECK(matchesStage(&model, &why), "reparented: %s", why.c_str());
    CHECK(other.isValid() && model.rowCount(other) == 1, "the new parent has it");

    // Reordered: the rows move, and their indexes go with them.
    stage->GetPrimAtPath(SdfPath("/World")).SetChildrenReorder({TfToken("E"), TfToken("D"), TfToken("B")});
    model.resync({SdfPath("/World")});
    CHECK(matchesStage(&model, &why), "reordered: %s", why.c_str());
    CHECK(b.isValid() && b.row() == 2 && model.pathForIndex(b) == SdfPath("/World/B"), "a moved row's index follows it (row %d)", b.row());
    CHECK(b1.isValid() && model.pathForIndex(b1) == SdfPath("/World/B/B1"), "and its children's");

    // Deactivated: its children go; activated: they come back.
    stage->GetPrimAtPath(SdfPath("/World/B")).SetActive(false);
    model.resync({SdfPath("/World/B")});
    CHECK(matchesStage(&model, &why), "deactivated: %s", why.c_str());
    CHECK(b.isValid() && !b1.isValid(), "the prim stays, its children go");
    stage->GetPrimAtPath(SdfPath("/World/B")).SetActive(true);
    model.resync({SdfPath("/World/B")});
    CHECK(matchesStage(&model, &why), "activated: %s", why.c_str());

    // Property resyncs change nothing; the root path reads everything again.
    model.resync({SdfPath("/World.foo")});
    stage->DefinePrim(SdfPath("/Late"), TfToken("Xform"));
    model.resync({SdfPath::AbsoluteRootPath()});
    CHECK(matchesStage(&model, &why), "the whole stage: %s", why.c_str());
    CHECK(b.isValid() && other.isValid(), "keeping the rows it still has");

    CHECK(resets == 0, "no model reset (%d)", resets);
    CHECK(g_modelTestFailures == 0, "QAbstractItemModelTester is happy (%d complaints)", g_modelTestFailures);
}

// Instances: their proxies load on expanding, a resync keeps them loaded or not, and a prim
// that becomes (or stops being) an instance gets the children that go with that.
USDCC_TEST(prim_tree_model_resync_instances) {
    const UsdStageRefPtr stage = stageWith({"/Proto", "/Proto/Kid", "/Proto/Kid/Leaf", "/World"});
    for (const char* name : {"/World/I1", "/World/I2"}) {
        UsdPrim prim = stage->DefinePrim(SdfPath(name), TfToken("Xform"));
        prim.GetReferences().AddInternalReference(SdfPath("/Proto"));
        prim.SetInstanceable(true);
    }
    UsdPrimTreeModel model;
    model.setStage(stage);
    // No QAbstractItemModelTester here: it fetches every row, from inside its own
    // rowsInserted handler, which is what this test is about not doing.
    std::string why;
    CHECK(model.canFetchMore(model.indexForPath(SdfPath("/World/I1"))), "an instance's proxies wait");
    CHECK(model.fetchPath(SdfPath("/World/I1/Kid/Leaf")).isValid(), "fetchPath() loads them");
    CHECK(matchesStage(&model, &why), "loaded: %s", why.c_str());

    stage->DefinePrim(SdfPath("/World/After"), TfToken("Xform"));
    model.resync({SdfPath("/World/After")});
    CHECK(model.indexForPath(SdfPath("/World/I1/Kid/Leaf")).isValid(), "a sibling's resync leaves them loaded");

    stage->GetPrimAtPath(SdfPath("/World/I1")).SetInstanceable(false);
    stage->GetPrimAtPath(SdfPath("/World/I2")).SetInstanceable(false);
    model.resync({SdfPath("/World/I1"), SdfPath("/World/I2")});
    CHECK(matchesStage(&model, &why), "no longer instances: %s", why.c_str());
    CHECK(model.indexForPath(SdfPath("/World/I2/Kid/Leaf")).isValid(), "their children are built at once");

    stage->GetPrimAtPath(SdfPath("/World/I2")).SetInstanceable(true);
    model.resync({SdfPath("/World/I2")});
    CHECK(matchesStage(&model, &why), "an instance again: %s", why.c_str());
    CHECK(model.canFetchMore(model.indexForPath(SdfPath("/World/I2"))), "its proxies wait again");
}

// In the Outliner, through real edits and their change notices: expansion and selection stay
// where nothing changed and follow renamed and moved prims, without a model reset.
USDCC_TEST(outliner_resync_keeps_expansion_and_selection) {
    Scene s;
    for (const char* path : {"/World", "/World/A", "/World/A/A1", "/World/A/A1/Deep", "/World/B", "/World/B/B1", "/World/B/B1/Deep",
                             "/World/C", "/Other", "/Other/O1"}) {
        s.define(path);
    }
    OutlinerViewPanel panel(&s.manager, s.stage, s.undo, QStringLiteral("Outliner"));
    panel.resize(300, 500);
    panel.show();
    settle();
    Tree tree(panel);
    int resets = 0;
    QObject::connect(tree.model, &QAbstractItemModel::modelReset, [&resets]() { ++resets; });
    for (const char* path : {"/World", "/World/A", "/World/A/A1", "/World/B", "/World/B/B1"}) tree.view->expand(tree.row(path));
    s.manager.setSelectedPaths(s.stage, {SdfPath("/World/A/A1"), SdfPath("/World/B/B1")});
    settle();
    std::string why;

    // Added.
    s.define("/World/A/New");
    s.define("/World/New");
    settle();
    CHECK(tree.row("/World/A/New").isValid() && tree.row("/World/New").isValid(), "the new rows show");
    CHECK(matchesStage(tree.model, &why), "added: %s", why.c_str());
    CHECK(tree.expanded("/World/A") && tree.expanded("/World/A/A1") && tree.expanded("/World/B/B1"), "what was open stays open");
    CHECK(tree.selected("/World/A/A1") && tree.selected("/World/B/B1"), "and selected");

    // Removed.
    s.usd()->RemovePrim(SdfPath("/World/C"));
    settle();
    CHECK(!tree.row("/World/C").isValid(), "a removed row goes");
    CHECK(matchesStage(tree.model, &why), "removed: %s", why.c_str());
    CHECK(tree.expanded("/World/B/B1") && tree.selected("/World/B/B1"), "the others stay as they were");

    // Renamed: the expanded rows below follow, and the selection.
    CHECK(prim_actions::rename(*s.undo, s.stage, SdfPath("/World/A"), "Z"), "renames");
    settle();
    CHECK(matchesStage(tree.model, &why), "renamed: %s", why.c_str());
    CHECK(tree.expanded("/World/Z") && tree.expanded("/World/Z/A1"), "open under its new name");
    CHECK(tree.selected("/World/Z/A1"), "selected under its new name");
    CHECK(tree.expanded("/World/B/B1") && tree.selected("/World/B/B1"), "a sibling's rows are untouched");

    // Reparented.
    CHECK(prim_actions::movePrims(*s.undo, s.stage, {SdfPath("/World/Z/A1")}, SdfPath("/Other")).isEmpty(), "moves");
    settle();
    CHECK(matchesStage(tree.model, &why), "reparented: %s", why.c_str());
    CHECK(tree.expanded("/Other/A1") && tree.selected("/Other/A1"), "open and selected where it went");
    CHECK(tree.expanded("/Other"), "its new parent opens to show it");

    // Reordered: Move Up puts B first; its row moves, open and selected.
    prim_actions::MoveOptions first;
    first.row = 0;
    CHECK(prim_actions::movePrims(*s.undo, s.stage, {SdfPath("/World/B")}, SdfPath("/World"), first).isEmpty(), "reorders");
    settle();
    CHECK(matchesStage(tree.model, &why), "reordered: %s", why.c_str());
    CHECK(tree.row("/World/B").row() == 0, "first");
    CHECK(tree.expanded("/World/B") && tree.expanded("/World/B/B1") && tree.selected("/World/B/B1"), "still open and selected");

    // Undone, all of it.
    QUndoStack* stack = s.undo->stack(s.stage);
    while (stack->canUndo()) {
        stack->undo();
        settle();
    }
    CHECK(matchesStage(tree.model, &why), "undone: %s", why.c_str());
    CHECK(tree.expanded("/World/A") && tree.expanded("/World/A/A1"), "the moved and renamed rows are open where they were");
    CHECK(tree.selected("/World/A/A1") && tree.selected("/World/B/B1"), "and selected");
    CHECK(resets == 0, "no model reset (%d)", resets);
}

// Selecting about 100k prims, from the stage and in the tree, takes well under a second.
USDCC_TEST(outliner_selects_100k_prims_fast) {
    Scene s;
    constexpr int kGroups = 100;
    constexpr int kPerGroup = 1000;
    std::vector<SdfPath> all;
    {
        const SdfLayerHandle layer = s.usd()->GetRootLayer();
        SdfChangeBlock block;
        SdfPrimSpecHandle world = SdfPrimSpec::New(layer, "World", SdfSpecifierDef, "Xform");
        for (int g = 0; g < kGroups; ++g) {
            SdfPrimSpecHandle group = SdfPrimSpec::New(world, "G" + std::to_string(g), SdfSpecifierDef, "Xform");
            all.push_back(group->GetPath());
            for (int p = 0; p < kPerGroup; ++p) all.push_back(SdfPrimSpec::New(group, "P" + std::to_string(p), SdfSpecifierDef, "Cube")->GetPath());
        }
    }
    OutlinerViewPanel panel(&s.manager, s.stage, s.undo, QStringLiteral("Outliner"));
    panel.resize(300, 600);
    panel.show();
    settle();
    Tree tree(panel);
    CHECK(tree.model->loadedCount() == all.size() + 1, "%zu prims in the tree", tree.model->loadedCount());

    QElapsedTimer timer;
    timer.start();
    s.manager.setSelectedPaths(s.stage, all);
    const qint64 fromStage = timer.elapsed();
    std::printf("  selecting %zu prims from the stage: %lld ms\n", all.size(), static_cast<long long>(fromStage));
    QItemSelectionModel* selection = tree.view->selectionModel();
    CHECK(selection->selectedRows().size() == static_cast<qsizetype>(all.size()), "all of them selected (%lld)",
          static_cast<long long>(selection->selectedRows().size()));
    CHECK(selection->selection().size() <= kGroups + 1, "in a range per parent (%lld)", static_cast<long long>(selection->selection().size()));
    CHECK(tree.expanded("/World/G0") && tree.expanded("/World/G99"), "expanded down to them");
    CHECK(fromStage < 1000, "in well under a second (%lld ms)", static_cast<long long>(fromStage));
    settle();

    // An edit with all of that selected touches only its own rows.
    timer.restart();
    s.define("/World/G5/Extra");
    settle();
    const qint64 edit = timer.elapsed();
    std::printf("  an edit with them selected: %lld ms (with the 60 ms wait)\n", static_cast<long long>(edit));
    CHECK(tree.row("/World/G5/Extra").isValid() && selection->selectedRows().size() == static_cast<qsizetype>(all.size()), "the selection holds");
    CHECK(edit < 1000, "quickly (%lld ms)", static_cast<long long>(edit));

    // Clearing it, then Select All in the tree: what goes to the stage.
    // The fastest of three, as a busy machine can hold up any one of them.
    qint64 inTree = 1000;
    for (int attempt = 0; attempt < 3 && inTree >= 1000; ++attempt) {
        s.manager.setSelectedPaths(s.stage, {});
        CHECK(selection->selectedRows().isEmpty(), "cleared");
        timer.restart();
        tree.view->selectAll();
        const qint64 took = timer.elapsed();
        inTree = attempt == 0 ? took : std::min(inTree, took);
    }
    std::printf("  Select All in the tree: %lld ms\n", static_cast<long long>(inTree));
    CHECK(s.manager.selectedPaths(s.stage).size() == all.size() + 2, "the stage has every row (%zu)", s.manager.selectedPaths(s.stage).size());
    CHECK(inTree < 1000, "in well under a second (%lld ms)", static_cast<long long>(inTree));
}

// #211: a resync that changes rows under many parents (a large delete, its undo) sends a few
// row signals and then one layout change, rather than a removal per parent; rows that stay
// keep their indexes and removed rows' indexes become invalid. A small edit still sends row
// signals.
USDCC_TEST(prim_tree_model_large_resync_is_one_layout_change) {
    constexpr int kGroups = 200;
    const UsdStageRefPtr stage = groupsStage(kGroups, {"Keep", "Gone0", "Gone1"});
    UsdPrimTreeModel model;
    model.setStage(stage);
    ModelTester tester(&model);
    int removes = 0;
    int inserts = 0;
    int layouts = 0;
    QObject::connect(&model, &QAbstractItemModel::rowsRemoved, [&removes]() { ++removes; });
    QObject::connect(&model, &QAbstractItemModel::rowsInserted, [&inserts]() { ++inserts; });
    QObject::connect(&model, &QAbstractItemModel::layoutChanged, [&layouts]() { ++layouts; });
    const QPersistentModelIndex world = model.indexForPath(SdfPath("/World"));
    const QPersistentModelIndex keep = model.indexForPath(SdfPath("/World/G7/Keep"));
    const QPersistentModelIndex keepLeaf = model.indexForPath(SdfPath("/World/G7/Keep/Leaf"));
    const QPersistentModelIndex gone = model.indexForPath(SdfPath("/World/G7/Gone1"));
    const QPersistentModelIndex goneLeaf = model.indexForPath(SdfPath("/World/G7/Gone1/Leaf"));
    std::string why;

    model.resync(editGroups(stage, kGroups, {"Gone0", "Gone1"}, false));
    CHECK(matchesStage(&model, &why), "deleted: %s", why.c_str());
    CHECK(layouts == 1 && removes < 20, "a few removals, then one layout change (%d removals, %d layout changes)", removes, layouts);
    CHECK(keep.isValid() && model.pathForIndex(keep) == SdfPath("/World/G7/Keep") && keep.row() == 0, "a row that stays keeps its index");
    CHECK(keepLeaf.isValid() && model.pathForIndex(keepLeaf) == SdfPath("/World/G7/Keep/Leaf"), "and its children theirs");
    CHECK(!gone.isValid() && !goneLeaf.isValid(), "a removed row's index, and its children's, are invalid");
    CHECK(world.isValid() && model.rowCount(world) == kGroups, "the parents stay");

    // Put back, as its undo does.
    model.resync(editGroups(stage, kGroups, {"Gone0", "Gone1"}, true));
    CHECK(matchesStage(&model, &why), "put back: %s", why.c_str());
    CHECK(layouts == 2 && inserts < 20, "a few inserts, then one layout change (%d inserts, %d layout changes)", inserts, layouts);
    CHECK(keep.isValid() && model.pathForIndex(keep) == SdfPath("/World/G7/Keep"), "the row that stayed still has its index");

    // A small edit: row signals, as before.
    const int removesBefore = removes;
    stage->RemovePrim(SdfPath("/World/G3/Gone0"));
    model.resync({SdfPath("/World/G3/Gone0")});
    CHECK(matchesStage(&model, &why), "a small delete: %s", why.c_str());
    CHECK(removes == removesBefore + 1 && layouts == 2, "one removal, no layout change");
    CHECK(g_modelTestFailures == 0, "QAbstractItemModelTester is happy (%d complaints)", g_modelTestFailures);
}

// #211 in the Outliner: deleting prims under many parents, its undo and its redo keep the rows,
// what's open, the selection and an active filter right.
USDCC_TEST(outliner_large_delete_keeps_rows_expansion_selection_and_filter) {
    Scene s;
    constexpr int kGroups = 150;
    {
        const SdfLayerHandle layer = s.usd()->GetRootLayer();
        SdfChangeBlock block;
        SdfPrimSpecHandle world = SdfPrimSpec::New(layer, "World", SdfSpecifierDef, "Xform");
        for (int g = 0; g < kGroups; ++g) {
            SdfPrimSpecHandle group = SdfPrimSpec::New(world, "G" + std::to_string(g), SdfSpecifierDef, "Xform");
            for (const char* name : {"Keep", "Gone0", "Gone1", "Gone2"}) {
                SdfPrimSpec::New(SdfPrimSpec::New(group, name, SdfSpecifierDef, "Xform"), "Leaf", SdfSpecifierDef, "Xform");
            }
        }
    }
    OutlinerViewPanel panel(&s.manager, s.stage, s.undo, QStringLiteral("Outliner"));
    panel.resize(300, 600);
    panel.show();
    settle();
    Tree tree(panel);
    tree.view->expandAll();
    s.manager.setSelectedPaths(s.stage, {SdfPath("/World/G1/Keep"), SdfPath("/World/G9/Keep/Leaf")});
    settle();
    int layouts = 0;
    QObject::connect(tree.model, &QAbstractItemModel::layoutChanged, [&layouts]() { ++layouts; });
    std::vector<SdfPath> doomed;
    for (int g = 0; g < kGroups; ++g) {
        for (const char* name : {"Gone0", "Gone1", "Gone2"}) doomed.emplace_back("/World/G" + std::to_string(g) + "/" + name);
    }
    // What stays as it was: every group and Keep open, the two selected, their ancestors tinted.
    const auto unchanged = [&](const char* when) {
        std::string why;
        CHECK(matchesStage(tree.model, &why), "%s: %s", when, why.c_str());
        bool open = tree.expanded("/World");
        for (int g = 0; g < kGroups; ++g) {
            const std::string group = "/World/G" + std::to_string(g);
            open = open && tree.expanded(group.c_str()) && tree.expanded((group + "/Keep").c_str());
        }
        CHECK(open, "%s: every group and Keep stays open", when);
        CHECK(tree.selected("/World/G1/Keep") && tree.selected("/World/G9/Keep/Leaf"), "%s: the selection stays", when);
        CHECK(tree.view->selectionModel()->selectedRows().size() == 2, "%s: and nothing else is selected (%lld)", when,
              static_cast<long long>(tree.view->selectionModel()->selectedRows().size()));
        CHECK(tree.model->isSelectionAncestor(SdfPath("/World/G9/Keep")) && tree.model->isSelectionAncestor(SdfPath("/World/G1")) &&
                  !tree.model->isSelectionAncestor(SdfPath("/World/G2")),
              "%s: the selection's ancestors are tinted, no others", when);
    };

    CHECK(prim_actions::deletePrims(*s.undo, s.stage, doomed).isEmpty(), "deletes");
    settle();
    unchanged("deleted");
    CHECK(layouts == 1, "in one layout change (%d)", layouts);
    CHECK(!tree.row("/World/G5/Gone1").isValid() && tree.proxy->rowCount(tree.row("/World/G5")) == 1, "the deleted rows are gone");

    QUndoStack* stack = s.undo->stack(s.stage);
    stack->undo();
    settle();
    unchanged("undone");
    CHECK(tree.row("/World/G5/Gone1/Leaf").isValid() && tree.proxy->rowCount(tree.row("/World/G5")) == 4, "the rows are back");
    stack->redo();
    settle();
    unchanged("redone");
    CHECK(!tree.row("/World/G5/Gone1").isValid(), "and gone again");

    // While the filter shows only the Leaf prims, and the parents they need.
    auto* bar = panel.findChild<PrimTreeFilterBar*>();
    CHECK(bar != nullptr, "the Outliner has a filter bar");
    if (!bar) return;
    bar->setNameFilter(QStringLiteral("Leaf"));
    settle();
    stack->undo();
    settle();
    CHECK(tree.proxy->rowCount(tree.row("/World/G5")) == 4 && tree.row("/World/G5/Gone1/Leaf").isValid(), "undone while filtering: the rows are back");
    CHECK(tree.expanded("/World/G5/Gone1"), "and open, as everything is while filtering");
    stack->redo();
    settle();
    CHECK(tree.proxy->rowCount(tree.row("/World/G5")) == 1 && tree.row("/World/G5/Keep/Leaf").isValid(), "redone while filtering: only Keep is left");
    bar->clear();
    settle();
    unchanged("the filter cleared");

    // A large selection in a closed tree opens its ancestors, all of them.
    tree.view->collapseAll();
    std::vector<SdfPath> leaves;
    for (int g = 0; g < kGroups; ++g) leaves.emplace_back("/World/G" + std::to_string(g) + "/Keep/Leaf");
    s.manager.setSelectedPaths(s.stage, leaves);
    settle();
    bool open = true;
    for (int g = 0; g < kGroups; ++g) open = open && tree.expanded(("/World/G" + std::to_string(g) + "/Keep").c_str());
    CHECK(open && tree.expanded("/World"), "every ancestor of the selection is open");
    CHECK(tree.view->selectionModel()->selectedRows().size() == kGroups, "and every one selected");
}

// #214: a selection change repaints the rows whose tint changes with one dataChanged per
// parent, covering each of them, and the tint is right afterwards.
USDCC_TEST(prim_tree_model_selection_tint_one_signal_per_parent) {
    constexpr int kGroups = 50;
    const UsdStageRefPtr stage = groupsStage(kGroups, {"A", "B", "C"});
    UsdPrimTreeModel model;
    model.setStage(stage);
    ModelTester tester(&model);
    std::vector<std::pair<QModelIndex, QModelIndex>> spans;
    QObject::connect(&model, &QAbstractItemModel::dataChanged,
                     [&spans](const QModelIndex& from, const QModelIndex& to) { spans.emplace_back(from, to); });
    const auto covered = [&](const char* path) {
        const QModelIndex index = model.indexForPath(SdfPath(path));
        return std::any_of(spans.begin(), spans.end(), [&](const auto& span) {
            return span.first.parent() == index.parent() && span.first.row() <= index.row() && index.row() <= span.second.row();
        });
    };
    const auto tinted = [&](const char* path) { return model.data(model.indexForPath(SdfPath(path)), Qt::BackgroundRole).isValid(); };

    std::vector<SdfPath> leaves;
    for (int g = 0; g < kGroups; ++g) {
        for (const char* name : {"A", "B", "C"}) leaves.emplace_back("/World/G" + std::to_string(g) + "/" + name + "/Leaf");
    }
    model.setSelectedPaths(leaves);
    // World (under the root), the groups (under World), each group's three (under it).
    CHECK(spans.size() == 2 + kGroups, "one signal per parent (%zu)", spans.size());
    CHECK(covered("/World") && covered("/World/G0") && covered("/World/G49") && covered("/World/G7/A") && covered("/World/G7/C"),
          "covering every row whose tint changed");
    CHECK(tinted("/World") && tinted("/World/G7") && tinted("/World/G7/B") && !tinted("/World/G7/B/Leaf"), "the ancestors are tinted, not the selected");

    spans.clear();
    model.setSelectedPaths({SdfPath("/World/G7/B/Leaf")});
    CHECK(spans.size() == 1 + kGroups, "dropping most: a signal per parent that lost some (%zu)", spans.size());
    CHECK(covered("/World/G8") && covered("/World/G7/A") && !covered("/World"), "for the rows that changed");
    CHECK(tinted("/World/G7/B") && !tinted("/World/G7/A") && !tinted("/World/G8"), "the tint follows");

    spans.clear();
    model.setSelectedPaths({});
    CHECK(spans.size() == 3 && !tinted("/World") && !tinted("/World/G7/B"), "clearing: three rows, three parents (%zu)", spans.size());
    CHECK(g_modelTestFailures == 0, "QAbstractItemModelTester is happy (%d complaints)", g_modelTestFailures);
}
