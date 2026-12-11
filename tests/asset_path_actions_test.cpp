// A resolver's commands where usdcc shows an asset path (docs/ASSET_PATH_ACTIONS.md §5, phase 1):
// a command on one scheme only, greyed out with its reason, a plugin's own submenu, the commands
// several paths share, a command added again replacing it, its confirm question, a failure
// reported and undone, and the path rewritten where it's written (the asset field, a sublayer,
// a file of the Dependencies panel, a reference) as one undo step. Runs in usdcc_ui_tests
// (offscreen).
#include "test_harness.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/asset_path_actions.h"
#include "usdcc/usd/dependencies_view_panel.h"
#include "usdcc/usd/layer_editor_view_panel.h"
#include "usdcc/usd/properties/attribute_binding.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/stage.h>

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QMenu>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUndoStack>

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace usdcc::usd;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {

void settle() {
    for (int i = 0; i < 5; ++i) QApplication::processEvents();
}

// root.usda: base.usda under it; /Crate references chair.usda and has a texture. base.usda
// references chair.usda too, so the file is named in two layers.
struct Fixture {
    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale{*static_cast<QApplication*>(QCoreApplication::instance()), dir.filePath(QStringLiteral("ui.ini"))};
    StageManager stages;
    std::shared_ptr<UndoManager> undo = std::make_shared<UndoManager>();
    StageRefPtr stage;

    Fixture() {
        QStandardPaths::setTestModeEnabled(true);
        write("chair.usda", "#usda 1.0\n(\n    defaultPrim = \"Chair\"\n)\ndef Xform \"Chair\"\n{\n}\n");
        write("chair2.usda", "#usda 1.0\n(\n    defaultPrim = \"Chair\"\n)\ndef Xform \"Chair\"\n{\n}\n");
        write("base.usda", "#usda 1.0\ndef \"Other\" (\n    prepend references = @./chair.usda@\n)\n{\n}\n");
        write("base2.usda", "#usda 1.0\n");
        write("tex.png", "");
        write("other.png", "");
        write("root.usda",
              "#usda 1.0\n(\n    subLayers = [@./base.usda@]\n)\n"
              "def Xform \"Crate\" (\n    prepend references = @./chair.usda@\n)\n{\n    asset tex = @./tex.png@\n}\n");
        stage = stages.openStage(dir.filePath(QStringLiteral("root.usda")).toStdString());
    }
    ~Fixture() {
        AssetPathActions::instance().clear();
        if (stage) stages.closeStage(stage);
    }
    void write(const char* name, const char* text) {
        QFile file(dir.filePath(QString::fromUtf8(name)));
        if (!file.open(QIODevice::WriteOnly)) return;
        file.write(text);
    }
    QUndoStack* history() const { return undo->stack(stage); }
    SdfLayerHandle root() const { return stage->usdStage()->GetRootLayer(); }
    SdfLayerHandle base() const { return SdfLayer::Find(dir.filePath(QStringLiteral("base.usda")).toStdString()); }
    std::string tex() const {
        SdfAssetPath value;
        stage->usdStage()->GetAttributeAtPath(SdfPath("/Crate.tex")).Get(&value);
        return value.GetAssetPath();
    }
};

AssetPathAction action(const std::string& id, const QString& label, std::function<void(const AssetPathContext&)> run,
                       std::vector<std::string> schemes = {}) {
    AssetPathAction made;
    made.id = id;
    made.label = label;
    made.run = std::move(run);
    made.schemes = std::move(schemes);
    return made;
}

QAction* actionNamed(QMenu& menu, const QString& id) {
    for (QAction* each : menu.findChildren<QAction*>()) {
        if (each->objectName() == id) return each;
    }
    return nullptr;
}

AssetPathContext contextOf(const std::string& path) {
    AssetPathContext context;
    context.assetPath = path;
    context.scheme = assetPathScheme(path);
    return context;
}

const LayerEntry* entryWritten(const std::vector<LayerEntry>& entries, const std::string& authored) {
    for (const LayerEntry& entry : entries) {
        if (entry.authoredPath == authored) return &entry;
        if (const LayerEntry* found = entryWritten(entry.children, authored)) return found;
    }
    return nullptr;
}

}  // namespace

USDCC_TEST(asset_path_actions_schemes_and_menus) {
    CHECK(assetPathScheme("webdav://studio/a.usd") == "webdav" && assetPathScheme("S3://bucket/a.usd") == "s3" &&
              assetPathScheme("https://host/a.usd") == "https",
          "a URI's scheme, lowercase");
    CHECK(assetPathScheme("C:/show/a.usd") == "file" && assetPathScheme("./a.usd") == "file" && assetPathScheme("/show/a.usd") == "file" &&
              assetPathScheme("bike.usdz[tex.png]") == "file",
          "a path on disk is a file's");
    CHECK(contextOf("webdav://studio/props/Crate.usd").name() == "Crate.usd" && contextOf("bike.usdz[maps/tex.png]").name() == "tex.png" &&
              contextOf("s3://bucket/a/b.usd?versionId=3").name() == "b.usd",
          "the name: %s", contextOf("bike.usdz[maps/tex.png]").name().c_str());

    Fixture f;  // clears the registry at its end
    AssetPathActions& actions = AssetPathActions::instance();
    actions.add(action("test.webdav", QStringLiteral("On WebDAV"), [](const AssetPathContext&) {}, {"WebDAV"}));
    AssetPathAction everywhere = action("test.everywhere", QStringLiteral("Tracker/Open in Tracker"), [](const AssetPathContext&) {});
    everywhere.disabled = [](const AssetPathContext& context) -> std::optional<QString> {
        if (context.scheme == "file") return QStringLiteral("Not on a local file");
        return std::nullopt;
    };
    actions.add(everywhere);
    AssetPathAction never = action("test.never", QStringLiteral("Never"), [](const AssetPathContext&) {});
    never.applies = [](const AssetPathContext&) { return false; };
    actions.add(never);

    QMenu local;
    local.addAction(QStringLiteral("Copy Path"));
    CHECK(addAssetPathActions(&local, contextOf("./tex.png")) == 1, "a local file: the command for every scheme only");
    CHECK(local.actions().size() == 3 && local.actions().at(1)->isSeparator(), "after a separator");
    QAction* tracker = actionNamed(local, "test.everywhere");
    CHECK(tracker && !tracker->isEnabled() && tracker->toolTip() == "Not on a local file", "greyed out, with its reason");
    CHECK(tracker && tracker->parent() != &local && local.actions().at(2)->text() == "Tracker", "\"Tracker/\" made a submenu");
    CHECK(!actionNamed(local, "test.webdav") && !actionNamed(local, "test.never"), "not another scheme's, nor one that doesn't apply");

    QMenu remote;
    CHECK(addAssetPathActions(&remote, contextOf("webdav://studio/a.usd")) == 2, "on WebDAV: both");
    CHECK(actionNamed(remote, "test.webdav") && actionNamed(remote, "test.everywhere")->isEnabled(), "enabled there");
    CHECK(remote.actions().isEmpty() || !remote.actions().front()->isSeparator(), "no separator in an empty menu");

    QMenu both;
    CHECK(addAssetPathActions(&both, std::vector<AssetPathContext>{contextOf("./tex.png"), contextOf("webdav://studio/a.usd")}) == 1 &&
              actionNamed(both, "test.everywhere") && !actionNamed(both, "test.webdav"),
          "several paths: what every one has");

    // A plugin reloaded: the same id again replaces it.
    const std::size_t count = actions.actions().size();
    actions.add(action("test.webdav", QStringLiteral("On WebDAV, again"), [](const AssetPathContext&) {}, {"webdav"}));
    CHECK(actions.actions().size() == count && actions.find("test.webdav")->label == "On WebDAV, again", "replaced, not added");
    CHECK(actions.remove("test.webdav") && !actions.find("test.webdav") && !actions.remove("test.webdav"), "and removed");

    // More than three of one plugin's: a submenu named after it.
    for (const char* id : {"a", "b", "c", "d"}) {
        AssetPathAction own = action(std::string("lib.") + id, QString::fromUtf8(id), [](const AssetPathContext&) {});
        own.owner = "lib";
        own.ownerName = QStringLiteral("Library");
        actions.add(own);
    }
    QMenu grouped;
    addAssetPathActions(&grouped, contextOf("webdav://studio/a.usd"));
    QAction* library = nullptr;
    for (QAction* each : grouped.actions()) {
        if (each->menu() && each->text() == "Library") library = each;
    }
    CHECK(library && library->menu()->actions().size() == 4, "the plugin's four in a submenu of their own");
}

USDCC_TEST(asset_path_actions_run_confirm_and_failure) {
    Fixture f;
    CHECK(f.stage, "the stage opens");
    if (!f.stage) return;
    LayerEditorViewPanel panel(&f.stages, f.stage, f.undo);
    panel.show();
    settle();
    const LayerEntry* base = entryWritten(panel.layers(), "./base.usda");
    CHECK(base, "base.usda is listed");
    if (!base) return;
    AssetPathContext context = panel.layerActionContext(*base);
    CHECK(context.site.kind == AssetPathSite::Kind::Sublayer && context.site.layer == f.root()->GetIdentifier() && context.canReplace() &&
              context.scheme == "file" && context.stage == f.stage->usdStage(),
          "a sublayer, written in the root layer");

    int runs = 0;
    AssetPathAction asked = action("test.asked", QStringLiteral("Swap..."), [&runs](const AssetPathContext&) { ++runs; });
    asked.confirm = QStringLiteral("Swap {name} for another?");
    QString question;
    context.askConfirm = [&question](const QString&, const QString& text) {
        question = text;
        return false;
    };
    CHECK(!runAssetPathAction(asked, {context}) && runs == 0 && question == "Swap base.usda for another?",
          "asked first; no, and it doesn't run: %s", qPrintable(question));
    context.askConfirm = [](const QString&, const QString&) { return true; };
    CHECK(runAssetPathAction(asked, {context}) && runs == 1, "yes, and it runs");

    // A failure: reported, and what it wrote undone, with no step left.
    QString reported;
    context.report = [&reported](const QString& title, const QString& message, bool failed) {
        if (failed) reported = title + ": " + message;
    };
    const int before = f.history()->count();
    AssetPathAction failing = action("test.failing", QStringLiteral("Swap and Fail"), [](const AssetPathContext& context) {
        context.replace("./base2.usda");
        throw std::runtime_error("the server said no");
    });
    CHECK(!runAssetPathAction(failing, {context}) && reported == "Swap and Fail: the server said no", "reported: %s", qPrintable(reported));
    CHECK(f.root()->GetSubLayerPaths()[0] == "./base.usda" && f.history()->count() == before, "what it wrote undone, no step");

    // The root layer is written nowhere: nothing to rewrite.
    const LayerEntry* root = nullptr;
    for (const LayerEntry& each : panel.layers()) {
        if (each.root) root = &each;
    }
    CHECK(root && !panel.layerActionContext(*root).canReplace() && panel.layerActionContext(*root).site.kind == AssetPathSite::Kind::None,
          "the root layer can't be rewritten");

    // Unsaved edits in it would be dropped with it: not then.
    f.base()->GetPrimAtPath(SdfPath("/Other"))->SetDocumentation("edited");
    panel.refresh();
    const LayerEntry* dirty = entryWritten(panel.layers(), "./base.usda");
    CHECK(dirty && dirty->dirty && !panel.layerActionContext(*dirty).canReplace(), "a sublayer with unsaved edits isn't rewritten");
}

USDCC_TEST(asset_path_actions_rewrite_a_sublayer) {
    Fixture f;
    if (!f.stage) return;
    LayerEditorViewPanel panel(&f.stages, f.stage, f.undo);
    panel.show();
    settle();
    const LayerEntry* base = entryWritten(panel.layers(), "./base.usda");
    if (!base) return;
    AssetPathContext context = panel.layerActionContext(*base);
    const int before = f.history()->count();
    AssetPathAction swap = action("test.swap", QStringLiteral("Use Base 2"), [](const AssetPathContext& context) {
        if (!context.replace("./base2.usda")) throw std::runtime_error("not replaced");
    });
    CHECK(runAssetPathAction(swap, {context}), "it runs");
    CHECK(f.root()->GetSubLayerPaths()[0] == "./base2.usda", "the sublayer's entry rewritten");
    CHECK(f.history()->count() == before + 1 && f.history()->undoText() == "Use Base 2", "one undo step: %s",
          qPrintable(f.history()->undoText()));
    f.history()->undo();
    CHECK(f.root()->GetSubLayerPaths()[0] == "./base.usda", "and undone");

    // Outside a command's run (a callback, later): a step of its own.
    CHECK(context.replace("./base2.usda") && f.history()->count() == before + 1 && f.history()->undoText().startsWith("Replace"),
          "replace() later is its own step: %s", qPrintable(f.history()->undoText()));
}

USDCC_TEST(asset_path_actions_rewrite_a_dependency) {
    Fixture f;
    if (!f.stage) return;
    DependenciesViewPanel panel(&f.stages, f.stage, f.undo);
    panel.setShowAssetAttributes(false);
    panel.show();
    panel.refresh();
    int chair = -1;
    for (int i = 0; i < int(panel.dependencies().size()); ++i) {
        if (panel.dependencies()[i].assetPath == "./chair.usda") chair = i;
    }
    CHECK(chair >= 0, "chair.usda is a dependency");
    if (chair < 0) return;
    const AssetPathContext context = panel.fileActionContext(chair);
    CHECK(context.site.kind == AssetPathSite::Kind::Dependency && context.site.layers.size() == 2 && context.canReplace(),
          "named in two layers: %zu", context.site.layers.size());
    const int before = f.history()->count();
    AssetPathAction swap = action("test.swap", QStringLiteral("Use Chair 2"),
                                  [](const AssetPathContext& context) { context.replace("./chair2.usda"); });
    CHECK(runAssetPathAction(swap, {context}), "it runs");
    const auto referenced = [](const SdfLayerHandle& layer, const char* prim) {
        const SdfPrimSpecHandle spec = layer ? layer->GetPrimAtPath(SdfPath(prim)) : SdfPrimSpecHandle();
        if (!spec) return std::string();
        const auto items = spec->GetReferenceList().GetPrependedItems();
        return items.empty() ? std::string() : SdfReference(items[0]).GetAssetPath();
    };
    CHECK(referenced(f.root(), "/Crate") == "./chair2.usda" && referenced(f.base(), "/Other") == "./chair2.usda",
          "every place that names it: %s, %s", referenced(f.root(), "/Crate").c_str(), referenced(f.base(), "/Other").c_str());
    CHECK(f.history()->count() == before + 1, "one undo step");
    f.history()->undo();
    CHECK(referenced(f.root(), "/Crate") == "./chair.usda" && referenced(f.base(), "/Other") == "./chair.usda", "both undone");

    // A reference by itself, as the Composition section rewrites one.
    CHECK(replaceArcAssetPath(f.root(), SdfPath("/Crate"), AssetPathSite::Kind::Reference, "prepended", "./chair.usda", SdfPath(),
                              SdfLayerOffset(), "./chair2.usda") &&
              referenced(f.root(), "/Crate") == "./chair2.usda" && referenced(f.base(), "/Other") == "./chair.usda",
          "one reference, the other layer's left alone");
    CHECK(!replaceArcAssetPath(f.root(), SdfPath("/Crate"), AssetPathSite::Kind::Payload, "prepended", "./chair2.usda", SdfPath(),
                               SdfLayerOffset(), "./x.usda"),
          "not a payload");
    CHECK(!replaceArcAssetPath(f.root(), SdfPath("/Crate"), AssetPathSite::Kind::Reference, "appended", "./chair2.usda", SdfPath(),
                               SdfLayerOffset(), "./x.usda"),
          "only in its own part of the list op");
}

USDCC_TEST(asset_path_actions_in_the_asset_field) {
    Fixture f;
    if (!f.stage) return;
    const UsdAttribute attribute = f.stage->usdStage()->GetAttributeAtPath(SdfPath("/Crate.tex"));
    properties::PropertyEditor* editor =
        properties::createPropertyEditor(attribute.GetTypeName(), properties::EditorHints::forAttribute(attribute));
    properties::AttributeBinding binding(attribute, editor, f.stage, f.undo.get());
    AssetPathContext seen;
    AssetPathAction swap = action("test.swap", QStringLiteral("Use Other Texture"), [&seen](const AssetPathContext& context) {
        seen = context;
        context.replace("./other.png");
    });
    AssetPathActions::instance().add(swap);

    auto* menu = editor->findChild<QMenu*>(QStringLiteral("assetPathMenu"));
    CHECK(menu, "the field's ⋯ menu");
    if (!menu) {
        delete editor;
        return;
    }
    Q_EMIT menu->aboutToShow();
    QAction* entry = actionNamed(*menu, "test.swap");
    CHECK(entry && entry->isEnabled(), "has the command");
    const int before = f.history()->count();
    if (entry) entry->trigger();
    settle();  // it runs once the menu is gone
    CHECK(seen.site.kind == AssetPathSite::Kind::Attribute && seen.site.prim == SdfPath("/Crate") &&
              seen.site.property == SdfPath("/Crate.tex") && seen.stage == f.stage->usdStage() && seen.assetPath == "./tex.png",
          "it saw the attribute: %s", seen.site.property.GetText());
    CHECK(f.tex() == "./other.png" && f.history()->count() == before + 1, "rewritten as one undo step: %s", f.tex().c_str());
    f.history()->undo();
    CHECK(f.tex() == "./tex.png", "and undone");
    delete editor;
}
