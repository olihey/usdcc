// The Material Editor panel, with real mouse events (docs/done/MATERIAL_EDITOR.md §5), and the
// Debug > Shader Nodes browser.
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/usd/attributes_view_panel.h"
#include "usdcc/usd/material_editor_view_panel.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/properties/property_row.h"
#include "usdcc/usd/property_sheet.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/orbit_camera.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/shading_preview.h"
#include "usdcc/usd/shading_preview_widget.h"
#include "usdcc/usd/shader_node_catalog.h"
#include "usdcc/usd/shader_node_graphics.h"
#include "usdcc/usd/shader_node_palette.h"
#include "usdcc/usd/shader_nodes_dialog.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usd_shade_graph_model.h"
#include "usdcc/usd/window_preview.h"

#include <QtNodes/BasicGraphicsScene>
#include <QtNodes/GraphicsView>
#include <QtNodes/NodeStyle>
#include <QtNodes/internal/NodeGraphicsObject.hpp>

#include <DockAreaWidget.h>
#include <DockManager.h>
#include <DockWidget.h>

#include <pxr/base/gf/math.h>
#include <pxr/base/gf/range3d.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdUI/nodeGraphNodeAPI.h>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPlainTextEdit>
#include <QSlider>
#include <QSplitter>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUndoStack>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using usdcc::usd::MaterialEditorViewPanel;
using usdcc::usd::ShadeGraphRow;
using usdcc::usd::ShaderNodeGeometry;
using usdcc::usd::ShaderNodesDialog;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
using usdcc::usd::UsdShadeGraphModel;

PXR_NAMESPACE_USING_DIRECTIVE

namespace {
void settle() {
    // A few passes however long one takes: what a pass posts (a QTimer::singleShot(0),
    // as levelLost's re-pick) runs in the next one. On Linux's offscreen platform a
    // single pass, painting the graph, can take the whole 80 ms.
    QElapsedTimer timer;
    timer.start();
    for (int passes = 0; passes < 3 || timer.elapsed() < 80; ++passes) QApplication::processEvents();
}

// Settles until `done`, for what a timer runs later than settle() waits: on Linux's
// offscreen platform one pass can outlast a short timer's interval.
template <typename Done>
bool settleUntil(Done done, int timeoutMs = 3000) {
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        if (timer.elapsed() > timeoutMs) return false;
        settle();
    }
    return true;
}

const SdfPath kWood("/World/Looks/Wood");
const SdfPath kMaps("/World/Looks/Wood/Maps");
const SdfPath kSteel("/World/Looks/Steel");
const SdfPath kSurface("/World/Looks/Wood/Surface");
const SdfPath kNormal("/World/Looks/Wood/Normal");

// A panel in a window, over test_data/materials.usda.
struct Fixture {
    TestSettings settings;
    QTemporaryDir temp;
    StageManager stages;
    StageRefPtr stage;
    std::shared_ptr<UndoManager> undo = std::make_shared<UndoManager>();
    QMainWindow window;
    ads::CDockManager* docks;
    MaterialEditorViewPanel* panel;
    ads::CDockAreaWidget* area;

    Fixture() {
        // A copy: these edit it, and USD keeps a layer for whoever opens it next.
        const QString copy = temp.filePath("materials.usda");
        QFile::copy(QStringLiteral(USDCC_TEST_DATA_DIR "/materials.usda"), copy);
        stage = stages.openStage(copy.toStdString());
        docks = new ads::CDockManager(&window);
        panel = new MaterialEditorViewPanel(&stages, stage, undo, "Material Editor");
        panel->setObjectName("materialEditor");
        area = docks->addDockWidget(ads::CenterDockWidgetArea, panel);
        window.resize(1100, 800);
        window.show();
        settle();
    }

    QtNodes::NodeGraphicsObject* item(const SdfPath& path) const {
        const auto ids = panel->model()->nodesFor(path);
        return ids.empty() ? nullptr : panel->scene()->nodeGraphicsObject(ids.front());
    }
};

// A press, moves and a release through the view, as a mouse does it.
void drag(QtNodes::GraphicsView* view, QPointF from, QPointF to) {
    QWidget* viewport = view->viewport();
    const QPoint start = view->mapFromScene(from);
    const QPoint end = view->mapFromScene(to);
    QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, start);
    for (int step = 1; step <= 5; ++step) {
        const QPoint at = start + (end - start) * step / 5;
        QMouseEvent move(QEvent::MouseMove, QPointF(at), QPointF(viewport->mapToGlobal(at)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(viewport, &move);
        QApplication::processEvents();
    }
    QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, end);
    QApplication::processEvents();
}

// Its middle: not a dot, which are on its sides.
QPointF grabPoint(QtNodes::NodeGraphicsObject* node) { return node->sceneBoundingRect().center(); }

// Most of a node is its body's color: the rest is its caption and port names.
bool drawnInTheme(QtNodes::GraphicsView* view, QtNodes::NodeGraphicsObject* node) {
    view->centerOn(node);
    const QImage shot = view->grab().toImage();
    const QRect inside = view->mapFromScene(node->sceneBoundingRect().adjusted(12, 4, -12, -4)).boundingRect();
    int bodyPixels = 0, allPixels = 0;
    for (int y = inside.top(); y <= inside.bottom(); ++y) {
        for (int x = inside.left(); x <= inside.right(); ++x) {
            if (x < 0 || y < 0 || x >= shot.width() || y >= shot.height()) continue;
            const int red = shot.pixelColor(x, y).red();
            ++allPixels;
            if (red > 30 && red < 80) ++bodyPixels;
        }
    }
    return allPixels > 0 && bodyPixels * 2 > allPixels;
}
}  // namespace

USDCC_TEST(material_editor_shows_a_material) {
    Fixture f;
    CHECK(f.panel->shownLevel() == kWood, "it opens on the stage's first Material: %s", f.panel->shownLevel().GetText());
    CHECK(f.panel->breadcrumb() == QStringList{"Wood"}, "and says so: %s", qPrintable(f.panel->breadcrumb().join(",")));
    CHECK(!f.panel->isEmpty(), "it isn't empty");
    CHECK(f.panel->model()->allNodeIds().size() == 5, "Surface, Maps, Normal, and the Material's two: %d", int(f.panel->model()->allNodeIds().size()));
    auto* surface = f.item(kSurface);
    CHECK(surface != nullptr, "drawn");
    if (!surface) return;
    CHECK(f.panel->model()->allConnectionIds(surface->nodeId()).size() == 4, "with its four lines: %d",
          int(f.panel->model()->allConnectionIds(surface->nodeId()).size()));
    CHECK(f.panel->view()->actions().isEmpty(), "none of QtNodes' Undo, Delete or Paste are left: %d", int(f.panel->view()->actions().size()));

    // In the theme, at a size to read.
    const QtNodes::NodeStyle style(QJsonDocument::fromVariant(f.panel->model()->nodeData(surface->nodeId(), QtNodes::NodeRole::Style)).object());
    CHECK(style.Opacity == 1.0f, "a node reads the style: %g", style.Opacity);
    CHECK(drawnInTheme(f.panel->view(), surface), "its body is drawn in the theme");
    CHECK(f.panel->view()->transform().m11() >= 0.6, "at a size to read: %g", f.panel->view()->transform().m11());
}

USDCC_TEST(material_editor_stays_readable_when_short) {
    Fixture f;
    f.window.resize(900, 160);
    settle();
    f.panel->view()->hide();  // being shown is when QtNodes' view fits it itself
    f.panel->view()->show();
    settle();
    CHECK(f.panel->view()->transform().m11() >= 0.6, "in a short panel: %g", f.panel->view()->transform().m11());
}

USDCC_TEST(material_editor_drag_is_one_undo_step) {
    Fixture f;
    auto* node = f.item(kNormal);
    CHECK(node != nullptr, "it's drawn");
    if (!node) return;
    f.panel->view()->centerOn(node);
    const QPointF before = node->pos();
    QUndoStack* history = f.undo->stack(f.stage);
    const int stepsBefore = history->count();
    const UsdPrim prim = f.stage->usdStage()->GetPrimAtPath(kNormal);
    CHECK(!prim.HasAPI<UsdUINodeGraphNodeAPI>(), "nothing authored by drawing it");
    CHECK(!f.stage->usdStage()->GetRootLayer()->IsDirty(), "the layer isn't dirty from drawing it");

    const QPointF from = grabPoint(node);
    drag(f.panel->view(), from, from + QPointF(60, 40));
    node = f.item(kNormal);
    const QPointF moved = node->pos();
    CHECK(moved != before, "dragging moves it");

    GfVec2f pos{};
    CHECK(prim.HasAPI<UsdUINodeGraphNodeAPI>(), "the API is applied");
    CHECK(UsdUINodeGraphNodeAPI(prim).GetPosAttr().Get(&pos), "with a position");
    // USD counts in nodes, not pixels.
    CHECK(qAbs(pos[0] * usdcc::usd::kShadeNodePixels - moved.x()) < 0.01 && qAbs(pos[1] * usdcc::usd::kShadeNodePixels - moved.y()) < 0.01, "where it's been dragged to: %g %g", pos[0], pos[1]);
    CHECK(history->count() == stepsBefore + 1, "one undo step, for all its moves: %d", history->count() - stepsBefore);

    history->undo();
    settle();
    node = f.item(kNormal);
    CHECK(node->pos() == before, "undoing moves it back");
    CHECK(!UsdPrim(prim).HasAPI<UsdUINodeGraphNodeAPI>(), "and takes the API away");
    history->redo();
    settle();
    node = f.item(kNormal);
    CHECK(qAbs(node->pos().x() - moved.x()) < 0.01 && qAbs(node->pos().y() - moved.y()) < 0.01, "redoing moves it again");

    // Another edit of the same attribute, from anywhere, moves it too.
    UsdUINodeGraphNodeAPI(prim).GetPosAttr().Set(GfVec2f(2, 1));
    settle();
    CHECK(f.item(kNormal)->pos() == QPointF(2 * usdcc::usd::kShadeNodePixels, usdcc::usd::kShadeNodePixels), "the stage is the only data");
    CHECK(history->count() == stepsBefore + 1, "a change from elsewhere isn't a step of ours: %d", history->count() - stepsBefore);

    // A click isn't an edit.
    node = f.item(kNormal);
    f.panel->view()->centerOn(node);
    const int steps = history->count();
    QTest::mouseClick(f.panel->view()->viewport(), Qt::LeftButton, Qt::NoModifier, f.panel->view()->mapFromScene(grabPoint(node)));
    QApplication::processEvents();
    CHECK(history->count() == steps, "a click adds nothing");
}

USDCC_TEST(material_editor_selection_both_ways) {
    Fixture f;
    // From the graph: clicking a node selects its prim.
    auto* node = f.item(kNormal);
    f.panel->view()->centerOn(node);
    QTest::mouseClick(f.panel->view()->viewport(), Qt::LeftButton, Qt::NoModifier, f.panel->view()->mapFromScene(grabPoint(node)));
    QApplication::processEvents();
    auto selected = f.stages.selectedPaths(f.stage);
    CHECK(selected.size() == 1 && selected[0] == kNormal, "clicking a node selects its prim");
    CHECK(f.panel->shownLevel() == kWood, "and stays where it is");

    // From the stage: a prim in another Material shows that Material, with its node selected.
    f.stages.setSelectedPaths(f.stage, {SdfPath("/World/Looks/Steel/Multiply")});
    settle();
    CHECK(f.panel->shownLevel() == kSteel, "a shader elsewhere goes to its Material: %s", f.panel->shownLevel().GetText());
    auto* multiply = f.item(SdfPath("/World/Looks/Steel/Multiply"));
    CHECK(multiply && multiply->isSelected(), "with its node selected");
    CHECK(f.stages.selectedPaths(f.stage).size() == 1, "and the selection unchanged by that");

    // A prim with one bound.
    f.stages.setSelectedPaths(f.stage, {SdfPath("/World/WoodBall")});
    settle();
    CHECK(f.panel->shownLevel() == kWood, "a bound prim shows its Material");
    CHECK(f.stages.selectedPaths(f.stage).size() == 1 && f.stages.selectedPaths(f.stage)[0] == SdfPath("/World/WoodBall"), "and keeps the selection");

    // Inside a NodeGraph.
    f.stages.setSelectedPaths(f.stage, {SdfPath("/World/Looks/Wood/Maps/Tex")});
    settle();
    CHECK(f.panel->shownLevel() == kMaps, "a shader in a NodeGraph enters it");
    CHECK(f.panel->breadcrumb() == (QStringList{"Wood", "Maps"}), "the breadcrumb says so");

    // What isn't a material leaves it be.
    f.stages.setSelectedPaths(f.stage, {SdfPath("/World")});
    settle();
    CHECK(f.panel->shownLevel() == kMaps, "something else doesn't move it");

    // A pin.
    f.panel->setPinned(true);
    f.stages.setSelectedPaths(f.stage, {kSteel});
    settle();
    CHECK(f.panel->shownLevel() == kMaps, "pinned, it stays");
    f.panel->setPinned(false);
    f.stages.setSelectedPaths(f.stage, {kSteel});
    settle();
    CHECK(f.panel->shownLevel() == kSteel, "unpinned, it follows");
}

USDCC_TEST(material_editor_shift_adds_ctrl_removes) {
    Fixture f;
    const auto click = [&f](const SdfPath& path, Qt::KeyboardModifiers modifiers) {
        auto* node = f.item(path);
        f.panel->view()->centerOn(node);
        QTest::mouseClick(f.panel->view()->viewport(), Qt::LeftButton, modifiers, f.panel->view()->mapFromScene(grabPoint(node)));
        QApplication::processEvents();
    };
    const auto selected = [&f]() {
        std::vector<SdfPath> paths = f.stages.selectedPaths(f.stage);
        std::sort(paths.begin(), paths.end());
        return paths;
    };
    std::vector<SdfPath> both{kNormal, kSurface};
    std::sort(both.begin(), both.end());

    click(kNormal, Qt::NoModifier);
    click(kSurface, Qt::ShiftModifier);
    CHECK(selected() == both, "Shift adds a node: %zu selected", selected().size());
    click(kSurface, Qt::ShiftModifier);
    CHECK(selected() == both, "and again keeps them both");
    click(kNormal, Qt::ControlModifier);
    CHECK(selected() == std::vector<SdfPath>{kSurface}, "Ctrl takes a selected one out");
    click(kNormal, Qt::ControlModifier);
    CHECK(selected() == std::vector<SdfPath>{kSurface}, "and doesn't put an unselected one in");
    click(kNormal, Qt::NoModifier);
    CHECK(selected() == std::vector<SdfPath>{kNormal}, "a plain click still selects just the one");
}

USDCC_TEST(material_editor_enters_and_leaves_a_nodegraph) {
    Fixture f;
    auto* maps = f.item(kMaps);
    CHECK(maps != nullptr, "the NodeGraph is a node");
    if (!maps) return;
    f.panel->view()->centerOn(maps);
    QTest::mouseDClick(f.panel->view()->viewport(), Qt::LeftButton, Qt::NoModifier, f.panel->view()->mapFromScene(grabPoint(maps)));
    settle();
    CHECK(f.panel->shownLevel() == kMaps, "double-clicking enters it: %s", f.panel->shownLevel().GetText());
    CHECK(f.panel->breadcrumb() == (QStringList{"Wood", "Maps"}), "the breadcrumb goes on");
    CHECK(f.item(SdfPath("/World/Looks/Wood/Maps/Tex")) != nullptr, "its shaders show");
    CHECK(f.panel->model()->nodesFor(kMaps).size() == 2, "and its interface, twice");

    QToolButton* up = nullptr;
    for (QToolButton* button : f.panel->findChildren<QToolButton*>("materialEditorCrumb")) {
        if (button->isVisible() && button->text() == "Wood") up = button;
    }
    CHECK(up != nullptr, "there's a way back");
    if (!up) return;
    up->click();
    settle();
    CHECK(f.panel->shownLevel() == kWood, "the breadcrumb goes back up");
    CHECK(f.item(kSurface) != nullptr, "to its nodes");

    // A Shader isn't entered.
    auto* surface = f.item(kSurface);
    f.panel->view()->centerOn(surface);
    QTest::mouseDClick(f.panel->view()->viewport(), Qt::LeftButton, Qt::NoModifier, f.panel->view()->mapFromScene(grabPoint(surface)));
    settle();
    CHECK(f.panel->shownLevel() == kWood, "double-clicking a shader doesn't");
}

USDCC_TEST(material_editor_opens_a_page) {
    Fixture f;
    f.panel->showLevel(kSteel);
    settle();
    const SdfPath path("/World/Looks/Steel/Surface");
    auto* node = f.item(path);
    CHECK(node != nullptr, "standard_surface is drawn");
    if (!node) return;
    const auto* shade = f.panel->model()->shadeNode(node->nodeId());
    int pageRow = -1;
    bool wasOpen = true;
    for (std::size_t r = 0; r < shade->rows.size() && pageRow < 0; ++r) {
        if (shade->rows[r].kind == ShadeGraphRow::Kind::Page && !shade->rows[r].open) {
            pageRow = static_cast<int>(r);
            wasOpen = shade->rows[r].open;
        }
    }
    CHECK(pageRow >= 0 && !wasOpen, "with a closed page");
    if (pageRow < 0) return;
    const std::string page = shade->rows[static_cast<std::size_t>(pageRow)].page;
    const std::size_t inputsBefore = shade->in.size();
    const QPointF before = node->pos();

    const auto& geometry = static_cast<const ShaderNodeGeometry&>(f.panel->scene()->nodeGeometry());
    const QPointF rowInScene = node->mapToScene(geometry.rowRect(node->nodeId(), pageRow).center());
    f.panel->view()->centerOn(rowInScene);
    const int steps = f.undo->stack(f.stage)->count();
    QTest::mouseClick(f.panel->view()->viewport(), Qt::LeftButton, Qt::NoModifier, f.panel->view()->mapFromScene(rowInScene));
    settle();

    node = f.item(path);
    shade = f.panel->model()->shadeNode(node->nodeId());
    CHECK(shade->in.size() > inputsBefore, "clicking a page lists its inputs: %d, was %d", int(shade->in.size()), int(inputsBefore));
    CHECK(node->pos() == before, "without moving the node");
    CHECK(f.undo->stack(f.stage)->count() == steps, "or being an edit");
    CHECK(f.panel->model()->pageStates().count(usdcc::usd::pageKey(path, page)) == 1, "and it's remembered");
}

USDCC_TEST(material_editor_refreshes_live) {
    Fixture f;
    const UsdPrim normal = f.stage->usdStage()->GetPrimAtPath(kNormal);
    const UsdPrim surface = f.stage->usdStage()->GetPrimAtPath(kSurface);
    const auto surfaceLines = [&f]() { return f.panel->model()->allConnectionIds(f.item(kSurface)->nodeId()).size(); };
    const std::size_t lines = surfaceLines();

    // A connection, from anywhere.
    surface.GetAttribute(TfToken("inputs:normal")).ClearConnections();
    settle();
    CHECK(surfaceLines() == lines - 1, "a removed connection goes: %d", int(surfaceLines()));
    f.undo->stack(f.stage);

    // A value isn't anything to redraw for, and leaves the items be.
    auto* before = f.item(kSurface);
    surface.GetAttribute(TfToken("inputs:roughness")).Set(0.1f);
    settle();
    CHECK(f.item(kSurface) == before, "a new value doesn't rebuild the scene");

    // A new prim.
    f.stage->usdStage()->DefinePrim(SdfPath("/World/Looks/Wood/Extra"), TfToken("Shader"));
    settle();
    CHECK(f.item(SdfPath("/World/Looks/Wood/Extra")) != nullptr, "a new shader shows");
    f.stage->usdStage()->RemovePrim(SdfPath("/World/Looks/Wood/Extra"));
    settle();
    CHECK(f.item(SdfPath("/World/Looks/Wood/Extra")) == nullptr, "and goes");

    // The Material itself going: it finds another.
    f.stage->usdStage()->RemovePrim(kWood);
    settle();
    CHECK(f.panel->shownLevel() == kSteel, "when its Material goes, it picks another: %s", f.panel->shownLevel().GetText());
    f.stage->usdStage()->RemovePrim(kSteel);
    settle();
    CHECK(f.panel->isEmpty(), "and says when there's none");
}

// Issue #529 of QtNodes: a view in a tab or a floating dock came back black.
USDCC_TEST(material_editor_draws_after_tabbing_and_floating) {
    Fixture f;
    auto* other = new ads::CDockWidget(f.docks, "Other");
    other->setObjectName("other");
    other->setWidget(new QWidget);
    f.docks->addDockWidgetTabToArea(other, f.area);
    settle();
    other->raise();
    settle();
    CHECK(!f.panel->view()->isVisible(), "another tab is in front");
    f.panel->raise();
    settle();
    auto* node = f.item(kSurface);
    CHECK(f.panel->view()->isVisible() && drawnInTheme(f.panel->view(), node), "it draws when its tab comes back");

#ifndef Q_OS_WIN
    // Qt's offscreen backing store (6.11) reads past the end of its window hash in
    // clearHash() once a floating dock's window has moved between stores, and crashes
    // when the windows are destroyed; Windows' build gets away with it. Checked there.
    if (QGuiApplication::platformName() == QLatin1String("offscreen")) return;
#endif
    f.panel->setFloating();
    settle();
    CHECK(f.panel->view()->window() != &f.window && drawnInTheme(f.panel->view(), node), "and in a floating window");
}

USDCC_TEST(shader_nodes_dialog) {
    TestSettings settings;
    ShaderNodesDialog dialog;
    QTreeWidget* tree = dialog.tree();
    QStringList roots;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) roots << tree->topLevelItem(i)->text(0);
    CHECK(roots.contains("MaterialX") && roots.contains("USD Preview"), "by shading system: %s", qPrintable(roots.join(",")));

    const std::function<QTreeWidgetItem*(QTreeWidgetItem*, const QString&)> find = [&find](QTreeWidgetItem* item, const QString& identifier) -> QTreeWidgetItem* {
        if (item->data(0, Qt::UserRole).toString() == identifier) return item;
        for (int i = 0; i < item->childCount(); ++i) {
            if (QTreeWidgetItem* found = find(item->child(i), identifier)) return found;
        }
        return nullptr;
    };
    QTreeWidgetItem* preview = nullptr;
    for (int i = 0; i < tree->topLevelItemCount() && !preview; ++i) preview = find(tree->topLevelItem(i), "UsdPreviewSurface");
    CHECK(preview != nullptr, "UsdPreviewSurface is listed");
    if (!preview) return;
    tree->setCurrentItem(preview);
    const QString details = dialog.details()->toPlainText();
    CHECK(details.contains("diffuseColor") && details.contains("color3f"), "its inputs and their types show: %s", qPrintable(details.left(200)));

    dialog.search()->setText("standard_surface");
    CHECK(preview->isHidden(), "a search hides what doesn't match");
    QTreeWidgetItem* standard = nullptr;
    for (int i = 0; i < tree->topLevelItemCount() && !standard; ++i) standard = find(tree->topLevelItem(i), "ND_standard_surface_surfaceshader");
    CHECK(standard && !standard->isHidden(), "and keeps what does");
    dialog.search()->clear();
    CHECK(!preview->isHidden(), "clearing it brings them back");
}

namespace {
QPointF portScene(const Fixture& f, const SdfPath& path, QtNodes::PortType side, const char* attribute, usdcc::usd::ShadeNodeKind kind = usdcc::usd::ShadeNodeKind::Shader) {
    for (QtNodes::NodeId id : f.panel->model()->nodesFor(path)) {
        const auto* shade = f.panel->model()->shadeNode(id);
        if (shade->kind != kind) continue;
        const auto& ports = side == QtNodes::PortType::In ? shade->in : shade->out;
        for (std::size_t i = 0; i < ports.size(); ++i) {
            if (ports[i].attribute != attribute) continue;
            auto* node = f.panel->scene()->nodeGraphicsObject(id);
            return node->mapToScene(f.panel->scene()->nodeGeometry().portPosition(id, side, static_cast<QtNodes::PortIndex>(i)));
        }
    }
    return QPointF(-100000, -100000);
}

// Everything in view, so a drag between two ports lands.
void showAll(Fixture& f) {
    f.panel->view()->setTransform(QTransform::fromScale(0.5, 0.5));
    f.panel->view()->centerOn(f.panel->scene()->itemsBoundingRect().center());
    settle();
}

SdfPath sourceOf(const Fixture& f, const char* attribute) {
    SdfPathVector sources;
    const UsdAttribute attr = f.stage->usdStage()->GetAttributeAtPath(SdfPath(attribute));
    if (attr) attr.GetConnections(&sources);
    return sources.empty() ? SdfPath() : sources.front();
}
}  // namespace

USDCC_TEST(material_editor_connects_by_dragging_a_line) {
    Fixture f;
    showAll(f);
    QUndoStack* history = f.undo->stack(f.stage);
    const int steps = history->index();

    // To an input that isn't authored yet.
    const QPointF from = portScene(f, kNormal, QtNodes::PortType::Out, "outputs:rgb");
    const QPointF to = portScene(f, kSurface, QtNodes::PortType::In, "inputs:emissiveColor");
    CHECK(from.x() > -1000 && to.x() > -1000, "both ports are there");
    drag(f.panel->view(), from, to);
    settle();
    CHECK(sourceOf(f, "/World/Looks/Wood/Surface.inputs:emissiveColor") == SdfPath("/World/Looks/Wood/Normal.outputs:rgb"), "dragging from an output to an input connects them");
    CHECK(history->index() == steps + 1, "one undo step: %d", history->index() - steps);
    CHECK(f.stage->usdStage()->GetPrimAtPath(kSurface).GetAttribute(TfToken("inputs:emissiveColor")).GetTypeName() == SdfValueTypeNames->Color3f, "the input is created with its type");
    history->undo();
    settle();
    CHECK(!f.stage->usdStage()->GetPrimAtPath(kSurface).GetAttribute(TfToken("inputs:emissiveColor")), "undo takes it away");

    // A type it can't take.
    showAll(f);
    const int stepsBefore = history->index();
    drag(f.panel->view(), portScene(f, kNormal, QtNodes::PortType::Out, "outputs:r"), portScene(f, kSurface, QtNodes::PortType::In, "inputs:emissiveColor"));
    settle();
    CHECK(history->index() == stepsBefore, "a float output doesn't land on a color");
    // What feeds it can't take from it: a loop.
    showAll(f);
    drag(f.panel->view(), portScene(f, kSurface, QtNodes::PortType::Out, "outputs:surface"), portScene(f, kNormal, QtNodes::PortType::In, "inputs:file"));
    settle();
    CHECK(history->index() == stepsBefore, "nor a surface on a texture's file");
}

USDCC_TEST(material_editor_offers_only_a_systems_terminals) {
    Fixture f;
    f.panel->showLevel(kSteel);
    settle();
    showAll(f);
    CHECK(portScene(f, kSteel, QtNodes::PortType::In, "outputs:mtlx:surface", usdcc::usd::ShadeNodeKind::Outputs).x() > -1000, "what's authored");
    CHECK(portScene(f, kSteel, QtNodes::PortType::In, "outputs:displacement", usdcc::usd::ShadeNodeKind::Outputs).x() < -1000, "and not a preview terminal for MaterialX shaders");
}

USDCC_TEST(material_editor_pulling_a_line_off_is_one_step) {
    Fixture f;
    showAll(f);
    QUndoStack* history = f.undo->stack(f.stage);
    const int steps = history->index();
    const QPointF input = portScene(f, kSurface, QtNodes::PortType::In, "inputs:normal");
    drag(f.panel->view(), input, input + QPointF(-60, 400));  // onto nothing
    settle();
    CHECK(sourceOf(f, "/World/Looks/Wood/Surface.inputs:normal").IsEmpty(), "pulling a line off a port disconnects it");
    CHECK(history->index() == steps + 1, "one undo step: %d", history->index() - steps);
    history->undo();
    settle();
    CHECK(sourceOf(f, "/World/Looks/Wood/Surface.inputs:normal") == SdfPath("/World/Looks/Wood/Normal.outputs:rgb"), "undo puts it back");

    // Onto another input it fits: still one step.
    showAll(f);
    const int again = history->index();
    drag(f.panel->view(), portScene(f, kSurface, QtNodes::PortType::In, "inputs:diffuseColor"), portScene(f, kSurface, QtNodes::PortType::In, "inputs:emissiveColor"));
    settle();
    CHECK(sourceOf(f, "/World/Looks/Wood/Surface.inputs:diffuseColor").IsEmpty(), "it leaves the first");
    CHECK(sourceOf(f, "/World/Looks/Wood/Surface.inputs:emissiveColor") == SdfPath("/World/Looks/Wood/Maps.outputs:color"), "and lands on the second");
    CHECK(history->index() == again + 1, "one undo step: %d", history->index() - again);
    history->undo();
    settle();
    CHECK(sourceOf(f, "/World/Looks/Wood/Surface.inputs:diffuseColor") == SdfPath("/World/Looks/Wood/Maps.outputs:color"), "and undo puts it back");
}

// Moving the graph (docs/done/NAVIGATION.md): the scheme's drags and the wheel, in every view the
// same, in place of QtNodes' own wheel.
USDCC_TEST(material_editor_navigates) {
    Fixture f;
    QtNodes::GraphicsView* view = f.panel->view();
    QWidget* viewport = view->viewport();
    const auto send = [viewport](QEvent::Type type, const QPoint& p, Qt::MouseButton button, Qt::MouseButtons buttons,
                                 Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QMouseEvent event(type, QPointF(p), QPointF(viewport->mapToGlobal(p)), button, buttons, modifiers);
        QApplication::sendEvent(viewport, &event);
    };
    const auto isAt = [](const QPointF& a, const QPointF& b, double within) { return (a - b).manhattanLength() < within; };

    // The middle button pans: what was under the cursor still is.
    const QPoint from(300, 300);
    const QPoint to(360, 270);
    const QPointF grabbed = view->mapToScene(from);
    send(QEvent::MouseButtonPress, from, Qt::MiddleButton, Qt::MiddleButton);
    send(QEvent::MouseMove, to, Qt::NoButton, Qt::MiddleButton);
    send(QEvent::MouseButtonRelease, to, Qt::MiddleButton, Qt::NoButton);
    const double scale = view->transform().m11();
    CHECK(isAt(view->mapToScene(to), grabbed, 2.0 / scale), "a middle drag carries the graph along: %g, %g",
          view->mapToScene(to).x() - grabbed.x(), view->mapToScene(to).y() - grabbed.y());

    // The wheel: a tenth a notch, about the cursor, whatever QtNodes' own step.
    view->setupScale(1.0);
    const QPoint cursor(250, 200);
    const QPointF under = view->mapToScene(cursor);
    QWheelEvent out(QPointF(cursor), QPointF(viewport->mapToGlobal(cursor)), QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                    Qt::NoScrollPhase, false);
    QApplication::sendEvent(viewport, &out);
    CHECK(std::abs(view->transform().m11() - 0.9) < 1e-6, "a notch back is nine tenths the size: %g", view->transform().m11());
    CHECK(isAt(view->mapToScene(cursor), under, 3.0), "about the cursor: %g, %g", view->mapToScene(cursor).x() - under.x(),
          view->mapToScene(cursor).y() - under.y());
    QWheelEvent half(QPointF(cursor), QPointF(viewport->mapToGlobal(cursor)), QPoint(), QPoint(0, 60), Qt::NoButton, Qt::NoModifier,
                     Qt::NoScrollPhase, false);
    QApplication::sendEvent(viewport, &half);
    CHECK(std::abs(view->transform().m11() - 0.9 / std::sqrt(0.9)) < 1e-6, "half a notch is half a step: %g", view->transform().m11());

    // Alt+Right drags it bigger.
    const double before = view->transform().m11();
    send(QEvent::MouseButtonPress, cursor, Qt::RightButton, Qt::RightButton, Qt::AltModifier);
    send(QEvent::MouseMove, cursor + QPoint(24, 0), Qt::NoButton, Qt::RightButton, Qt::AltModifier);
    send(QEvent::MouseButtonRelease, cursor + QPoint(24, 0), Qt::RightButton, Qt::NoButton, Qt::AltModifier);
    CHECK(std::abs(view->transform().m11() / before - 1.0 / 0.9) < 1e-6, "an Alt+Right drag to the right zooms in: %g",
          view->transform().m11() / before);

    // The key that frames is the shortcut's.
    view->setupScale(2.0);
    view->setFocus();
    QTest::keyClick(view, Qt::Key_F);
    settle();
    CHECK(view->transform().m11() <= 1.0, "F frames the graph: %g", view->transform().m11());
}

USDCC_TEST(material_editor_keys) {
    Fixture f;
    f.panel->view()->setFocus();
    QUndoStack* history = f.undo->stack(f.stage);

    // Delete.
    f.stages.setSelectedPaths(f.stage, {kNormal});
    settle();
    int steps = history->index();
    QTest::keyClick(f.panel->view(), Qt::Key_Delete);
    settle();
    CHECK(!f.stage->usdStage()->GetPrimAtPath(kNormal), "Delete removes the selected node");
    CHECK(sourceOf(f, "/World/Looks/Wood/Surface.inputs:normal").IsEmpty(), "and what's connected to it");
    CHECK(history->index() == steps + 1, "one undo step");
    history->undo();
    settle();
    CHECK(f.item(kNormal) != nullptr, "undo brings it back");

    // Duplicate.
    f.stages.setSelectedPaths(f.stage, {kNormal});
    settle();
    steps = history->index();
    QTest::keyClick(f.panel->view(), Qt::Key_D, Qt::ControlModifier);
    settle();
    CHECK(f.item(SdfPath("/World/Looks/Wood/Normal1")) != nullptr, "Ctrl+D duplicates it");
    CHECK(history->index() == steps + 1, "one undo step");
    CHECK(f.stages.selectedPaths(f.stage) == std::vector<SdfPath>{SdfPath("/World/Looks/Wood/Normal1")}, "and selects the copy");
    history->undo();
    settle();

    // Copy and paste.
    f.stages.setSelectedPaths(f.stage, {kNormal});
    settle();
    QTest::keyClick(f.panel->view(), Qt::Key_C, Qt::ControlModifier);
    steps = history->index();
    QTest::keyClick(f.panel->view(), Qt::Key_V, Qt::ControlModifier);
    settle();
    CHECK(f.item(SdfPath("/World/Looks/Wood/Normal1")) != nullptr, "Ctrl+V pastes the copy");
    CHECK(history->index() == steps + 1, "one undo step");
    history->undo();
    settle();

    // Rename.
    f.stages.setSelectedPaths(f.stage, {kNormal});
    settle();
    QTest::keyClick(f.panel->view(), Qt::Key_F2);
    CHECK(f.panel->inlineEdit() != nullptr, "F2 starts renaming");
    if (!f.panel->inlineEdit()) return;
    steps = history->index();
    f.panel->inlineEdit()->setText("NormalMap");
    QTest::keyClick(f.panel->inlineEdit(), Qt::Key_Return);
    settle();
    const SdfPath renamed("/World/Looks/Wood/NormalMap");
    CHECK(f.stage->usdStage()->GetPrimAtPath(renamed), "Return renames it");
    CHECK(sourceOf(f, "/World/Looks/Wood/Surface.inputs:normal") == renamed.AppendProperty(TfToken("outputs:rgb")), "its connections follow: %s", sourceOf(f, "/World/Looks/Wood/Surface.inputs:normal").GetText());
    CHECK(f.item(renamed) != nullptr, "the node's there");
    CHECK(history->index() == steps + 1, "one undo step");

    QTest::keyClick(f.panel->view(), Qt::Key_F2);
    if (f.panel->inlineEdit()) {
        f.panel->inlineEdit()->setText("Other");
        QTest::keyClick(f.panel->inlineEdit(), Qt::Key_Escape);
        settle();
        CHECK(f.stage->usdStage()->GetPrimAtPath(renamed), "Escape doesn't");
    }
}

// Find (docs/done/MATERIAL_EDITOR.md §4.1): it frames what it finds and leaves the selection be.
USDCC_TEST(material_editor_find_frames_without_selecting) {
    Fixture f;
    using Mark = UsdShadeGraphModel::FindMark;
    const SdfPath tex("/World/Looks/Wood/Maps/Tex");
    const auto mark = [&f](const SdfPath& path) {
        auto* node = f.item(path);
        return node ? f.panel->model()->findMark(node->nodeId()) : Mark::None;
    };
    const auto framed = [&f](const SdfPath& path) {
        auto* node = f.item(path);
        if (!node) return false;
        const QPoint middle = f.panel->view()->mapFromScene(node->sceneBoundingRect().center());
        return f.panel->view()->viewport()->rect().contains(middle);
    };
    f.stages.setSelectedPaths(f.stage, {kSurface});
    settle();
    const std::vector<SdfPath> selection{kSurface};

    f.panel->view()->setFocus();
    QTest::keyClick(f.panel->view(), Qt::Key_F, Qt::ControlModifier);
    settle();
    CHECK(f.panel->isFindShown(), "Ctrl+F shows the bar");
    CHECK(f.panel->findField()->currentText() == "Any", "looking at anything to start: %s", qPrintable(f.panel->findField()->currentText()));
    CHECK(mark(kSurface) == Mark::None, "with no text nothing's dimmed");

    QTest::keyClicks(f.panel->findEdit(), "tex");
    settle();
    CHECK(f.panel->findMatches().size() == 2, "a name and a type, across the material: %zu", f.panel->findMatches().size());
    CHECK(f.panel->currentFindMatch() == 1 && f.panel->shownLevel() == kWood, "it starts on one on this level: %d", f.panel->currentFindMatch());
    CHECK(f.panel->findCount()->text() == "2 of 2", "and says where it is: %s", qPrintable(f.panel->findCount()->text()));
    CHECK(mark(kNormal) == Mark::Current, "that's outlined");
    CHECK(mark(kMaps) == Mark::Found, "a NodeGraph with one inside isn't dimmed");
    CHECK(mark(kSurface) == Mark::Dimmed, "what isn't found is");
    CHECK(framed(kNormal), "it's in view");
    CHECK(f.stages.selectedPaths(f.stage) == selection, "the selection is left alone");

    // Enter steps on, into the NodeGraph the next one's in.
    QTest::keyClick(f.panel->findEdit(), Qt::Key_Return);
    settle();
    CHECK(f.panel->currentFindMatch() == 0, "Enter goes round to the first: %d", f.panel->currentFindMatch());
    CHECK(f.panel->shownLevel() == kMaps, "entering the NodeGraph it's in: %s", f.panel->shownLevel().GetText());
    CHECK(mark(tex) == Mark::Current && framed(tex), "framing it");
    CHECK(f.panel->findCount()->text() == "1 of 2", "%s", qPrintable(f.panel->findCount()->text()));
    CHECK(f.stages.selectedPaths(f.stage) == selection, "still not selecting it");
    QTest::keyClick(f.panel->findEdit(), Qt::Key_Return, Qt::ShiftModifier);
    settle();
    CHECK(f.panel->currentFindMatch() == 1 && f.panel->shownLevel() == kWood, "Shift+Enter goes back, and out");

    // The dropdown narrows it.
    f.panel->findField()->setCurrentIndex(f.panel->findField()->findData(static_cast<int>(usdcc::usd::ShadeFindField::Name)));
    settle();
    CHECK(f.panel->findMatches().size() == 1 && f.panel->findMatches()[0].path == tex, "Name: only Tex: %zu", f.panel->findMatches().size());
    CHECK(f.panel->shownLevel() == kMaps, "and it goes there");

    // An edit from anywhere finds again, once it's settled, without moving the view.
    f.stage->usdStage()->DefinePrim(SdfPath("/World/Looks/Wood/Texture2"), TfToken("Shader"));
    CHECK(settleUntil([&] { return f.panel->findMatches().size() == 2; }), "a new node named so is found: %zu",
          f.panel->findMatches().size());
    CHECK(f.panel->currentFindMatch() == 0 && f.panel->shownLevel() == kMaps, "and it stays on the one it was on");

    // Esc closes it and takes the marks away.
    QTest::keyClick(f.panel->findEdit(), Qt::Key_Escape);
    settle();
    CHECK(!f.panel->isFindShown(), "Esc closes the bar");
    CHECK(mark(tex) == Mark::None, "nothing's marked");
    CHECK(f.stages.selectedPaths(f.stage) == selection, "and the selection never changed");

    // Open again, it finds what it had.
    f.panel->showFind();
    settle();
    CHECK(f.panel->findMatches().size() == 2 && f.panel->findField()->currentText() == "Name", "the text and field are kept");
    QTest::keyClick(f.panel->findEdit(), Qt::Key_Escape);
    settle();

    // The field is part of the panel's session.
    MaterialEditorViewPanel other(&f.stages, f.stage, f.undo, "Other");
    other.restoreSessionState(f.panel->saveSessionState());
    CHECK(other.findField()->currentText() == "Name", "a duplicate or a session keeps the field");
}

USDCC_TEST(material_editor_tab_search_adds_a_node) {
    Fixture f;
    f.panel->view()->setFocus();
    QUndoStack* history = f.undo->stack(f.stage);
    const int steps = history->index();
    QTest::keyClick(f.panel->view(), Qt::Key_Tab);
    settle();
    usdcc::usd::ShaderNodeSearchPopup* popup = nullptr;
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (auto* found = qobject_cast<usdcc::usd::ShaderNodeSearchPopup*>(widget); found && found->isVisible()) popup = found;
    }
    CHECK(popup != nullptr, "Tab opens the search");
    if (!popup) return;
    QTreeWidget* tree = popup->palette()->tree();
    CHECK(tree->topLevelItem(0)->text(0) == "USD Preview", "what the graph uses comes first: %s", qPrintable(tree->topLevelItem(0)->text(0)));
    popup->palette()->search()->setText("UsdTransform2d");
    CHECK(popup->palette()->firstMatch() == "UsdTransform2d", "typing finds it: %s", qPrintable(popup->palette()->firstMatch()));
    QTest::keyClick(popup->palette()->search(), Qt::Key_Return);
    settle();
    const SdfPath created("/World/Looks/Wood/UsdTransform2d");
    CHECK(f.stage->usdStage()->GetPrimAtPath(created), "Return adds it");
    CHECK(history->index() == steps + 1, "one undo step");
    CHECK(f.item(created) != nullptr, "and it's drawn");
    CHECK(f.stages.selectedPaths(f.stage) == std::vector<SdfPath>{created}, "and selected");

    usdcc::usd::ShaderNodePalette palette;
    palette.search()->setText("no node is called this");
    CHECK(palette.firstMatch().isEmpty(), "a search can find nothing");
    palette.search()->setText("standard_surface");
    CHECK(palette.firstMatch().contains("standard_surface"), "MaterialX is there too: %s", qPrintable(palette.firstMatch()));

    // A catalog change, as a plugin's profile or definitions make, reaches an open palette.
    const auto roots = [&palette]() {
        QStringList names;
        for (int i = 0; i < palette.tree()->topLevelItemCount(); ++i) names << palette.tree()->topLevelItem(i)->text(0);
        return names;
    };
    auto& catalog = usdcc::usd::ShaderNodeCatalog::instance();
    const usdcc::usd::RendererProfile original = *catalog.profile("glslfx");
    usdcc::usd::RendererProfile renamed = original;
    renamed.displayName = "Renamed Preview";
    catalog.setProfile(renamed);
    CHECK(!roots().contains("Renamed Preview"), "not inside the change itself");
    settle();
    CHECK(roots().contains("Renamed Preview"), "the palette reads the catalog again by itself: %s", qPrintable(roots().join(", ")));
    catalog.setProfile(original);
    settle();
    CHECK(!roots().contains("Renamed Preview"), "and again when it changes back");
}

USDCC_TEST(material_editor_group_ungroup_and_layout) {
    Fixture f;
    f.panel->view()->setFocus();
    QUndoStack* history = f.undo->stack(f.stage);

    f.stages.setSelectedPaths(f.stage, {kNormal});
    settle();
    int steps = history->index();
    QTest::keyClick(f.panel->view(), Qt::Key_G, Qt::ControlModifier);
    settle();
    const SdfPath graph("/World/Looks/Wood/NodeGraph");
    CHECK(f.stage->usdStage()->GetPrimAtPath(graph.AppendChild(TfToken("Normal"))), "Ctrl+G groups it");
    CHECK(history->index() == steps + 1, "one undo step");
    CHECK(f.item(graph) != nullptr && !f.item(kNormal), "it's one node now");
    CHECK(f.stages.selectedPaths(f.stage) == std::vector<SdfPath>{graph}, "and selected");

    steps = history->index();
    QTest::keyClick(f.panel->view(), Qt::Key_G, Qt::ControlModifier | Qt::ShiftModifier);
    settle();
    CHECK(f.item(kNormal) != nullptr && !f.item(graph), "Ctrl+Shift+G ungroups it");
    CHECK(sourceOf(f, "/World/Looks/Wood/Surface.inputs:normal") == SdfPath("/World/Looks/Wood/Normal.outputs:rgb"), "connected as it was");
    CHECK(history->index() == steps + 1, "one undo step");

    // Laying out.
    steps = history->index();
    QTest::keyClick(f.panel->view(), Qt::Key_L);
    settle();
    CHECK(history->index() == steps + 1, "L lays them out, one undo step");
    GfVec2f pos{};
    CHECK(UsdUINodeGraphNodeAPI(f.stage->usdStage()->GetPrimAtPath(kSurface)).GetPosAttr().Get(&pos), "and stores where");
    CHECK(f.item(kSurface)->pos().x() < portScene(f, kWood, QtNodes::PortType::In, "outputs:surface", usdcc::usd::ShadeNodeKind::Outputs).x(), "feeding what's to its right");
    // Read back by a new panel.
    const QPointF placed = f.item(kSurface)->pos();
    auto* second = new MaterialEditorViewPanel(&f.stages, f.stage, f.undo, "Second");
    second->setObjectName("second");
    f.docks->addDockWidget(ads::RightDockWidgetArea, second);
    settle();
    const auto ids = second->model()->nodesFor(kSurface);
    const QPointF read = ids.empty() ? QPointF() : second->model()->nodeData(ids.front(), QtNodes::NodeRole::Position).toPointF();
    CHECK(qAbs(read.x() - placed.x()) < 0.01 && qAbs(read.y() - placed.y()) < 0.01, "a new panel reads the same layout");
}

USDCC_TEST(material_editor_layout_selected) {
    Fixture f;
    f.panel->view()->setFocus();
    QUndoStack* history = f.undo->stack(f.stage);
    QTest::keyClick(f.panel->view(), Qt::Key_L);
    settle();
    const QPointF laidOut = f.item(kNormal)->pos();
    const QPointF surface = f.item(kSurface)->pos();

    // Moved far off, then only it laid out again: back by what it feeds, which stays.
    usdcc::usd::shade_actions::setPositions(*f.undo, f.stage, {{kNormal, GfVec2f(-20.0f, 15.0f)}}, "Move");
    settle();
    CHECK((f.item(kNormal)->pos() - laidOut).manhattanLength() > 1000.0, "it's far off");
    f.stages.setSelectedPaths(f.stage, {kNormal});
    settle();
    const int steps = history->index();
    QTest::keyClick(f.panel->view(), Qt::Key_L, Qt::ShiftModifier);
    settle();
    CHECK(history->index() == steps + 1 && history->text(history->index() - 1) == "Layout Selected", "Shift+L, one undo step: %s",
          qPrintable(history->text(history->index() - 1)));
    // Without the rest of its column it needn't land exactly where the whole layout put it.
    const QRectF back = f.item(kNormal)->sceneBoundingRect();
    const QRectF fed = f.item(kSurface)->sceneBoundingRect();
    CHECK(back.right() < fed.left() && fed.left() - back.right() < 250.0, "just left of what it feeds again: %g to %g", back.right(), fed.left());
    CHECK(back.top() < fed.bottom() + 200.0 && back.bottom() > fed.top() - 200.0, "and near its height: %g, %g", back.top(), fed.top());
    CHECK(f.item(kSurface)->pos() == surface, "which didn't move");
    history->undo();
    settle();
    CHECK((f.item(kNormal)->pos() - laidOut).manhattanLength() > 1000.0, "undone, it's where it was");
}

USDCC_TEST(material_editor_backdrops_carry_nodes) {
    Fixture f;
    showAll(f);
    QUndoStack* history = f.undo->stack(f.stage);
    int steps = history->index();
    f.stages.setSelectedPaths(f.stage, {kNormal});
    settle();
    const SdfPath backdrop = f.panel->addBackdrop(QPointF(0, 0));
    settle();
    CHECK(!backdrop.IsEmpty() && history->index() == steps + 1, "a new backdrop, one undo step");
    CHECK(f.panel->backdropItems().size() == 1, "drawn");
    if (f.panel->backdropItems().empty()) return;
    auto* item = f.panel->backdropItems().front();
    const QRectF rect = item->sceneRectOf();
    auto* normal = f.item(kNormal);
    CHECK(rect.contains(normal->sceneBoundingRect().center()), "around what was selected");
    CHECK(item->zValue() < normal->zValue(), "and behind it");

    showAll(f);
    steps = history->index();
    const QPointF normalBefore = normal->pos();
    const QPointF surfaceBefore = f.item(kSurface)->pos();
    // Its title bar, not the node on it, nor one above that the bar's under.
    QPointF grab = rect.topLeft() + QPointF(12, 8);
    for (double x = 12; x < rect.width() - 12; x += 8) {
        const QPointF at = rect.topLeft() + QPointF(x, 8);
        if (f.panel->view()->scene()->itemAt(at, f.panel->view()->transform()) == item) {
            grab = at;
            break;
        }
    }
    drag(f.panel->view(), grab, grab + QPointF(80, 60));
    settle();
    CHECK(history->index() == steps + 1, "moving it is one undo step: %d", history->index() - steps);
    CHECK(f.item(kNormal)->pos() != normalBefore, "the node on it goes along");
    CHECK(f.item(kSurface)->pos() == surfaceBefore, "and one not on it doesn't");
    const UsdPrim prim = f.stage->usdStage()->GetPrimAtPath(backdrop);
    GfVec2f pos{};
    CHECK(UsdUINodeGraphNodeAPI(prim).GetPosAttr().Get(&pos) && qAbs(pos[0] * usdcc::usd::kShadeNodePixels - f.panel->backdropItems().front()->pos().x()) < 0.01, "its place is stored");
    history->undo();
    settle();
    CHECK(qAbs(f.item(kNormal)->pos().x() - normalBefore.x()) < 0.01, "undoing moves them all back");
    CHECK(qAbs(f.panel->backdropItems().front()->sceneRectOf().x() - rect.x()) < 0.01, "and it");
}

USDCC_TEST(material_editor_shaking_a_node_disconnects_it) {
    Fixture f;
    showAll(f);
    QUndoStack* history = f.undo->stack(f.stage);
    const int steps = history->index();
    auto* node = f.item(kNormal);
    const QPoint start = f.panel->view()->mapFromScene(grabPoint(node));
    QWidget* viewport = f.panel->view()->viewport();
    QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, start);
    for (int i = 1; i <= 10; ++i) {
        const QPoint at = start + QPoint(i % 2 ? 40 : -40, 0);
        QMouseEvent move(QEvent::MouseMove, QPointF(at), QPointF(viewport->mapToGlobal(at)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(viewport, &move);
        QApplication::processEvents();
    }
    QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, start);
    settle();
    CHECK(sourceOf(f, "/World/Looks/Wood/Surface.inputs:normal").IsEmpty(), "shaking a node takes its lines off");
    CHECK(history->index() == steps + 1, "one undo step with its move: %d", history->index() - steps);
    history->undo();
    settle();
    CHECK(sourceOf(f, "/World/Looks/Wood/Surface.inputs:normal") == SdfPath("/World/Looks/Wood/Normal.outputs:rgb"), "undo puts them back");
}

USDCC_TEST(material_editor_menu_offers_what_is_under_the_mouse) {
    Fixture f;
    showAll(f);
    const auto texts = [&f](QPointF at) {
        QMenu menu;
        f.panel->populateGraphMenu(&menu, at);
        QStringList names;
        for (QAction* action : menu.actions()) names << action->text();
        return names;
    };
    const QPointF corner = f.panel->view()->mapToScene(f.panel->view()->viewport()->rect().bottomRight() - QPoint(4, 4));
    const QStringList background = texts(corner);
    CHECK(background.contains("Add Node...") && background.contains("Auto Layout") && background.contains("Add Backdrop"), "on nothing: %s", qPrintable(background.join(",")));
    const QStringList shader = texts(grabPoint(f.item(kNormal)));
    CHECK(shader.contains("Rename") && shader.contains("Delete") && shader.contains("Group into NodeGraph"), "on a shader: %s", qPrintable(shader.join(",")));
    CHECK(!shader.contains("Enter"), "not what's for a NodeGraph");
    const QStringList group = texts(grabPoint(f.item(kMaps)));
    CHECK(group.contains("Enter") && group.contains("Ungroup"), "on a NodeGraph: %s", qPrintable(group.join(",")));
    CHECK(group.contains("Add Input..."), "a NodeGraph takes a new input: %s", qPrintable(group.join(",")));
    CHECK(!shader.contains("Add Input..."), "a shader's node doesn't offer one");
    // The Material's node, and its Inputs node if it has one: both stand for its interface.
    const auto materialNodes = f.panel->model()->nodesFor(kWood);
    CHECK(!materialNodes.empty(), "the Material has a node");
    for (const auto id : materialNodes) {
        const QStringList material = texts(grabPoint(f.panel->scene()->nodeGraphicsObject(id)));
        CHECK(material.contains("Add Input..."), "on the Material's interface: %s", qPrintable(material.join(",")));
    }
    const QStringList port = texts(portScene(f, kSurface, QtNodes::PortType::In, "inputs:normal") + QPointF(30, 0));
    CHECK(port.contains("Disconnect normal"), "on a connected port: %s", qPrintable(port.join(",")));
    const QStringList free = texts(portScene(f, kSurface, QtNodes::PortType::In, "inputs:metallic") + QPointF(30, 0));
    CHECK(free.contains("Promote metallic to the Interface"), "on a free one: %s", qPrintable(free.join(",")));
}

USDCC_TEST(attribute_editor_offers_a_definitions_inputs) {
    TestSettings settings;
    QTemporaryDir temp;
    const QString copy = temp.filePath("materials.usda");
    QFile::copy(QStringLiteral(USDCC_TEST_DATA_DIR "/materials.usda"), copy);
    StageManager stages;
    StageRefPtr stage = stages.openStage(copy.toStdString());
    auto undo = std::make_shared<UndoManager>();
    usdcc::usd::AttributesViewPanel panel(&stages, stage, undo, "Attributes");
    stages.setSelectedPaths(stage, {kSurface});
    settle();
    const auto rowFor = [&panel](const QString& attribute) -> usdcc::usd::properties::PropertyRow* {
        for (auto* row : panel.findChildren<usdcc::usd::properties::PropertyRow*>("shaderInput")) {
            if (row->property("attribute").toString() == attribute) return row;
        }
        return nullptr;
    };
    // The definition's inputs are in its pages (docs/done/MATERIAL_EDITOR.md §7.1), authored or
    // not.
    auto* metallic = rowFor("inputs:metallic");
    CHECK(metallic != nullptr, "an unauthored input of the definition is listed");
    CHECK(rowFor("inputs:roughness") != nullptr, "and an authored one");
    CHECK(panel.findChildren<QWidget*>("availableInput").isEmpty(), "not in a section of its own any more");
    if (!metallic) return;
    CHECK(metallic->labelText() == "Metallic", "labelled from the definition: %s", qPrintable(metallic->labelText()));
    CHECK(!stage->usdStage()->GetPrimAtPath(kSurface).GetAttribute(TfToken("inputs:metallic")), "showing it doesn't create it");

    QUndoStack* history = undo->stack(stage);
    const int steps = history->index();
    usdcc::usd::properties::PropertyEditor* editor = metallic->editor();
    Q_EMIT editor->editStarted();
    Q_EMIT editor->valueEdited(VtValue(0.25f));
    Q_EMIT editor->editFinished();
    settle();
    settle();
    const UsdAttribute made = stage->usdStage()->GetPrimAtPath(kSurface).GetAttribute(TfToken("inputs:metallic"));
    float value = 0;
    CHECK(made && made.Get(&value) && value == 0.25f, "editing it creates it, with the value");
    CHECK(history->index() == steps + 1, "in one undo step");
    history->undo();
    settle();
    CHECK(!stage->usdStage()->GetPrimAtPath(kSurface).GetAttribute(TfToken("inputs:metallic")), "which undo removes again");
    CHECK(rowFor("inputs:metallic") != nullptr, "and the row is still there");
}

// The pane on the right (docs/done/MATERIAL_EDITOR.md §7): the parameters follow the graph's
// selection, and edit the stage in one undo step each.
USDCC_TEST(material_editor_parameters_follow_the_selection) {
    Fixture f;
    f.stages.setSelectedPaths(f.stage, {kWood});
    settle();
    usdcc::usd::PropertySheet* params = f.panel->parameters();
    CHECK(f.panel->areParametersShown() && params->isVisible(), "the parameters show in a new panel");
    CHECK(params->primPath() == kWood, "the material's interface with nothing else selected: %s", params->primPath().GetText());
    const auto rowFor = [params](const QString& attribute) -> usdcc::usd::properties::PropertyRow* {
        for (auto* row : params->findChildren<usdcc::usd::properties::PropertyRow*>()) {
            if (row->isVisibleTo(params) && row->property("attribute").toString() == attribute) return row;
            if (row->isVisibleTo(params) && row->labelText() == attribute) return row;
        }
        return nullptr;
    };
    CHECK(rowFor("Tiling") != nullptr, "its interface input");

    f.stages.setSelectedPaths(f.stage, {kSurface});
    settle();
    CHECK(params->primPath() == kSurface, "a selected node's own inputs");
    auto* roughness = rowFor("inputs:roughness");
    CHECK(roughness != nullptr, "in its definition's pages");
    CHECK(rowFor("inputs:metallic") != nullptr, "unauthored ones too");
    CHECK(!rowFor("Name"), "and nothing but inputs");
    if (!roughness) return;
    QUndoStack* history = f.undo->stack(f.stage);
    const int steps = history->index();
    Q_EMIT roughness->editor()->editStarted();
    Q_EMIT roughness->editor()->valueEdited(VtValue(0.3f));
    Q_EMIT roughness->editor()->editFinished();
    settle();
    float value = 0;
    f.stage->usdStage()->GetAttributeAtPath(kSurface.AppendProperty(TfToken("inputs:roughness"))).Get(&value);
    CHECK(value == 0.3f && history->index() == steps + 1, "an edit is the stage's, in one undo step");

    // Opening the Nodes palette leaves the pane where it was, given room for the palette, the
    // graph (its toolbar is about 660 wide) and the pane.
    f.window.resize(2000, 800);
    settle();
    const int width = params->width();
    f.panel->setPaletteShown(true);
    settle();
    CHECK(f.panel->palette()->width() > 0, "the palette opens");
    CHECK(params->isVisible() && params->width() >= width - 2, "and the parameters keep their width: %d of %d", params->width(), width);
    CHECK(f.panel->preview()->isVisible() && f.panel->preview()->width() > 0, "and the preview its place");

    f.panel->setParametersShown(false);
    CHECK(!params->isVisibleTo(f.panel), "the Parameters button hides them");
}

USDCC_TEST(material_editor_preview_shows_the_material) {
    Fixture f;
    f.stages.setSelectedPaths(f.stage, {kSurface});
    settle();
    usdcc::usd::ShadingPreviewWidget* preview = f.panel->preview();
    CHECK(f.panel->isPreviewShown() && preview->isVisible(), "the preview shows in a new panel");
    CHECK(preview->material() == kWood, "the material of the level shown: %s", preview->material().GetText());
    usdcc::usd::ShadingPreviewStage* stage = preview->previewStage();
    CHECK(stage && stage->stage()->GetPrimAtPath(kSurface), "on a preview stage that has its shaders");
    CHECK(stage && !stage->stage()->GetPrimAtPath(SdfPath("/World/WoodBall")), "but not the scene");
    CHECK(preview->shapeName() == usdcc::usd::kDefaultPreviewShape && preview->shapeName() == "Standard USD Shader Ball",
          "on the default shape: %s", qPrintable(preview->shapeName()));
    CHECK(stage && !stage->shapeBounds().IsEmpty(), "which is loaded from what usdcc ships");
    CHECK(preview->problem().isEmpty(), "with nothing wrong: %s", qPrintable(preview->problem()));

    // Inside the NodeGraph, the material is still Wood; one node's output on its own.
    f.panel->showLevel(kMaps);
    f.stages.setSelectedPaths(f.stage, {kMaps.AppendChild(TfToken("Tex"))});
    settle();
    CHECK(preview->material() == kWood, "inside a NodeGraph, still its material");
    preview->setSubject(usdcc::usd::ShadingPreviewWidget::Subject::SelectedNode);
    CHECK(stage->previewedOutput() == kMaps.AppendChild(TfToken("Tex")).AppendProperty(TfToken("outputs:rgb")),
          "a texture shows its rgb: %s", stage->previewedOutput().GetText());
    f.stages.setSelectedPaths(f.stage, {kMaps.AppendChild(TfToken("UV"))});
    settle();
    CHECK(stage->previewedOutput().IsEmpty() && !preview->problem().isEmpty(), "a float2 can't be shown, and it says why: %s",
          qPrintable(preview->problem()));
    preview->setSubject(usdcc::usd::ShadingPreviewWidget::Subject::Material);
    CHECK(preview->problem().isEmpty(), "the material again: %s", qPrintable(preview->problem()));

    // Pause, and the rest of its state, survive a session and a duplicate.
    preview->setPaused(true);
    CHECK(preview->viewport()->isPaused(), "pausing stops the viewport");
    preview->setShapeName("Cube");
    preview->setHdriName("venice_sunrise_1k");
    preview->setHdriRotation(45);
    f.panel->setParametersShown(false);
    const QJsonObject state = f.panel->saveSessionState();
    MaterialEditorViewPanel restored(&f.stages, f.stage, f.undo, "Material Editor");
    restored.restoreSessionState(state);
    CHECK(restored.preview()->isPaused() && restored.preview()->viewport()->isPaused(), "paused again");
    CHECK(restored.preview()->shapeName() == "Cube" && restored.preview()->hdriName() == "venice_sunrise_1k", "the same shape and light");
    CHECK(restored.preview()->hdriRotation() == 45, "turned the same");
    CHECK(!restored.areParametersShown() && restored.isPreviewShown(), "the same parts shown");
}

// The preview in a picture of the window (docs/done/SESSIONS.md §6.2). Its viewport has no frame
// on the offscreen platform, so its place holds what the widgets draw there.
USDCC_TEST(material_editor_preview_without_a_frame_is_as_drawn_in_a_picture) {
    Fixture f;
    f.stages.setSelectedPaths(f.stage, {kSurface});
    settle();
    const usdcc::usd::ShadingPreviewWidget* preview = f.panel->preview();
    // On a screen the frame is drawn there: tests/material_preview_picture_check.py looks at it.
    if (!preview->viewport()->grabFrame().isNull()) return;
    const QImage drawn = f.window.grab().toImage();
    const QImage picture = usdcc::usd::captureWindowPreview(&f.window);
    CHECK(!picture.isNull() && picture.size() == drawn.size(), "a picture of the whole window");
    const double ratio = drawn.devicePixelRatio();
    const QRect place(preview->mapTo(&f.window, QPoint(0, 0)) * ratio, preview->size() * ratio);
    CHECK(place.width() > 0 && drawn.rect().contains(place), "with the preview in it");
    CHECK(picture.copy(place) == drawn.copy(place), "as its widgets draw it");
}

USDCC_TEST(material_editor_preview_uses_the_selected_prim) {
    Fixture f;
    usdcc::usd::ShadingPreviewWidget* preview = f.panel->preview();
    const SdfPath ball("/World/WoodBall");
    const auto menuOf = [](usdcc::usd::ShadingPreviewWidget* widget) {
        auto menu = std::make_unique<QMenu>();
        widget->populateOptionsMenu(menu.get());
        return menu;
    };
    f.stages.setSelectedPaths(f.stage, {kSurface});
    settle();
    // Selecting a prim opens its material; selecting a node afterwards doesn't forget the prim.
    f.stages.setSelectedPaths(f.stage, {ball});
    settle();
    f.stages.setSelectedPaths(f.stage, {kSurface});
    settle();
    CHECK(preview->selectedPrim() == ball, "the last prim selected that isn't a node: %s", preview->selectedPrim().GetText());
    {
        const auto menu = menuOf(preview);
        QAction* use = menu->findChild<QAction*>("previewUseSelectedPrim");
        CHECK(use && use->isEnabled() && use->text() == "Use Selected Prim (/World/WoodBall)", "the Shape menu offers it: %s",
              use ? qPrintable(use->text()) : "none");
        CHECK(!menu->findChild<QAction*>("previewScenePrim"), "and lists none as shown yet");
        if (use) use->trigger();
    }
    usdcc::usd::ShadingPreviewStage* stage = preview->previewStage();
    CHECK(preview->scenePrim() == ball && stage->scenePrim() == ball, "and shows it");
    CHECK(!preview->hasShapeCamera() && preview->viewport()->time() == f.stage->timeCode(), "framed, at the stage's time");
    const QString noUvs = "The material reads primvars WoodBall doesn't have: st.";
    CHECK(preview->problem() == noUvs, "saying that a Sphere has no UVs: %s", qPrintable(preview->problem()));
    {
        const auto menu = menuOf(preview);
        QAction* shown = menu->findChild<QAction*>("previewScenePrim");
        CHECK(shown && shown->isChecked() && shown->text() == "/World/WoodBall", "the menu says which");
        QAction* use = menu->findChild<QAction*>("previewUseSelectedPrim");
        CHECK(use && !use->isEnabled(), "with nothing more to use");
    }
    f.stage->setTime(7);
    CHECK(preview->viewport()->time() == UsdTimeCode(7), "it follows the time");

    // A scope without geometry can't be used, and the menu says why.
    f.stages.setSelectedPaths(f.stage, {SdfPath("/World/Looks")});
    settle();
    {
        const auto menu = menuOf(preview);
        QAction* use = menu->findChild<QAction*>("previewUseSelectedPrim");
        CHECK(use && !use->isEnabled() && use->toolTip().contains("no geometry"), "no geometry: %s", use ? qPrintable(use->toolTip()) : "");
    }

    // Kept by a session, and while it's gone.
    usdcc::usd::ShadingPreviewWidget restored;
    restored.setStage(f.stage);
    restored.restoreState(preview->saveState());
    CHECK(restored.scenePrim() == ball && restored.previewStage()->scenePrim() == ball, "a session keeps it");
    f.stage->usdStage()->GetPrimAtPath(ball).SetActive(false);
    settle();
    CHECK(preview->scenePrim() == ball && stage->scenePrim().IsEmpty() && preview->problem().contains("isn't drawn"), "deactivated, the shape shows and it says why: %s",
          qPrintable(preview->problem()));
    f.stage->usdStage()->GetPrimAtPath(ball).SetActive(true);
    settle();
    CHECK(stage->scenePrim() == ball && preview->problem() == noUvs, "and it's back with the prim: %s", qPrintable(preview->problem()));

    // It follows a rename, and its undo.
    CHECK(usdcc::usd::prim_actions::rename(*f.undo, f.stage, ball, "Oak"), "renamed");
    settle();
    CHECK(preview->scenePrim() == SdfPath("/World/Oak") && stage->scenePrim() == SdfPath("/World/Oak"), "to its new path: %s, showing %s",
          preview->scenePrim().GetText(), stage->scenePrim().GetText());
    CHECK(stage->stage()->GetPrimAtPath(SdfPath("/World/Oak")) && !stage->stage()->GetPrimAtPath(ball), "which is what's in the preview");
    f.undo->stack(f.stage)->undo();
    settle();
    CHECK(preview->scenePrim() == ball && stage->scenePrim() == ball, "and back: %s", preview->scenePrim().GetText());

    // Choosing a shape goes back to one, on its lights as ever.
    preview->setShapeName(usdcc::usd::kDefaultPreviewShape);
    CHECK(preview->scenePrim().IsEmpty() && stage->scenePrim().IsEmpty() && preview->hasShapeCamera(), "a shape again");
    CHECK(preview->useSceneLights() && preview->viewport()->time() == UsdTimeCode::Default(), "lit by its lights, at no time of the scene's");
}

USDCC_TEST(material_editor_preview_fills_in_uv_sets) {
    Fixture f;
    f.stages.setSelectedPaths(f.stage, {kSurface});
    settle();
    usdcc::usd::ShadingPreviewWidget* preview = f.panel->preview();
    const auto uvSets = [preview]() {
        QMenu menu;
        preview->populateOptionsMenu(&menu);
        auto* action = menu.findChild<QAction*>("previewUvSets");
        return action ? action->text() : QString();
    };
    CHECK(uvSets().isEmpty(), "the material reads st, which the shape has: %s", qPrintable(uvSets()));
    f.stage->usdStage()->GetAttributeAtPath(kMaps.AppendChild(TfToken("UV")).AppendProperty(TfToken("inputs:varname"))).Set(std::string("uv1"));
    settle();
    CHECK(uvSets() == QString::fromUtf8("UV sets: uv1 \xE2\x86\x92 st"), "an edit to its reader is followed: %s", qPrintable(uvSets()));
    CHECK(preview->problem().isEmpty(), "and nothing's missing: %s", qPrintable(preview->problem()));

    // A prim of the scene has no such set, and says so.
    preview->setScenePrim(SdfPath("/World/WoodBall"));
    CHECK(uvSets().isEmpty() && preview->problem().contains("WoodBall") && preview->problem().contains("uv1"), "on a prim of the scene: %s",
          qPrintable(preview->problem()));
}

USDCC_TEST(material_editor_preview_stays_square) {
    Fixture f;
    f.stages.setSelectedPaths(f.stage, {kSurface});
    settle();
    auto* side = f.panel->findChild<QSplitter*>("materialEditorSide");
    auto* split = qobject_cast<QSplitter*>(side ? side->parentWidget() : nullptr);
    auto* picture = f.panel->preview()->findChild<QStackedWidget*>();
    CHECK(side && split && picture, "the pane on the right, its splitter and the preview's picture");
    if (!side || !split || !picture) return;
    CHECK(!side->handle(1)->isEnabled(), "the handle between the preview and the Parameters doesn't move");

    const auto square = [picture]() { return std::abs(picture->width() - picture->height()) <= 1; };
    CHECK(square(), "the picture starts square: %d x %d", picture->width(), picture->height());
    const auto widen = [&](int width) {
        const QList<int> sizes = split->sizes();
        split->setSizes({sizes.value(0), sizes.value(1) + sizes.value(2) - width, width});
        settle();
    };
    widen(420);
    CHECK(side->width() >= 400 && square(), "and stays square as the pane widens: %d x %d", picture->width(), picture->height());
    widen(260);
    CHECK(square(), "or narrows: %d x %d", picture->width(), picture->height());

    // Wider than the pane is tall: the Parameters keep some room.
    f.window.resize(1100, 420);
    settle();
    widen(420);
    CHECK(f.panel->parameters()->height() >= 110 && picture->width() > picture->height(),
          "a short pane keeps the Parameters, so the picture is wider: %d x %d, Parameters %d", picture->width(), picture->height(),
          f.panel->parameters()->height());

    // Alone, the preview fills the pane and its picture stays square at the top.
    f.window.resize(1100, 800);
    settle();
    widen(300);
    f.panel->setParametersShown(false);
    settle();
    CHECK(square() && f.panel->preview()->height() == side->height() && picture->y() < f.panel->preview()->height() / 4,
          "alone, still square, at the top: %d x %d at %d in %d", picture->width(), picture->height(), picture->y(), side->height());
}

USDCC_TEST(material_editor_preview_toolbar_and_camera) {
    Fixture f;
    f.stages.setSelectedPaths(f.stage, {kSurface});
    settle();
    usdcc::usd::ShadingPreviewWidget* preview = f.panel->preview();

    // Pause shows what a click does: pause while it renders, play while it's paused.
    auto* pause = preview->findChild<QToolButton*>("previewPause");
    CHECK(pause && pause->text() == "Pause", "a pause button: %s", pause ? qPrintable(pause->text()) : "none");
    pause->click();
    CHECK(preview->isPaused() && pause->text() == "Play", "a click pauses it, and it turns to play");
    pause->click();
    CHECK(!preview->isPaused() && pause->text() == "Pause", "and back");
    CHECK(preview->findChild<QToolButton*>("previewMore"), "the rest is behind a ... button");

    const auto menuOf = [preview]() {
        auto* menu = new QMenu();
        preview->populateOptionsMenu(menu);
        return std::unique_ptr<QMenu>(menu);
    };
    const auto find = [](QMenu* menu, const QString& text) -> QAction* {
        for (QAction* action : menu->actions()) {
            if (action->text() == text || (action->menu() && action->text().startsWith(text))) return action;
        }
        return nullptr;
    };
    // A new preview is on the Standard USD Shader Ball: a set with a camera and lights of its own.
    {
        const auto menu = menuOf();
        CHECK(find(menu.get(), "Shape: Standard USD Shader Ball") && find(menu.get(), "Light: Scene lights"),
              "the default shape, lit by its own lights");
        CHECK(preview->hasShapeCamera() && menu->findChild<QAction*>("previewResetView"), "Reset View: it has a camera");
        QAction* use = menu->findChild<QAction*>("previewSceneLights");
        CHECK(preview->shapeHasLights() && use && use->isChecked(), "and Use scene lights, checked");
    }

    // The plain Shader Ball has neither.
    preview->setShapeName("Shader Ball");
    {
        const auto menu = menuOf();
        QAction* node = find(menu.get(), "Selected Node");
        CHECK(find(menu.get(), "Material") && find(menu.get(), "Material")->isChecked() && node, "what's shown");
        CHECK(find(menu.get(), "Shape: Shader Ball") && find(menu.get(), "Light: studio_wizja_02_1k"), "the shape and the light, as submenus");
        CHECK(!menu->findChild<QAction*>("previewResetView"), "no Reset View: the Shader Ball has no camera");
        CHECK(!menu->findChild<QAction*>("previewSceneLights"), "nor Use scene lights: it has no lights");
        node->trigger();
        CHECK(preview->subject() == usdcc::usd::ShadingPreviewWidget::Subject::SelectedNode, "the menu picks what's shown");
        preview->setSubject(usdcc::usd::ShadingPreviewWidget::Subject::Material);
    }

    // A right-click on the picture opens the same menu there.
    {
        QStringList seen;
        auto* poll = new QTimer(qApp);
        poll->setInterval(5);
        QObject::connect(poll, &QTimer::timeout, qApp, [poll, &seen]() {
            auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!popup) return;
            poll->stop();
            poll->deleteLater();
            for (QAction* action : popup->actions()) seen << action->text();
            popup->close();
        });
        poll->start();
        const QPointF at(20, 20);
        QMouseEvent release(QEvent::MouseButtonRelease, at, preview->viewport()->mapToGlobal(at), Qt::RightButton, Qt::NoButton,
                            Qt::NoModifier);
        QCoreApplication::sendEvent(preview->viewport(), &release);
        CHECK(seen.contains("Selected Node") && seen.contains("Shape: Shader Ball") && seen.contains("Light: studio_wizja_02_1k"),
              "a right-click on the preview opens its menu: %s", qPrintable(seen.join(", ")));
    }

    // A shape with a camera: the preview looks through it, and Reset View goes back to it.
    QTemporaryDir shapes;
    QFile file(shapes.filePath("Camera Ball.usda"));
    CHECK(file.open(QIODevice::WriteOnly), "a shape file to write");
    file.write(R"(#usda 1.0
(
    defaultPrim = "Shape"
    metersPerUnit = 1
    upAxis = "Y"
)

def Xform "Shape"
{
    def Sphere "Ball" {}
    def SphereLight "Lamp" {}
    def Camera "Camera"
    {
        float focalLength = 50
        float verticalAperture = 24
        double3 xformOp:translate = (0, 0, 6)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
}
)");
    file.close();
    usdcc::usd::defineMaterialPreviewSettings();
    usdcc::core::Settings::instance().setValue(usdcc::usd::kPreviewShapeFoldersKey, shapes.path().toStdString());
    preview->setShapeName("Camera Ball");
    CHECK(preview->shapeName() == "Camera Ball" && preview->hasShapeCamera(), "a shape with a camera: %s", qPrintable(preview->problem()));
    usdcc::usd::HydraViewportWindow* viewport = preview->viewport();
    CHECK(std::abs(viewport->fieldOfView() - 2.0 * GfRadiansToDegrees(std::atan(12.0 / 50.0))) < 1e-3, "through its lens: %f",
          viewport->fieldOfView());
    const auto looksThroughIt = [viewport]() {
        const auto state = viewport->cameraState();
        const auto axes = usdcc::usd::orbitCameraAxes(state.target, state.distance, state.yaw, state.pitch);
        return GfIsClose(axes.eye, GfVec3d(0, 0, 6), 1e-6) && GfIsClose(axes.forward, GfVec3d(0, 0, -1), 1e-6);
    };
    CHECK(looksThroughIt(), "from where it is");
    auto moved = viewport->cameraState();
    moved.yaw += 60;
    viewport->setCameraState(moved);
    CHECK(!looksThroughIt(), "orbiting moves away");
    {
        const auto menu = menuOf();
        QAction* reset = menu->findChild<QAction*>("previewResetView");
        CHECK(reset, "the menu has Reset View");
        if (reset) reset->trigger();
    }
    CHECK(looksThroughIt(), "which looks through the camera again");

    // Its light: a shape with lights starts on them, which switches the dome and key light off,
    // and the HDRI's options.
    const UsdStageRefPtr previewStage = preview->previewStage()->stage();
    const SdfPath dome = usdcc::usd::ShadingPreviewStage::root().AppendChild(TfToken("Env"));
    CHECK(preview->shapeHasLights() && preview->useSceneLights() && !previewStage->GetPrimAtPath(dome).IsActive(),
          "a shape with a light starts on its lights, the dome off");
    {
        const auto menu = menuOf();
        QAction* use = menu->findChild<QAction*>("previewSceneLights");
        CHECK(use && use->isCheckable() && use->isChecked() && use->text() == "Use scene lights", "the Light menu says so, checked");
        if (use) use->trigger();
    }
    CHECK(!preview->useSceneLights() && previewStage->GetPrimAtPath(dome).IsActive(), "unchecking it brings the dome back");
    CHECK(!preview->saveState().value("sceneLights").toBool(), "kept with the panel's state");
    preview->setStage(nullptr);
    preview->setStage(f.stage);
    CHECK(!preview->useSceneLights(), "the same shape on a new stage keeps the choice");
    preview->setUseSceneLights(true);
    {
        const auto menu = menuOf();
        QAction* light = find(menu.get(), "Light: Scene lights");
        CHECK(light, "the menu says so");
        int enabled = 0;
        for (QAction* action : light ? light->menu()->actions() : QList<QAction*>()) {
            if (!action->isSeparator() && action->objectName() != "previewSceneLights" && action->isEnabled()) ++enabled;
        }
        auto* widgets = light ? light->menu()->findChild<QSlider*>("previewHdriRotation") : nullptr;
        CHECK(light && enabled == 0 && widgets && !widgets->isEnabled(), "and the HDRI's options are disabled: %d enabled", enabled);
    }
    CHECK(preview->saveState().value("sceneLights").toBool(), "kept with the panel's state");

    preview->setShapeName("Shader Ball");
    CHECK(!preview->hasShapeCamera() && viewport->fieldOfView() == usdcc::usd::HydraViewportWindow::verticalFieldOfView(),
          "a shape without one goes back to the usual lens");
    const UsdStageRefPtr shownStage = preview->previewStage()->stage();
    CHECK(!preview->shapeHasLights() && shownStage->GetPrimAtPath(dome).IsActive(), "and one without lights to the dome");

    // Unchecked, then another shape and back: a lit shape starts on its lights again.
    preview->setShapeName("Camera Ball");
    preview->setUseSceneLights(false);
    preview->setShapeName("Shader Ball");
    preview->setShapeName("Camera Ball");
    CHECK(preview->useSceneLights(), "choosing a lit shape again turns its lights on");

    // A session keeps what it saved, though the shape has lights.
    preview->setUseSceneLights(false);
    const QJsonObject state = preview->saveState();
    usdcc::usd::ShadingPreviewWidget restored;
    restored.setStage(f.stage);
    restored.restoreState(state);
    CHECK(restored.shapeName() == "Camera Ball" && restored.shapeHasLights() && !restored.useSceneLights(),
          "a restored panel keeps its choice");
}

// A live change of the scene's units scales the shape, and the view with it: the same picture.
USDCC_TEST(material_editor_preview_view_follows_the_units) {
    Fixture f;
    f.stages.setSelectedPaths(f.stage, {kSurface});
    settle();
    usdcc::usd::ShadingPreviewWidget* preview = f.panel->preview();
    usdcc::usd::HydraViewportWindow* viewport = preview->viewport();
    const auto setUnits = [&f](double metersPerUnit) {
        f.stage->usdStage()->SetMetadata(TfToken("metersPerUnit"), metersPerUnit);
        settle();
    };
    // Where the shape is in the view: what the camera sees, whatever the units.
    struct Seen {
        GfVec3d middle{};  // of the shape, along the camera's axes, in distances to the target
        double size = 0;
    };
    const auto seen = [preview, viewport]() {
        const auto state = viewport->cameraState();
        const auto axes = usdcc::usd::orbitCameraAxes(state.target, state.distance, state.yaw, state.pitch);
        const GfRange3d bounds = preview->previewStage()->shapeBounds();
        const GfVec3d offset = (bounds.GetMidpoint() - axes.eye) / state.distance;
        return Seen{GfVec3d(GfDot(offset, axes.right), GfDot(offset, axes.up), GfDot(offset, axes.forward)),
                    bounds.GetSize().GetLength() / state.distance};
    };
    const auto same = [](const Seen& a, const Seen& b) {
        return GfIsClose(a.middle, b.middle, 1e-4) && std::abs(a.size - b.size) < 1e-4 * b.size;
    };

    // One with a camera, one without.
    for (const char* shape : {"Standard USD Shader Ball", "Sphere"}) {
        setUnits(1.0);
        preview->setShapeName(shape);
        CHECK(preview->shapeName() == shape, "the shape: %s", qPrintable(preview->problem()));
        // As it was framed, then turned and moved by the user.
        for (const bool turned : {false, true}) {
            if (turned) {
                auto state = viewport->cameraState();
                state.yaw += 40;
                state.pitch += 10;
                state.distance *= 0.7;
                state.target += GfVec3d(0.1, 0.2, -0.1) * state.distance;
                viewport->setCameraState(state);
            }
            const auto before = viewport->cameraState();
            const Seen picture = seen();
            CHECK(picture.size > 0.1, "%s is a size to see: %f", shape, picture.size);
            setUnits(0.01);
            auto state = viewport->cameraState();
            CHECK(std::abs(state.distance / before.distance - 100.0) < 1e-3, "%s, in centimetres: %f from %f", shape,
                  state.distance, before.distance);
            CHECK(same(seen(), picture) && state.yaw == before.yaw && state.pitch == before.pitch, "the same picture of %s", shape);
            setUnits(1.0);
            state = viewport->cameraState();
            CHECK(same(seen(), picture) && std::abs(state.distance / before.distance - 1.0) < 1e-9 &&
                      GfIsClose(state.target, before.target, 1e-9),
                  "and back: %f", state.distance);
        }
    }

    // Any other change leaves the view alone.
    const auto before = viewport->cameraState();
    f.stage->usdStage()->SetMetadata(TfToken("upAxis"), TfToken("Z"));
    f.stage->usdStage()->DefinePrim(SdfPath("/World/New"));
    settle();
    const auto after = viewport->cameraState();
    CHECK(after.target == before.target && after.distance == before.distance && after.yaw == before.yaw && after.pitch == before.pitch,
          "another edit keeps the view");
}
