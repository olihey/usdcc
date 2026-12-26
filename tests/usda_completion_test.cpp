// Completion while editing USDA (docs/in-progress/USDA_VIEW.md §11.4): the provider for each kind
// of place on text alone, then the popup and the indenting in the USDA panel's editor, driven
// by keys. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/ui/text_completer.h"
#include "usdcc/ui/text_view.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usda_completion.h"
#include "usdcc/usd/usda_view_panel.h"

#include <pxr/usd/usd/stage.h>

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>

#include <algorithm>
#include <memory>

using namespace usdcc::usd;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
// What's offered with the cursor at the end of the text's last line (or at `|` if it has one).
struct Offered {
    int start = -1;
    QStringList texts;
    bool has(const char* text) const { return texts.contains(QString::fromUtf8(text)); }
};

Offered offer(QString text, bool explicitly = true, const usda::CompletionSource* base = nullptr) {
    int line = 0;
    int column = 0;
    const int bar = text.indexOf(u'|');
    QStringList lines;
    if (bar >= 0) {
        text.remove(bar, 1);
        lines = text.split(u'\n');
        line = int(text.left(bar).count(u'\n'));
        column = bar - (text.lastIndexOf(u'\n', bar - 1) + 1);
    } else {
        lines = text.split(u'\n');
        line = int(lines.size()) - 1;
        column = int(lines.back().size());
    }
    usda::CompletionSource source = base ? *base : usda::CompletionSource();
    source.lineCount = int(lines.size());
    source.line = [lines](int i) { return lines.value(i); };
    const usda::CompletionResult result = usda::completions(source, line, column, explicitly);
    Offered offered;
    offered.start = result.start;
    for (const usda::CompletionItem& item : result.items) offered.texts.append(item.text);
    return offered;
}

bool waitFor(const std::function<bool()>& done, int timeoutMs = 3000) {
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        if (timer.elapsed() > timeoutMs) return false;
        QApplication::processEvents();
    }
    return true;
}
}  // namespace

USDCC_TEST(usda_completion) {
    // Prim types after a specifier; a name needs two characters unasked.
    Offered offered = offer(QStringLiteral("#usda 1.0\n\ndef Xf"));
    CHECK(offered.has("Xform") && offered.has("Mesh") && offered.start == 4, "prim types after def, from column 4 [%d]",
          offered.start);
    CHECK(offer(QStringLiteral("#usda 1.0\n\ndef X"), false).texts.isEmpty(), "one character typed: nothing yet");
    CHECK(offer(QStringLiteral("#usda 1.0\n\ndef Xf"), false).has("Xform"), "two: offered");
    CHECK(offer(QStringLiteral("#usda 1.0\n\nde")).has("def") && offer(QStringLiteral("#usda 1.0\n\nde")).has("class"),
          "the specifiers at the top level");

    // In a prim's body: keywords and types first, then the schema's and its APIs' properties.
    const QString mesh = QStringLiteral(
        "#usda 1.0\n"
        "def Mesh \"M\" (\n"
        "    prepend apiSchemas = [\"GeomModelAPI\"]\n"
        ")\n"
        "{\n");
    offered = offer(mesh + QStringLiteral("    flo"));
    CHECK(offered.has("float3") && offered.has("float3[]") && offered.has("uniform") && offered.has("def"),
          "value types and keywords at a statement's start");
    offered = offer(mesh + QStringLiteral("    point3f[] po"));
    CHECK(offered.has("points") && !offered.has("faceVertexCounts"), "a Mesh's point3f[] properties");
    CHECK(offer(mesh + QStringLiteral("    uniform token sub")).has("subdivisionScheme"), "uniform token: subdivisionScheme");
    offered = offer(mesh + QStringLiteral("    uniform token mod"));
    CHECK(offered.has("model:drawMode"), "an applied API's property: [%s]", qPrintable(offered.texts.join(u',')));
    CHECK(offer(mesh + QStringLiteral("    rel pro")).has("proxyPrim"), "a relationship");
    offered = offer(mesh + QStringLiteral("    token visibility = \""));
    CHECK(offered.has("inherited") && offered.has("invisible"), "a token's allowed tokens");
    offered = offer(mesh + QStringLiteral("    custom "));
    CHECK(offered.has("uniform") && offered.has("rel") && offered.has("double"), "after custom: a type");

    // A variant is more of its prim.
    offered = offer(QStringLiteral(
        "#usda 1.0\ndef Mesh \"M\" (\n    variantSets = \"look\"\n)\n{\n    variantSet \"look\" = {\n        \"red\" {\n"
        "            point3f[] po"));
    CHECK(offered.has("points"), "inside a variant: the prim's properties");

    // Metadata: the keys for that spot, and some values.
    offered = offer(QStringLiteral("#usda 1.0\n(\n    defa"));
    CHECK(offered.has("defaultPrim"), "the layer's metadata");
    offered = offer(QStringLiteral("#usda 1.0\ndef Xform \"W\" (\n    ki"));
    CHECK(offered.has("kind") && !offered.has("defaultPrim"), "a prim's metadata, not the layer's");
    CHECK(offer(QStringLiteral("#usda 1.0\ndef Xform \"W\" (\n    prepend ref")).has("references"), "after a list op");
    CHECK(offer(QStringLiteral("#usda 1.0\ndef Xform \"W\" (\n    kind = \"")).has("component"), "kind's values");
    CHECK(offer(QStringLiteral("#usda 1.0\ndef Xform \"W\"\n{\n    double x = 1 (\n        inter")).has("interpolation"),
          "a property's metadata");
    offered = offer(QStringLiteral("#usda 1.0\ndef Xform \"W\" (\n    prepend apiSchemas = [\"Coll"));
    CHECK(offered.has("CollectionAPI:") && offered.start == 27, "API schemas, a multiple-apply one with its colon [%d]",
          offered.start);

    // Paths and asset paths.
    usda::CompletionSource withPaths;
    withPaths.primPaths = []() { return std::vector<std::string>{"/World", "/World/Chair"}; };
    offered = offer(QStringLiteral("#usda 1.0\ndef Xform \"W\"\n{\n    rel r = </Wo"), true, &withPaths);
    CHECK(offered.has("/World/Chair") && offered.start == 13, "prim paths after <");
    QTemporaryDir folder;
    CHECK(QFile(folder.filePath(QStringLiteral("chair.usda"))).open(QIODevice::WriteOnly), "the test's file opens");
    QDir(folder.path()).mkdir(QStringLiteral("props"));
    usda::CompletionSource withFiles;
    withFiles.assetDirectory = folder.path();
    offered = offer(QStringLiteral("#usda 1.0\ndef Xform \"W\" (\n    references = @./"), true, &withFiles);
    CHECK(offered.has("./chair.usda") && offered.has("./props/"), "files and folders next to the layer: [%s]",
          qPrintable(offered.texts.join(u',')));

    // A schema library's schema.usda: usdGenSchema's customData keys.
    usda::CompletionSource schema;
    schema.schemaFile = true;
    const QString api = QStringLiteral("#usda 1.0\nclass \"StudioAPI\" (\n    customData = {\n");
    CHECK(offer(api + QStringLiteral("        tok"), true, &schema).has("token apiSchemaType"), "a typed key in customData");
    CHECK(offer(api + QStringLiteral("        token api"), true, &schema).has("apiSchemaType"), "the name after its type");
    CHECK(offer(api + QStringLiteral("        token apiSchemaType = \""), true, &schema).has("singleApply"), "its values");
    CHECK(!offer(api + QStringLiteral("        tok")).has("token apiSchemaType"), "not in other files");

    // Nothing in a comment or a doc string.
    CHECK(offer(QStringLiteral("#usda 1.0\n# def Xf")).texts.isEmpty(), "nothing in a comment");
    CHECK(offer(QStringLiteral("#usda 1.0\n(\n    doc = \"\"\"some\n    def Xf")).texts.isEmpty(), "nothing in a doc string");
    // A cursor mid-line: what's before it counts.
    CHECK(offer(QStringLiteral("#usda 1.0\n\ndef Xf| \"A\"")).has("Xform"), "the cursor mid-line");
}

USDCC_TEST(usda_completion_in_the_editor) {
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    UsdaViewPanel panel(&stages, stage);
    panel.setUndoManager(std::make_shared<UndoManager>());
    panel.resize(700, 500);
    panel.show();
    QApplication::processEvents();
    UsdaView* view = panel.view();
    CHECK(view->startEditing(), "editing the root layer");
    usdcc::ui::TextView* editor = view->editor();
    usdcc::ui::TextCompleter* completer = view->completer();
    editor->setFocus();
    QTextCursor cursor = editor->textCursor();
    cursor.movePosition(QTextCursor::End);
    editor->setTextCursor(cursor);

    // Typing opens it after two characters; Tab puts the choice in.
    QTest::keyClick(editor, Qt::Key_Return);
    QTest::keyClicks(editor, QStringLiteral("def Xf"));
    CHECK(waitFor([&] { return completer->isVisible(); }), "it opens as you type");
    CHECK(completer->currentText() == "Xform", "Xform first: [%s]", qPrintable(completer->currentText()));
    QTest::keyClick(editor, Qt::Key_Tab);
    CHECK(!completer->isVisible() && editor->textCursor().block().text() == "def Xform", "Tab puts it in: [%s]",
          qPrintable(editor->textCursor().block().text()));

    // Esc closes it, and Ctrl+Space opens it with nothing typed.
    QTest::keyClicks(editor, QStringLiteral(" \"A\""));
    QTest::keyClick(editor, Qt::Key_Return);
    QTest::keyClicks(editor, QStringLiteral("{"));
    QTest::keyClick(editor, Qt::Key_Return);
    CHECK(editor->textCursor().block().text() == "    ", "a new line after { is indented: [%s]",
          qPrintable(editor->textCursor().block().text()));
    QTest::keyClick(editor, Qt::Key_Space, Qt::ControlModifier);
    CHECK(waitFor([&] { return completer->isVisible(); }) && completer->shownTexts().contains("double3"),
          "Ctrl+Space: everything that fits");
    QTest::keyClick(editor, Qt::Key_Escape);
    CHECK(!completer->isVisible() && view->isEditing(), "Esc closes the list, not the editor");

    // Filtering as you type; the Xform's own properties after a type.
    QTest::keyClicks(editor, QStringLiteral("uniform token[] xformOpO"));
    CHECK(waitFor([&] { return completer->isVisible(); }) && completer->shownTexts() == QStringList{"xformOpOrder"},
          "filtered to what matches: [%s]", qPrintable(completer->shownTexts().join(u',')));
    QTest::keyClick(editor, Qt::Key_Return);
    CHECK(editor->textCursor().block().text() == "    uniform token[] xformOpOrder", "Enter puts it in");

    // A closer first on its line takes a level off.
    QTest::keyClick(editor, Qt::Key_Return);
    QTest::keyClicks(editor, QStringLiteral("}"));
    CHECK(editor->textCursor().block().text() == "}", "} outdents: [%s]", qPrintable(editor->textCursor().block().text()));
    CHECK(view->apply(), "and what was typed applies: %s", qPrintable(view->editError()));
    CHECK(stage->usdStage()->GetPrimAtPath(SdfPath("/A")).GetTypeName() == "Xform", "the prim is there");
    view->stopEditing();
}
