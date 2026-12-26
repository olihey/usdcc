// The other places a file can be dropped (docs/done/FILE_DROP.md §2): a widget made to take
// files, the Attribute Editor's Composition section and its file fields, the Layer
// Editor's tree, and a viewport with no stage. Runs in usdcc_ui_tests (Qt's offscreen
// platform), with the events a drag sends and no drag of the system's.
#include "test_harness.h"

#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/category_section.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/attributes_view_panel.h"
#include "usdcc/usd/file_drop.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/layer_editor_view_panel.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/payload.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <QApplication>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QMimeData>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QUndoStack>
#include <QUrl>

#include <fstream>
#include <memory>
#include <string>
#include <vector>

using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
namespace file_drop = usdcc::usd::file_drop;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
void settle() {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 60) QApplication::processEvents();
}

void writeText(const QString& file, const char* text) {
    std::ofstream out(file.toStdString());
    out << text;
}

const Qt::DropActions kOffered = Qt::CopyAction | Qt::MoveAction;

// What a drag over `widget` at `at` is answered with: the action, or IgnoreAction when
// the widget doesn't take it.
Qt::DropAction dragOver(QWidget* widget, const QMimeData& mime, const QPoint& at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QDragEnterEvent enter(at, kOffered, &mime, Qt::LeftButton, modifiers);
    QCoreApplication::sendEvent(widget, &enter);
    QDragMoveEvent move(at, kOffered, &mime, Qt::LeftButton, modifiers);
    QCoreApplication::sendEvent(widget, &move);
    return move.isAccepted() ? move.dropAction() : Qt::IgnoreAction;
}

// The same, and then the drop. True when the drop was taken as a copy.
bool dropOn(QWidget* widget, const QMimeData& mime, const QPoint& at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    if (dragOver(widget, mime, at, modifiers) == Qt::IgnoreAction) return false;
    QDropEvent drop(at, kOffered, &mime, Qt::LeftButton, modifiers);
    QCoreApplication::sendEvent(widget, &drop);
    settle();
    return drop.isAccepted() && drop.dropAction() == Qt::CopyAction;
}

QMimeData* filesOf(QMimeData& mime, const QStringList& files) {
    QList<QUrl> urls;
    for (const QString& file : files) urls << QUrl::fromLocalFile(file);
    mime.setUrls(urls);
    return &mime;
}
}  // namespace

USDCC_TEST(file_drop_on_a_widget) {
    QWidget widget;
    QString refusal;
    std::vector<std::string> got;
    Qt::KeyboardModifiers held;
    file_drop::WidgetDrop handler;
    handler.whyNot = [&refusal](const std::vector<std::string>&, Qt::KeyboardModifiers) { return refusal; };
    handler.dropped = [&got, &held](const std::vector<std::string>& files, Qt::KeyboardModifiers modifiers) {
        got = files;
        held = modifiers;
    };
    file_drop::acceptFiles(&widget, handler);
    CHECK(widget.acceptDrops(), "the widget takes drops");

    QMimeData files;
    filesOf(files, {QStringLiteral("/tmp/chair.usda"), QStringLiteral("/tmp/table.usda")});
    CHECK(dragOver(&widget, files, QPoint(5, 5)) == Qt::CopyAction, "files are a copy, whatever the drag offers");
    CHECK(dropOn(&widget, files, QPoint(5, 5), Qt::ShiftModifier), "the drop is taken");
    CHECK(got.size() == 2 && got[0] == "/tmp/chair.usda" && held.testFlag(Qt::ShiftModifier), "with its files and keys: %zu", got.size());

    // Refused: the drag is answered, so nothing behind the widget takes it, with no action.
    got.clear();
    refusal = QStringLiteral("Not here");
    CHECK(dragOver(&widget, files, QPoint(5, 5)) == Qt::IgnoreAction, "a refused drag has no action");
    QDropEvent refused(QPoint(5, 5), kOffered, &files, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&widget, &refused);
    CHECK(got.empty(), "and its drop does nothing");

    // What isn't files is the widget's own business.
    refusal.clear();
    QMimeData text;
    text.setText(QStringLiteral("chair"));
    QDragEnterEvent enter(QPoint(5, 5), kOffered, &text, Qt::LeftButton, Qt::NoModifier);
    enter.ignore();
    QCoreApplication::sendEvent(&widget, &enter);
    CHECK(!enter.isAccepted(), "text is left to the widget");
}

USDCC_TEST(composition_section_and_file_field_take_dropped_files) {
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()), settings.filePath(QStringLiteral("ui.ini")));
    QTemporaryDir dir;
    writeText(dir.filePath(QStringLiteral("chair.usda")), "#usda 1.0\n(\n    defaultPrim = \"Chair\"\n)\n\ndef Xform \"Chair\"\n{\n}\n");
    writeText(dir.filePath(QStringLiteral("table.usda")), "#usda 1.0\n(\n    defaultPrim = \"Table\"\n)\n\ndef Xform \"Table\"\n{\n}\n");
    writeText(dir.filePath(QStringLiteral("wood.png")), "not really a picture");
    writeText(dir.filePath(QStringLiteral("shot.usda")),
              "#usda 1.0\n\ndef Xform \"Set\"\n{\n}\n\ndef Shader \"Tex\"\n{\n    uniform token info:id = \"UsdUVTexture\"\n"
              "    asset inputs:file = @./old.png@\n}\n");
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr stage = stages.openStage(dir.filePath(QStringLiteral("shot.usda")).toStdString());
    CHECK(stage, "the stage opens");
    if (!stage) return;
    const UsdStageRefPtr& usd = stage->usdStage();
    QUndoStack* stack = undo->stack(stage);

    usdcc::usd::AttributesViewPanel panel(&stages, stage, undo, QStringLiteral("Attributes"));
    panel.resize(500, 800);
    panel.show();
    stages.setSelectedPaths(stage, {SdfPath("/Set")});
    settle();
    auto section = [&panel]() -> usdcc::ui::CategorySection* {
        for (usdcc::ui::CategorySection* candidate : panel.findChildren<usdcc::ui::CategorySection*>()) {
            if (candidate->key() == QStringLiteral("composition")) return candidate;
        }
        return nullptr;
    };
    CHECK(section(), "a Composition section, with no arc yet");
    if (!section()) return;
    const SdfPrimSpecHandle spec = usd->GetRootLayer()->GetPrimAtPath(SdfPath("/Set"));

    // A file on the section: a reference on the prim shown.
    QMimeData chair;
    filesOf(chair, {dir.filePath(QStringLiteral("chair.usda"))});
    CHECK(dropOn(section(), chair, QPoint(10, 5)), "the section takes a file");
    CHECK(spec->GetReferenceList().GetPrependedItems().size() == 1 &&
              SdfReference(spec->GetReferenceList().GetPrependedItems()[0]).GetAssetPath() == "./chair.usda",
          "a reference, relative to the layer");
    CHECK(stack->undoText() == "Add Reference to Set", "one step: [%s]", qPrintable(stack->undoText()));

    // With Shift: a payload. The section is a new one after the first drop.
    QMimeData table;
    filesOf(table, {dir.filePath(QStringLiteral("table.usda"))});
    CHECK(section() && dropOn(section(), table, QPoint(10, 5), Qt::ShiftModifier), "and another with Shift");
    CHECK(spec->GetPayloadList().GetPrependedItems().size() == 1 &&
              SdfPayload(spec->GetPayloadList().GetPrependedItems()[0]).GetAssetPath() == "./table.usda",
          "a payload");

    // What no arc can point at is refused, and nothing is authored.
    QMimeData picture;
    filesOf(picture, {dir.filePath(QStringLiteral("wood.png"))});
    const int steps = stack->index();
    CHECK(section() && dragOver(section(), picture, QPoint(10, 5)) == Qt::IgnoreAction, "an image is refused");
    CHECK(!dropOn(section(), picture, QPoint(10, 5)) && stack->index() == steps, "and its drop does nothing");

    // A file field: the path, as Browse writes it.
    stages.setSelectedPaths(stage, {SdfPath("/Tex")});
    settle();
    auto fileField = [&panel]() -> QLineEdit* {
        for (QLineEdit* edit : panel.findChildren<QLineEdit*>()) {
            if (edit->text() == QStringLiteral("./old.png")) return edit;
        }
        return nullptr;
    };
    QLineEdit* field = fileField();
    CHECK(field, "the texture's file field");
    if (!field) return;
    CHECK(dragOver(field, picture, QPoint(5, 5)) == Qt::CopyAction, "the field takes a file");
    QMimeData two;
    filesOf(two, {dir.filePath(QStringLiteral("wood.png")), dir.filePath(QStringLiteral("chair.usda"))});
    CHECK(dragOver(field, two, QPoint(5, 5)) == Qt::IgnoreAction, "but one at a time");
    CHECK(dropOn(field, picture, QPoint(5, 5)), "the drop is taken");
    SdfAssetPath value;
    usd->GetPrimAtPath(SdfPath("/Tex")).GetAttribute(TfToken("inputs:file")).Get(&value);
    CHECK(value.GetAssetPath() == "./wood.png", "the path is set, relative to the layer: %s", value.GetAssetPath().c_str());
    stack->undo();
    usd->GetPrimAtPath(SdfPath("/Tex")).GetAttribute(TfToken("inputs:file")).Get(&value);
    CHECK(value.GetAssetPath() == "./old.png", "and undone: %s", value.GetAssetPath().c_str());
}

USDCC_TEST(layer_editor_takes_dropped_files) {
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()), settings.filePath(QStringLiteral("ui.ini")));
    QTemporaryDir dir;
    for (const char* name : {"a.usda", "b.usda", "c.usda", "d.usda", "e.usda", "f.usda"}) writeText(dir.filePath(QString::fromUtf8(name)), "#usda 1.0\n");
    writeText(dir.filePath(QStringLiteral("shot.usda")), "#usda 1.0\n(\n    subLayers = [\n        @./a.usda@,\n        @./b.usda@\n    ]\n)\n");
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr stage = stages.openStage(dir.filePath(QStringLiteral("shot.usda")).toStdString());
    CHECK(stage, "the stage opens");
    if (!stage) return;
    const SdfLayerHandle root = stage->usdStage()->GetRootLayer();
    auto sublayers = [&root]() {
        std::string text;
        for (const std::string& path : root->GetSubLayerPaths()) text += (text.empty() ? "" : " ") + path.substr(2, 1);
        return text;
    };
    QUndoStack* stack = undo->stack(stage);

    usdcc::usd::LayerEditorViewPanel panel(&stages, stage, undo);
    panel.resize(500, 600);
    panel.show();
    settle();
    auto* tree = panel.findChild<QTreeWidget*>();
    CHECK(tree, "the panel has a tree");
    if (!tree) return;
    auto itemOf = [tree](const char* name) -> QTreeWidgetItem* {
        const QList<QTreeWidgetItem*> found = tree->findItems(QString::fromUtf8(name), Qt::MatchStartsWith | Qt::MatchRecursive, 0);
        return found.isEmpty() ? nullptr : found.front();
    };
    // In the row's top or bottom edge the indicator is above or below it; in its middle, on it.
    auto pointOf = [tree, &itemOf](const char* name, int part) {
        const QRect rect = tree->visualItemRect(itemOf(name));
        return QPoint(rect.left() + 40, part < 0 ? rect.top() + 1 : part > 0 ? rect.bottom() - 1
                                                                             : rect.center().y());
    };
    CHECK(itemOf("a.usda") && itemOf("b.usda") && itemOf("shot.usda"), "the root and its two sublayers");
    if (!itemOf("a.usda") || !itemOf("b.usda") || !itemOf("shot.usda")) return;
    auto file = [&dir](const char* name) { return dir.filePath(QString::fromUtf8(name)); };
    // The panel rebuilds its tree a moment after an edit: here at once, so the next drop
    // is on the rows as they are.
    auto dropAt = [&panel, tree](const QMimeData& mime, const QPoint& at) {
        const bool taken = dropOn(tree->viewport(), mime, at);
        panel.refresh();
        return taken;
    };

    // Between a and b.
    QMimeData c;
    filesOf(c, {file("c.usda")});
    CHECK(dropAt(c, pointOf("b.usda", -1)), "a file above b is taken");
    CHECK(sublayers() == "a c b", "between the two: %s", sublayers().c_str());
    CHECK(stack->undoText() == "Add c.usda", "one step: [%s]", qPrintable(stack->undoText()));

    // Two files below b: after it, in their order.
    QMimeData two;
    filesOf(two, {file("d.usda"), file("e.usda")});
    CHECK(dropAt(two, pointOf("b.usda", 1)), "two files below b");
    CHECK(sublayers() == "a c b d e", "after it, in their order: %s", sublayers().c_str());

    // On the empty space: the root layer's weakest.
    QMimeData f;
    filesOf(f, {file("f.usda")});
    CHECK(dropAt(f, QPoint(40, tree->viewport()->height() - 5)), "a file on the empty space");
    CHECK(sublayers() == "a c b d e f", "the weakest: %s", sublayers().c_str());
    stack->undo();
    panel.refresh();

    // On a layer: its strongest sublayer.
    CHECK(dropAt(f, pointOf("a.usda", 0)), "a file on a");
    const SdfLayerHandle a = SdfLayer::Find(file("a.usda").toStdString());
    CHECK(a && a->GetNumSubLayerPaths() == 1 && a->GetSubLayerPaths()[0] == "./f.usda", "a's sublayer");
    CHECK(sublayers() == "a c b d e", "and not the root's: %s", sublayers().c_str());

    // Beside the root layer there's no place, and a layer already in the stack isn't added twice.
    CHECK(dragOver(tree->viewport(), c, pointOf("shot.usda", -1)) == Qt::IgnoreAction, "above the root layer is refused");
    const int steps = stack->index();
    dropAt(c, pointOf("b.usda", -1));
    CHECK(sublayers() == "a c b d e" && stack->index() == steps, "c is there already: %s", sublayers().c_str());

    // The panel's own entry point, and the index it's given.
    stack->undo();  // f out of a
    panel.refresh();
    CHECK(panel.addLayerFiles({file("f.usda").toStdString()}, std::string(), 0) == 1 && sublayers() == "f a c b d e", "at the front: %s",
          sublayers().c_str());
}

USDCC_TEST(viewport_without_a_stage_opens_dropped_files) {
    QTemporaryDir dir;
    writeText(dir.filePath(QStringLiteral("chair.usda")), "#usda 1.0\n(\n    defaultPrim = \"Chair\"\n)\n\ndef Xform \"Chair\"\n{\n}\n");
    writeText(dir.filePath(QStringLiteral("wood.png")), "not really a picture");
    QTemporaryDir settings;
    const usdcc::ui::UiScaleController scale{*static_cast<QApplication*>(QCoreApplication::instance()), settings.filePath(QStringLiteral("ui.ini"))};
    StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto undo = std::make_shared<UndoManager>();
    auto panel = std::make_unique<usdcc::usd::ViewportViewPanel>(&stages, StageRefPtr(), toolSet, undo);
    usdcc::usd::HydraViewportWindow* window = panel->hydraWindow();
    window->setGeometry(0, 0, 400, 300);
    settle();
    std::vector<std::string> opened;
    usdcc::usd::setOpenStageHandler([&opened](const QString& path) { opened.push_back(path.toStdString()); });

    QMimeData chair;
    filesOf(chair, {dir.filePath(QStringLiteral("chair.usda"))});
    const QPoint at(100, 100);
    QDragEnterEvent enter(at, kOffered, &chair, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &enter);
    CHECK(enter.isAccepted() && enter.dropAction() == Qt::CopyAction, "a viewport with no stage takes a file");
    CHECK(window->hudInput().dropNote == "Open \"chair.usda\" as a stage" && !window->hudInput().dropRefused, "%s",
          qPrintable(window->hudInput().dropNote));
    QDropEvent drop(at, kOffered, &chair, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &drop);
    settle();
    CHECK(opened == std::vector<std::string>({dir.filePath(QStringLiteral("chair.usda")).toStdString()}), "and opens it: %zu", opened.size());

    // What no stage can be made of is refused.
    QMimeData picture;
    filesOf(picture, {dir.filePath(QStringLiteral("wood.png"))});
    QDragEnterEvent refused(at, kOffered, &picture, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &refused);
    CHECK(window->hudInput().dropRefused && window->hudInput().dropNote.contains("wood.png"), "%s", qPrintable(window->hudInput().dropNote));
    usdcc::usd::setOpenStageHandler({});
}
