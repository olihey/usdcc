// The Schema Editor and Promote to Schema (docs/done/SCHEMAS.md §5, §6), driven
// through their widgets with the app's own Python: a library made with New
// Schema Library, a prim type and an API added in the form, the checks, a
// Generate off the UI thread, the library's states, Restart and Edit as Text
// through the app's hooks; then a prim's custom attributes made into an API.
#include "python_test_app.h"
#include "test_harness.h"
#include "trash_temp_dir.h"

#include "usdcc/scripting/python_runtime.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/promote_schema_dialog.h"
#include "usdcc/usd/schema_explorer_view_panel.h"
#include "usdcc/usd/schema_libraries.h"
#include "usdcc/usd/schema_library_editor.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usda_view_panel.h"
#include "usdcc/usd/value_type_picker.h"
#include "usdcc/ui/text_view.h"
#include "usdcc/ui/toolbar_height.h"

#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/relationship.h>
#include <pxr/usd/usd/stage.h>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextBrowser>
#include <QTreeWidget>

#include <algorithm>
#include <fstream>
#include <memory>
#include <sstream>

using usdcc::usd::SchemaExplorerViewPanel;
using usdcc::usd::SchemaInfo;
using usdcc::usd::SchemaLibraryEditor;
using usdcc::usd::ValueTypePicker;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
std::string readText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

bool waitFor(const std::function<bool()>& done, int ms) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 50);
    return done();
}

QString libraryState(QTreeWidget* tree, const QString& library) {
    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
        if ((*it)->data(0, Qt::UserRole + 3).toString() == library) return (*it)->text(1);
    }
    return {};
}

void setCell(QTableWidget* table, int row, int column, const QString& text) {
    if (QTableWidgetItem* item = table->item(row, column)) item->setText(text);
}
}  // namespace

USDCC_TEST(schema_editor) {
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    QTemporaryDir userPlugins(usdcc::test::trashableTempTemplate());  // Delete Library moves one to the trash
    usdcc::usd::SchemaLibraries::instance().configure({}, userPlugins.path().toStdString(), 1);

    usdcc::scripting::PythonRuntime& runtime = usdcc::test::pythonTestApp().python;
    int restarts = 0;
    QString editedText;
    QString editedClass;
    SchemaExplorerViewPanel* shown = nullptr;
    // Edit as Text as the app does it (main.cpp): a USDA panel on the file, editing at the class.
    std::unique_ptr<usdcc::usd::UsdaViewPanel> usdaPanel;
    usdcc::usd::StageManager* usdaStages = nullptr;
    usdcc::usd::SchemaEditorHooks hooks;
    hooks.python = {runtime.executable(), runtime.settings().paths, {}};
    hooks.restart = [&restarts]() {
        ++restarts;
        return true;
    };
    hooks.editText = [&](const QString& path, const QString& className) {
        editedText = path;
        editedClass = className;
        if (!usdaPanel) usdaPanel = std::make_unique<usdcc::usd::UsdaViewPanel>(usdaStages, usdaStages->currentStage());
        usdcc::usd::UsdaViewPanel::Source source;
        source.kind = usdcc::usd::UsdaViewPanel::Source::Kind::File;
        source.identifier = path.toStdString();
        usdaPanel->setSource(source);
        usdaPanel->resize(700, 500);
        usdaPanel->show();
        usdaPanel->view()->startEditingAt(SdfPath::AbsoluteRootPath().AppendChild(TfToken(className.toStdString())));
    };
    hooks.showSchemasPanel = [&shown]() { return shown; };
    usdcc::usd::setSchemaEditorHooks(hooks);

    usdcc::usd::StageManager stages;
    usdaStages = &stages;
    auto undo = std::make_shared<usdcc::usd::UndoManager>();
    const usdcc::usd::StageRefPtr stage = stages.createStage();
    const UsdPrim thing = stage->usdStage()->DefinePrim(SdfPath("/Thing"), TfToken("Xform"));
    thing.CreateAttribute(TfToken("weight"), SdfValueTypeNames->Float, /*custom=*/true).Set(2.5f);
    thing.CreateAttribute(TfToken("grading:grade"), SdfValueTypeNames->Token, /*custom=*/true).Set(TfToken("a"));
    thing.CreateRelationship(TfToken("buddy"), /*custom=*/true);

    // The app's rule for toolbar heights (theme::apply() installs it).
    usdcc::ui::toolbar::installHeightRule(*static_cast<QApplication*>(QCoreApplication::instance()));
    SchemaExplorerViewPanel panel(&stages, stage, undo);
    shown = &panel;
    panel.resize(1100, 800);
    panel.show();
    SchemaLibraryEditor* editor = panel.editor();

    // New Schema Library: a plugin of its own, open in the editor.
    QString error;
    CHECK(!panel.newLibrary(QStringLiteral("9bad"), &error) && error.contains("valid name"), "a bad name is refused: %s",
          qPrintable(error));
    CHECK(panel.newLibrary(QStringLiteral("studioTest"), &error), "New Schema Library: %s", qPrintable(error));
    CHECK(panel.isEditing() && editor->library() == "studioTest" && editor->classList()->count() == 0, "it opens, empty");
    // Its Save, Generate and More as tall as the panel's toolbar controls.
    QApplication::processEvents();
    {
        const int height = usdcc::ui::UiScaleController::instance().pixels(usdcc::ui::toolbar::kControlHeight);
        QStringList wrong;
        for (QWidget* control : editor->findChildren<QWidget*>()) {
            if (!control->isVisible() || !usdcc::ui::toolbar::isToolbarControl(control)) continue;
            if (control->height() != height) wrong << control->metaObject()->className() + QStringLiteral(" ") + QString::number(control->height());
        }
        for (QWidget* control : panel.findChildren<QWidget*>()) {
            if (control->isVisible() && usdcc::ui::toolbar::isToolbarControl(control) && control->height() != height) {
                wrong << control->metaObject()->className() + QStringLiteral(" ") + QString::number(control->height());
            }
        }
        CHECK(wrong.isEmpty(), "the editor's buttons and the toolbar line up at %d: %s", height, qPrintable(wrong.join(", ")));
    }
    CHECK(QFile::exists(userPlugins.filePath(QStringLiteral("studioTest/usdcc-plugin.json"))) &&
              readText(userPlugins.filePath(QStringLiteral("studioTest/usdcc-plugin.json")).toStdString()).find("\"usd\": [\"usd\"]") != std::string::npos,
          "as a plugin with a usd folder");
    CHECK(libraryState(panel.tree(), "studioTest") == "not generated", "Schema Libraries lists it: [%s]",
          qPrintable(libraryState(panel.tree(), "studioTest")));
    CHECK(!panel.newLibrary(QStringLiteral("studioTest"), &error) && error.contains("already"), "not twice");

    // A prim type, through the form.
    editor->addClass(SchemaInfo::Kind::ConcreteTyped);
    CHECK(editor->currentClass() == "StudioTestThing", "named for the library: [%s]", qPrintable(editor->currentClass()));
    editor->nameEdit()->setText(QStringLiteral("StudioTestAsset"));
    Q_EMIT editor->nameEdit()->editingFinished();
    editor->baseCombo()->setEditText(QStringLiteral("Xformable"));
    editor->documentationEdit()->setPlainText(QStringLiteral("A test asset."));
    const int status = editor->addProperty(false);
    CHECK(status == 0 && editor->propertyTable()->item(0, 0)->text() == "studioTest:property", "a property in the library's namespace");
    setCell(editor->propertyTable(), 0, 0, QStringLiteral("studioTest:status"));
    {
        // The type as the Add Input dialog picks it: relationship, the common types, then a submenu per group.
        auto* picker = qobject_cast<ValueTypePicker*>(editor->propertyTable()->cellWidget(0, 1));
        CHECK(picker && picker->type() == "float" && picker->button()->text() == "float", "the type's picker, at float");
        if (!picker) return;
        QAction* relationship = nullptr;
        QAction* token = nullptr;
        QStringList groups;
        for (QAction* action : picker->menu()->actions()) {
            if (action->menu()) groups << action->text();
            if (action->data().toString() == "relationship") relationship = action;
            if (action->data().toString() == "token") token = action;
        }
        CHECK(relationship && picker->menu()->actions().front() == relationship, "relationship first");
        CHECK(groups.contains("Colors") && groups.contains("Matrices"), "a submenu per group: %s", qPrintable(groups.join(",")));
        picker->arrayCheck()->setChecked(true);
        CHECK(editor->definition().classes.front().properties[0].typeName == "float[]", "Array makes it float[]");
        if (relationship) relationship->trigger();
        CHECK(editor->definition().classes.front().properties[0].relationship && !picker->arrayCheck()->isEnabled() &&
                  !picker->arrayCheck()->isChecked(),
              "a relationship has no Array");
        if (token) token->trigger();
        CHECK(picker->arrayCheck()->isEnabled() && !picker->arrayCheck()->isChecked(), "a value type has it again");
        picker->setType(QStringLiteral("flaot[]"));
        CHECK(picker->type() == "flaot[]" && picker->button()->text() == "flaot" && !picker->button()->toolTip().isEmpty(),
              "a type USD doesn't know is kept as written, and says so");
        picker->setType(QStringLiteral("Vec3f"));
        CHECK(picker->type() == "float3", "a legacy alias is shown as USDA spells it: %s", qPrintable(picker->type()));
        if (token) token->trigger();
    }
    setCell(editor->propertyTable(), 0, 3, QStringLiteral("\"wip\""));
    setCell(editor->propertyTable(), 0, 4, QStringLiteral("wip, final"));
    const usdcc::usd::SchemaClassDef& asset = editor->definition().classes.front();
    CHECK(asset.name == "StudioTestAsset" && asset.base == "Xformable" && asset.documentation == "A test asset." &&
              asset.properties.size() == 1 && asset.properties[0].name == "studioTest:status" &&
              asset.properties[0].typeName == "token" && asset.properties[0].fallback == "\"wip\"" &&
              asset.properties[0].allowedTokens == std::vector<std::string>({"wip", "final"}),
          "the form writes the definition");
    CHECK(editor->isModified() && editor->statusLabel()->text().contains("not saved"), "and says it isn't saved");

    // The checks, as you type.
    setCell(editor->propertyTable(), 0, 3, QStringLiteral("\"done\""));
    CHECK(waitFor([&]() { return editor->issueList()->count() > 0; }, 2000) &&
              editor->issueList()->item(0)->text().contains("isn't one of its allowed tokens"),
          "an error shows");
    bool generatedOk = true;
    QObject::connect(editor, &SchemaLibraryEditor::generated, &panel, [&generatedOk](bool ok) { generatedOk = ok; });
    editor->generate(false);
    CHECK(!generatedOk && !editor->isGenerating() && editor->statusLabel()->text().contains("Fix the errors"),
          "Generate refuses it");
    setCell(editor->propertyTable(), 0, 3, QStringLiteral("\"wip\""));

    // An API, through the form too.
    editor->addClass(SchemaInfo::Kind::SingleApplyAPI);
    CHECK(editor->currentClass() == "StudioTestThingAPI" && !editor->baseCombo()->isVisible() && editor->canApplyEdit()->isVisible(),
          "an API's fields");
    editor->canApplyEdit()->setText(QStringLiteral("StudioTestAsset"));
    Q_EMIT editor->canApplyEdit()->editingFinished();
    editor->addProperty(true);
    CHECK(editor->definition().classes.back().properties.front().relationship &&
              editor->definition().classes.back().canOnlyApplyTo == std::vector<std::string>({"StudioTestAsset"}),
          "a relationship, and where it can apply");

    // Edit as Text saves first, then opens the file.
    QFile file(QString::fromStdString(usdcc::usd::SchemaLibraries::instance().find("studioTest")->source()));
    editor->findChild<QPushButton*>();  // (the buttons exist)
    editor->save(&error);
    CHECK(!editor->isModified() && readText(file.fileName().toStdString()).find("StudioTestThingAPI") != std::string::npos,
          "Save writes schema.usda");

    // Edit as Text (docs/in-progress/USDA_VIEW.md §11.3): a USDA panel editing schema.usda at the
    // class.
    QAction* editAsText = nullptr;
    for (QAction* action : editor->findChildren<QAction*>()) {
        if (action->text() == "Edit as Text") editAsText = action;
    }
    CHECK(editAsText != nullptr, "More > Edit as Text");
    if (editAsText) editAsText->trigger();
    CHECK(usdaPanel && usdaPanel->view()->isEditing() && usdaPanel->view()->savesToFile() &&
              editedText == file.fileName() && editedClass == "StudioTestThingAPI",
          "opens the file in a USDA panel, editing, at the class [%s]", qPrintable(editedClass));
    if (usdaPanel && usdaPanel->view()->isEditing()) {
        usdcc::usd::UsdaView* view = usdaPanel->view();
        const QTextBlock block = view->editor()->textCursor().block();
        CHECK(block.text().contains("StudioTestThingAPI"), "the cursor on its class: [%s]", qPrintable(block.text()));
        // Saved there: the form follows.
        QString text = view->editor()->toPlainText();
        CHECK(text.contains("A test asset."), "the class's documentation in the text");
        text.replace(QStringLiteral("A test asset."), QStringLiteral("Edited as text."));
        view->editor()->setPlainText(text);
        CHECK(view->apply(), "Save in the panel: %s", qPrintable(view->editError()));
        CHECK(waitFor([&]() { return editor->definition().classes.front().documentation == "Edited as text."; }, 3000),
              "the form reads it again");
        // Saved in the form: the panel, with no edits of its own, follows.
        editor->selectClass(QStringLiteral("StudioTestAsset"));
        editor->documentationEdit()->setPlainText(QStringLiteral("Edited in the form."));
        CHECK(editor->save(&error), "the form's Save: %s", qPrintable(error));
        CHECK(waitFor([&]() { return view->editor()->toPlainText().contains("Edited in the form."); }, 3000),
              "the panel's editor follows the form's Save");
        view->stopEditing();
    }
    // Left open on schema.usda, editing with a change not saved: Delete Library below has it let
    // go first (on Windows a watched file's folder can't be removed).
    if (usdaPanel && usdaPanel->view()->startEditing()) {
        QTextCursor end(usdaPanel->view()->editor()->document());
        end.movePosition(QTextCursor::End);
        end.insertText(QStringLiteral("\n# not saved\n"));
    }

    // Generate: off the UI thread, then the library waits for a restart.
    generatedOk = false;
    editor->generate(false);
    CHECK(editor->isGenerating() && editor->statusLabel()->text().contains("Generating"), "Generate runs in the background");
    CHECK(waitFor([&]() { return !editor->isGenerating(); }, 180000), "and finishes");
    CHECK(generatedOk && editor->lastResult().ok, "generated: %s", editor->lastResult().error.c_str());
    const std::vector<std::string>& tried = editor->lastResult().tried;
    CHECK(std::find(tried.begin(), tried.end(), "StudioTestAsset") != tried.end() &&
              std::find(tried.begin(), tried.end(), "StudioTestThingAPI") != tried.end(),
          "both tried in a process of their own");
    CHECK(editor->statusLabel()->text().contains("next start") && editor->restartButton()->isVisible(),
          "it says so, and offers Restart");
    CHECK(libraryState(panel.tree(), "studioTest") == "restart to load", "Schema Libraries too: [%s]",
          qPrintable(libraryState(panel.tree(), "studioTest")));
    editor->restartButton()->click();
    CHECK(restarts == 1, "Restart asks the app");
    CHECK(usdcc::usd::schemaLibraryChanges(editor->definition()).empty(), "a library not loaded yet changes no file");

    // Promote to Schema: the prim's custom properties, their values the fallbacks.
    usdcc::usd::PromoteSchemaDialog dialog(stage->usdStage()->GetPrimAtPath(SdfPath("/Thing")), {QStringLiteral("weight"), QStringLiteral("grading:grade")});
    CHECK(dialog.propertyList()->topLevelItemCount() == 3, "every property no schema defines: [%d]",
          dialog.propertyList()->topLevelItemCount());
    std::vector<usdcc::usd::SchemaPropertyDef> chosen = dialog.chosen();
    CHECK(chosen.size() == 2 && chosen[0].name == "grading:grade" && chosen[0].fallback == "\"a\"" && chosen[1].name == "weight" &&
              chosen[1].typeName == "float" && chosen[1].fallback == "2.5",
          "the ticked ones, typed, with their values");
    dialog.setLibrary(QStringLiteral("studioTest"));
    dialog.setChosen({QStringLiteral("grading:grade")});
    CHECK(dialog.apiName() == "GradingAPI", "named for their namespace: [%s]", qPrintable(dialog.apiName()));
    dialog.setChosen({QStringLiteral("weight"), QStringLiteral("grading:grade")});
    dialog.setApiName(QStringLiteral("StudioTestGradeAPI"));
    CHECK(dialog.apply(&error), "Make Schema: %s", qPrintable(error));
    usdcc::usd::SchemaLibraryDef library;
    std::string why;
    usdcc::usd::readSchemaLibrary(usdcc::usd::SchemaLibraries::instance().find("studioTest")->source(), &library, &why);
    const auto grade = std::find_if(library.classes.begin(), library.classes.end(), [](const auto& c) { return c.name == "StudioTestGradeAPI"; });
    CHECK(grade != library.classes.end() && grade->kind == SchemaInfo::Kind::SingleApplyAPI && grade->properties.size() == 2 &&
              grade->properties[1].name == "weight" && grade->properties[1].fallback == "2.5",
          "an API in the library, names as they were");
    CHECK(waitFor([&]() { return editor->classList()->count() == 3; }, 5000), "the editor follows the file: [%d]",
          editor->classList()->count());

    // Generated, its fallback is the value.
    editor->generate(false);
    CHECK(waitFor([&]() { return !editor->isGenerating(); }, 180000) && editor->lastResult().ok, "generates: %s",
          editor->lastResult().error.c_str());
    const std::string generatedSchema = readText(usdcc::usd::generatedSchemaPath(usdcc::usd::SchemaLibraries::instance().find("studioTest")->usdFolder));
    CHECK(generatedSchema.find("float weight = 2.5") != std::string::npos, "its fallback in generatedSchema.usda");

    // Close.
    CHECK(panel.closeEditor() && !panel.isEditing(), "Close goes back to the details");
    CHECK(panel.selectLibrary(QStringLiteral("studioTest")) && panel.details()->toPlainText().contains("StudioTestGradeAPI"),
          "a library's details list its schemas");
    CHECK(panel.removedSchemas().empty(), "nothing of it is loaded, so nothing is removed");

    // The way back, in plain sight: the Close button, and choosing a schema in the tree.
    CHECK(panel.editLibrary(QStringLiteral("studioTest")) && !editor->closeButton()->isHidden(), "Close is a button");
    editor->closeButton()->click();
    CHECK(!panel.isEditing(), "which goes back to the details");
    CHECK(panel.editLibrary(QStringLiteral("studioTest")) && panel.selectLibrary(QStringLiteral("studioTest")) && panel.isEditing(),
          "choosing the library's own row keeps the editor");
    CHECK(panel.selectSchema(QStringLiteral("Mesh")) && !panel.isEditing() && panel.currentSchema() &&
              panel.currentSchema()->name == "Mesh" && panel.details()->toPlainText().contains("Mesh"),
          "choosing a schema leaves it for that schema's details");

    // Its last schema removed, it still generates: the plugin stays, with no types.
    CHECK(panel.editLibrary(QStringLiteral("studioTest")), "open again");
    while (editor->classList()->count() > 0) editor->removeCurrentClass();
    editor->generate(false);
    CHECK(waitFor([&]() { return !editor->isGenerating(); }, 180000) && editor->lastResult().ok && editor->lastResult().tried.empty(),
          "emptied, it generates: %s", editor->lastResult().error.c_str());
    const std::string emptied = readText(usdcc::usd::plugInfoPath(usdcc::usd::SchemaLibraries::instance().find("studioTest")->usdFolder));
    CHECK(emptied.find("StudioTestAsset") == std::string::npos && emptied.find("\"Name\": \"studioTest\"") != std::string::npos,
          "its plugInfo.json has no type left: %s", emptied.c_str());

    // Delete Library: the plugin New Schema Library made, whole, to the trash; the editor lets go.
    editor->addClass(SchemaInfo::Kind::SingleApplyAPI);
    CHECK(editor->isModified(), "with an edit not saved");
    CHECK(panel.deleteLibrary(QStringLiteral("studioTest"), &error), "Delete Library: %s", qPrintable(error));
    CHECK(usdaPanel && !usdaPanel->view()->isEditing() &&
              usdaPanel->view()->source().kind != usdcc::usd::UsdaViewPanel::Source::Kind::File &&
              usdaPanel->view()->watchedFiles().isEmpty(),
          "the USDA panel on its schema.usda let go: not editing, another source, nothing watched");
    CHECK(!panel.isEditing() && editor->library().isEmpty() && !editor->isModified(), "the editor is closed, its edit dropped");
    CHECK(!QFile::exists(userPlugins.filePath(QStringLiteral("studioTest"))), "the plugin's folder is gone");
    CHECK(libraryState(panel.tree(), "studioTest").isEmpty() && !usdcc::usd::SchemaLibraries::instance().find("studioTest"),
          "and Schema Libraries no longer lists it");
    CHECK(panel.newLibrary(QStringLiteral("studioTest"), &error) && panel.closeEditor(), "its name is free again: %s", qPrintable(error));
    usdcc::usd::setSchemaEditorHooks({});
}
