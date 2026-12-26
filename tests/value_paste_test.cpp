// Copy and paste in the editors (docs/done/VALUE_CLIPBOARD.md §5 to §7): Copy Value and Paste Value
// in an Attribute Editor row's menu, with one undo step, a conversion named or picked from the
// submenu, colors of two color spaces, a key on an animated attribute and a shader input
// created by its first paste; Paste Connection; Copy Animation and Paste Animation; and the
// Array Editor, the Add Input dialog and a render settings form. Runs in usdcc_ui_tests
// (offscreen).
#include "test_harness.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/add_shade_input_dialog.h"
#include "usdcc/usd/anim_edit.h"
#include "usdcc/usd/attributes_view_panel.h"
#include "usdcc/usd/properties/array_editor_dialog.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/properties/property_row.h"
#include "usdcc/usd/properties/value_clipboard.h"
#include "usdcc/usd/render/render_settings_form.h"
#include "usdcc/usd/shade_connections.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/value_type_info.h"

#include <pxr/base/gf/color.h>
#include <pxr/base/gf/colorSpace.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/colorSpaceAPI.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/material.h>
#include <pxr/usd/usdShade/shader.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QElapsedTimer>
#include <QItemSelectionModel>
#include <QMenu>
#include <QStandardPaths>
#include <QTableView>
#include <QTemporaryDir>
#include <QUndoStack>

#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using usdcc::usd::AttributesViewPanel;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
using usdcc::usd::properties::CopiedProperty;
using usdcc::usd::properties::copiedProperty;
using usdcc::usd::properties::copyProperty;
using usdcc::usd::properties::PropertyRow;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
void settle() {
    QElapsedTimer timer;
    timer.start();
    for (int passes = 0; passes < 3 || timer.elapsed() < 60; ++passes) QApplication::processEvents();
}

// A stage with its undo stack, for a panel to show.
struct Fixture {
    Fixture()
        : scale(*static_cast<QApplication*>(QCoreApplication::instance()), settings.filePath(QStringLiteral("ui.ini"))),
          undo(std::make_shared<UndoManager>()),
          stage(stages.createStage()),
          stack(undo->stack(stage)) {
        QStandardPaths::setTestModeEnabled(true);
        QApplication::clipboard()->clear();
    }
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale;
    StageManager stages;
    std::shared_ptr<UndoManager> undo;
    StageRefPtr stage;
    QUndoStack* stack;

    std::string key() const { return stage->usdStage()->GetRootLayer()->GetIdentifier(); }
    void select(const char* path) {
        stages.setSelectedPaths(stage, {SdfPath(path)});
        settle();
    }
};

PropertyRow* rowFor(AttributesViewPanel& panel, const char* path) {
    for (auto* row : panel.findChildren<PropertyRow*>()) {
        if (row->propertyPath() == QLatin1String(path) && row->isVisibleTo(&panel)) return row;
    }
    return nullptr;
}

// The menu a right click on the row of `path` shows.
std::unique_ptr<QMenu> menuOf(AttributesViewPanel& panel, const char* path) {
    auto menu = std::make_unique<QMenu>();
    if (PropertyRow* row = rowFor(panel, path)) row->populateMenu(menu.get());
    return menu;
}

QAction* entry(QMenu& menu, const char* name) { return menu.findChild<QAction*>(QLatin1String(name)); }
QMenu* submenu(QMenu& menu, const char* name) { return menu.findChild<QMenu*>(QLatin1String(name)); }
QAction* entryStarting(QMenu* menu, const char* text) {
    if (!menu) return nullptr;
    for (QAction* action : menu->actions()) {
        if (action->text().startsWith(QLatin1String(text))) return action;
    }
    return nullptr;
}

// Picks the entry named `name` in that menu. False if it isn't there or is greyed.
bool pick(AttributesViewPanel& panel, const char* path, const char* name) {
    const std::unique_ptr<QMenu> menu = menuOf(panel, path);
    QAction* action = entry(*menu, name);
    if (!action || !action->isEnabled()) return false;
    action->trigger();
    settle();
    return true;
}

// Why the entry named `name` is greyed; "(enabled)" or "(missing)" when it isn't.
QString whyNot(AttributesViewPanel& panel, const char* path, const char* name) {
    const std::unique_ptr<QMenu> menu = menuOf(panel, path);
    const QAction* action = entry(*menu, name);
    if (!action) return QStringLiteral("(missing)");
    return action->isEnabled() ? QStringLiteral("(enabled)") : action->toolTip();
}

template <class T>
T valueOf(const UsdAttribute& attribute, UsdTimeCode time = UsdTimeCode::Default()) {
    T value{};
    attribute.Get(&value, time);
    return value;
}

void copyValue(const SdfValueTypeName& type, const VtValue& value) {
    CopiedProperty copy;
    copy.type = type;
    copy.value = value;
    copyProperty(copy);
}
}  // namespace

// Copy Value and Paste Value on attribute rows.
USDCC_TEST(value_paste_rows) {
    Fixture f;
    const UsdStageRefPtr& s = f.stage->usdStage();
    const UsdPrim prim = s->DefinePrim(SdfPath("/P"), TfToken("Scope"));
    const UsdAttribute a = prim.CreateAttribute(TfToken("a"), SdfValueTypeNames->Double);
    const UsdAttribute b = prim.CreateAttribute(TfToken("b"), SdfValueTypeNames->Double);
    const UsdAttribute n = prim.CreateAttribute(TfToken("n"), SdfValueTypeNames->Int);
    const UsdAttribute v = prim.CreateAttribute(TfToken("v"), SdfValueTypeNames->Float3);
    const UsdAttribute text = prim.CreateAttribute(TfToken("text"), SdfValueTypeNames->String);
    a.Set(1.5);
    b.Set(0.0);
    n.Set(3);
    v.Set(GfVec3f(1, 2, 3));
    text.Set(std::string("hello"));

    AttributesViewPanel panel(&f.stages, f.stage, f.undo, QStringLiteral("Attributes"));
    panel.resize(700, 900);
    panel.show();
    f.select("/P");
    CHECK(rowFor(panel, "/P.a") && rowFor(panel, "/P.b"), "the rows are there");
    if (!rowFor(panel, "/P.a") || !rowFor(panel, "/P.b")) return;

    // An empty clipboard: Copy Value, and a Paste Value that says why not.
    QApplication::clipboard()->clear();
    {
        const std::unique_ptr<QMenu> menu = menuOf(panel, "/P.b");
        CHECK(entry(*menu, "copyValue") && entry(*menu, "copyValue")->isEnabled(), "Copy Value is there");
        const QList<QAction*> actions = menu->actions();
        CHECK(actions.size() > 2 && actions[0]->objectName() == "copyValue" && actions[1]->objectName() == "pasteValue",
              "first in the menu, Paste Value after it");
    }
    CHECK(whyNot(panel, "/P.b", "pasteValue") == "Nothing to paste", "nothing to paste: [%s]", qPrintable(whyNot(panel, "/P.b", "pasteValue")));

    // Copy on one row, paste on another of the same type: one undo step.
    CHECK(pick(panel, "/P.a", "copyValue"), "Copy Value");
    const std::optional<CopiedProperty> copied = copiedProperty();
    CHECK(copied && copied->type == SdfValueTypeNames->Double && copied->value == VtValue(1.5) && copied->from == "/P.a" &&
              copied->stage == f.key() && copied->connection.IsEmpty() && !copied->hasAnimation(),
          "the value, its type and where it is from");
    CHECK(QApplication::clipboard()->text() == "1.5", "and as text: [%s]", qPrintable(QApplication::clipboard()->text()));
    {
        const std::unique_ptr<QMenu> menu = menuOf(panel, "/P.b");
        CHECK(entry(*menu, "pasteValue") && entry(*menu, "pasteValue")->isEnabled() && entry(*menu, "pasteValue")->text() == "Paste Value",
              "the same type: Paste Value");
    }
    const int before = f.stack->count();
    CHECK(pick(panel, "/P.b", "pasteValue") && valueOf<double>(b) == 1.5, "pasted: %g", valueOf<double>(b));
    CHECK(f.stack->count() == before + 1 && f.stack->undoText() == "Paste b", "one undo step, named: [%s]", qPrintable(f.stack->undoText()));
    f.stack->undo();
    settle();
    CHECK(valueOf<double>(b) == 0.0, "undo takes it back");

    // Lossless and one way: the entry names the conversion.
    CHECK(pick(panel, "/P.n", "copyValue"), "an int copied");
    {
        const std::unique_ptr<QMenu> menu = menuOf(panel, "/P.b");
        const QAction* paste = entry(*menu, "pasteValue");
        CHECK(paste && paste->isEnabled() && paste->text() == QString::fromUtf8("Paste Value (int \xE2\x86\x92 double)"),
              "an int onto a double: [%s]", paste ? qPrintable(paste->text()) : "");
        CHECK(!submenu(*menu, "pasteConverted"), "and no submenu");
    }
    CHECK(pick(panel, "/P.b", "pasteValue") && valueOf<double>(b) == 3.0, "pasted: %g", valueOf<double>(b));

    // Something is lost: the ways are a submenu, each with the value it gives.
    CHECK(pick(panel, "/P.v", "copyValue"), "a float3 copied");
    {
        const std::unique_ptr<QMenu> menu = menuOf(panel, "/P.b");
        QMenu* ways = submenu(*menu, "pasteConverted");
        CHECK(ways && ways->title() == "Paste Converted" && !entry(*menu, "pasteValue"), "a float3 onto a double: Paste Converted");
        QAction* y = entryStarting(ways, "Y: ");
        CHECK(y && y->text() == "Y: 2.0", "Y, with its value: [%s]", y ? qPrintable(y->text()) : "");
        if (y) y->trigger();
        settle();
    }
    CHECK(valueOf<double>(b) == 2.0, "Y pasted: %g", valueOf<double>(b));
    CHECK(f.stack->undoText() == "Paste b", "an edit like the others: [%s]", qPrintable(f.stack->undoText()));

    // Text from anywhere converts as a string does.
    QApplication::clipboard()->setText(QStringLiteral("7.25"));
    CHECK(pick(panel, "/P.b", "pasteValue") && valueOf<double>(b) == 7.25, "text pasted onto a number: %g", valueOf<double>(b));
    CHECK(pick(panel, "/P.text", "copyValue"), "a string copied");
    CHECK(!whyNot(panel, "/P.b", "pasteValue").startsWith('(') && !whyNot(panel, "/P.b", "pasteValue").isEmpty(),
          "\"hello\" is no number: [%s]", qPrintable(whyNot(panel, "/P.b", "pasteValue")));
    CHECK(pick(panel, "/P.n", "copyValue") && pick(panel, "/P.text", "pasteValue") && valueOf<std::string>(text) == "3",
          "a number onto a string: '%s'", valueOf<std::string>(text).c_str());

    // A read-only row copies and doesn't paste.
    rowFor(panel, "/P.b")->setReadOnly(true);
    CHECK(whyNot(panel, "/P.b", "pasteValue") == "This value is read-only" && whyNot(panel, "/P.b", "copyValue") == "(enabled)",
          "read-only: [%s]", qPrintable(whyNot(panel, "/P.b", "pasteValue")));
    rowFor(panel, "/P.b")->setReadOnly(false);

    // On an animated attribute a paste sets a key.
    a.Set(1.0, UsdTimeCode(0.0));
    a.Set(2.0, UsdTimeCode(10.0));
    f.stage->setTime(5.0);
    settle();
    CHECK(pick(panel, "/P.n", "copyValue") && pick(panel, "/P.a", "pasteValue"), "pasted at frame 5");
    std::vector<double> times;
    a.GetTimeSamples(&times);
    CHECK(times == std::vector<double>({0.0, 5.0, 10.0}) && valueOf<double>(a, UsdTimeCode(5.0)) == 3.0, "a key there: %zu keys, %g",
          times.size(), valueOf<double>(a, UsdTimeCode(5.0)));
}

// A color copied in one color space and pasted in another (§5.1).
USDCC_TEST(value_paste_colors) {
    Fixture f;
    const UsdStageRefPtr& s = f.stage->usdStage();
    const UsdPrim root = s->DefinePrim(SdfPath("/Aces"), TfToken("Scope"));
    UsdColorSpaceAPI::Apply(root).CreateColorSpaceNameAttr().Set(TfToken("lin_ap1_scene"));
    const UsdAttribute source = root.CreateAttribute(TfToken("tint"), SdfValueTypeNames->Color3f);
    const GfVec3f numbers(0.5f, 0.3f, 0.1f);
    source.Set(numbers);
    const UsdPrim plain = s->DefinePrim(SdfPath("/Plain"), TfToken("Scope"));
    const UsdAttribute target = plain.CreateAttribute(TfToken("tint"), SdfValueTypeNames->Color3f);
    const UsdAttribute other = plain.CreateAttribute(TfToken("other"), SdfValueTypeNames->Color3f);
    target.Set(GfVec3f(0));
    other.Set(GfVec3f(0));

    AttributesViewPanel panel(&f.stages, f.stage, f.undo, QStringLiteral("Attributes"));
    panel.resize(700, 900);
    panel.show();
    f.select("/Aces");
    CHECK(pick(panel, "/Aces.tint", "copyValue"), "a color copied in ACEScg");
    CHECK(copiedProperty() && copiedProperty()->colorSpace == TfToken("lin_ap1_scene"), "with its color space");

    f.select("/Plain");
    const GfVec3f converted =
        GfColor(GfColor(numbers, GfColorSpace(GfColorSpaceNames->LinearAP1)), GfColorSpace(GfColorSpaceNames->LinearRec709)).GetRGB();
    {
        const std::unique_ptr<QMenu> menu = menuOf(panel, "/Plain.tint");
        QMenu* ways = submenu(*menu, "pasteConverted");
        CHECK(ways && ways->title() == "Paste Value" && ways->actions().size() == 2, "two spaces: a submenu of two, nothing lost");
        QAction* first = entryStarting(ways, "Converted to lin_rec709_scene: ");
        QAction* second = entryStarting(ways, "Numbers as They Are (lin_ap1_scene): ");
        CHECK(first && second && !first->icon().isNull() && !second->icon().isNull(), "each with a swatch");
        CHECK(first && second && first->icon().pixmap(14, 14).toImage() != second->icon().pixmap(14, 14).toImage(),
              "and the two swatches differ");
        if (const char* out = std::getenv("USDCC_TEST_SNAPSHOT"); out && ways) ways->grab().save(QString::fromLocal8Bit(out));
        if (first) first->trigger();
        settle();
    }
    CHECK(GfIsClose(valueOf<GfVec3f>(target), converted, 1e-5), "converted: the same color in this row's space");
    {
        const std::unique_ptr<QMenu> menu = menuOf(panel, "/Plain.other");
        if (QAction* second = entryStarting(submenu(*menu, "pasteConverted"), "Numbers as They Are")) second->trigger();
        settle();
    }
    CHECK(GfIsClose(valueOf<GfVec3f>(other), numbers, 1e-6), "or the same numbers");

    // The same space: one entry, with its swatch.
    CHECK(pick(panel, "/Plain.tint", "copyValue"), "a color copied in the working space");
    {
        const std::unique_ptr<QMenu> menu = menuOf(panel, "/Plain.other");
        const QAction* paste = entry(*menu, "pasteValue");
        CHECK(paste && paste->isEnabled() && paste->text() == "Paste Value" && !paste->icon().isNull() && !submenu(*menu, "pasteConverted"),
              "one space: Paste Value alone");
    }
    // Onto a row whose space is no color's: one entry too.
    UsdColorSpaceAPI::Apply(plain).CreateColorSpaceNameAttr().Set(TfToken("raw"));
    f.select("/Aces");
    CHECK(pick(panel, "/Aces.tint", "copyValue"), "copied in ACEScg again");
    f.select("/Plain");
    CHECK(whyNot(panel, "/Plain.other", "pasteValue") == "(enabled)", "raw: Paste Value alone");
}

// Connections (§7.4): a row's source and a shader output paste onto the inputs they can feed.
USDCC_TEST(value_paste_connections) {
    Fixture f;
    const UsdStageRefPtr& s = f.stage->usdStage();
    const UsdShadeMaterial mat = UsdShadeMaterial::Define(s, SdfPath("/Mat"));
    UsdShadeShader surface = UsdShadeShader::Define(s, SdfPath("/Mat/Surface"));
    const UsdShadeInput diffuse = surface.CreateInput(TfToken("diffuseColor"), SdfValueTypeNames->Color3f);
    const UsdShadeInput emissive = surface.CreateInput(TfToken("emissiveColor"), SdfValueTypeNames->Color3f);
    const UsdShadeInput roughness = surface.CreateInput(TfToken("roughness"), SdfValueTypeNames->Float);
    surface.CreateOutput(TfToken("surface"), SdfValueTypeNames->Token);
    UsdShadeShader tex = UsdShadeShader::Define(s, SdfPath("/Mat/Tex"));
    const UsdShadeOutput rgb = tex.CreateOutput(TfToken("rgb"), SdfValueTypeNames->Float3);
    tex.CreateOutput(TfToken("r"), SdfValueTypeNames->Float);
    diffuse.Set(GfVec3f(0.2f, 0.4f, 0.6f));
    emissive.Set(GfVec3f(0));
    roughness.Set(0.5f);
    diffuse.ConnectToSource(rgb);

    AttributesViewPanel panel(&f.stages, f.stage, f.undo, QStringLiteral("Attributes"));
    panel.resize(700, 900);
    panel.show();
    f.select("/Mat/Surface");
    const char* diffusePath = "/Mat/Surface.inputs:diffuseColor";
    const char* emissivePath = "/Mat/Surface.inputs:emissiveColor";
    const char* roughnessPath = "/Mat/Surface.inputs:roughness";
    CHECK(rowFor(panel, diffusePath) && rowFor(panel, emissivePath) && rowFor(panel, roughnessPath), "the inputs' rows");
    if (!rowFor(panel, diffusePath)) return;

    // Without a copied source the entry says so.
    CHECK(whyNot(panel, emissivePath, "pasteConnection") == "No connection to paste", "[%s]",
          qPrintable(whyNot(panel, emissivePath, "pasteConnection")));

    // A connected row: Copy Value records the source, and Paste Value is off.
    CHECK(pick(panel, diffusePath, "copyValue"), "Copy Value on a connected row");
    CHECK(copiedProperty() && copiedProperty()->connection == rgb.GetAttr().GetPath() && copiedProperty()->hasValue(),
          "its source, besides the value");
    CHECK(whyNot(panel, diffusePath, "pasteValue").contains("comes from"), "no paste while it is connected: [%s]",
          qPrintable(whyNot(panel, diffusePath, "pasteValue")));

    // Onto another input: connected, one undo step.
    {
        const std::unique_ptr<QMenu> menu = menuOf(panel, emissivePath);
        const QAction* paste = entry(*menu, "pasteConnection");
        CHECK(paste && paste->isEnabled() && paste->text() == "Paste Connection (Tex.outputs:rgb)", "named after the source: [%s]",
              paste ? qPrintable(paste->text()) : "");
    }
    const int before = f.stack->count();
    CHECK(pick(panel, emissivePath, "pasteConnection"), "Paste Connection");
    CHECK(usdcc::usd::connectedSource(emissive.GetAttr()) == rgb.GetAttr().GetPath() && f.stack->count() == before + 1 &&
              f.stack->undoText().startsWith("Connect"),
          "connected, one step: [%s]", qPrintable(f.stack->undoText()));
    f.stack->undo();
    settle();
    CHECK(usdcc::usd::connectedSource(emissive.GetAttr()).IsEmpty(), "undone");

    // No conversion: a float3 doesn't feed a float.
    const QString mismatch = whyNot(panel, roughnessPath, "pasteConnection");
    CHECK(!mismatch.startsWith('(') && !mismatch.isEmpty(), "types that don't match: [%s]", qPrintable(mismatch));

    // A shader output's row copies the output itself, and has no paste.
    f.select("/Mat/Tex");
    {
        const std::unique_ptr<QMenu> menu = menuOf(panel, "/Mat/Tex.outputs:r");
        CHECK(entry(*menu, "copyValue") && !entry(*menu, "pasteValue") && !entry(*menu, "pasteConnection") && !entry(*menu, "copyAnimation"),
              "an output: Copy Value alone");
    }
    CHECK(pick(panel, "/Mat/Tex.outputs:r", "copyValue"), "an output copied");
    CHECK(copiedProperty() && copiedProperty()->connection == SdfPath("/Mat/Tex.outputs:r") && !copiedProperty()->hasValue(),
          "its path, and no value");
    f.select("/Mat/Surface");
    CHECK(whyNot(panel, roughnessPath, "pasteValue") == "Nothing to paste", "so Paste Value has nothing");
    CHECK(pick(panel, roughnessPath, "pasteConnection") && usdcc::usd::connectedSource(roughness.GetAttr()) == SdfPath("/Mat/Tex.outputs:r"),
          "pasted onto the input it feeds");

    // A prim's own output is no source for its input.
    f.select("/Mat/Surface");
    CHECK(pick(panel, "/Mat/Surface.outputs:surface", "copyValue"), "the surface's own output copied");
    const QString own = whyNot(panel, emissivePath, "pasteConnection");
    CHECK(!own.startsWith('(') && !own.isEmpty(), "refused with the reason: [%s]", qPrintable(own));

    // Paths belong to the stage they were copied in (decision 6).
    CopiedProperty elsewhere;
    elsewhere.type = SdfValueTypeNames->Float3;
    elsewhere.connection = rgb.GetAttr().GetPath();
    elsewhere.stage = "another.usda";
    copyProperty(elsewhere);
    CHECK(whyNot(panel, emissivePath, "pasteConnection") == "The connection was copied in another stage", "[%s]",
          qPrintable(whyNot(panel, emissivePath, "pasteConnection")));
    elsewhere.stage = f.key();
    elsewhere.connection = SdfPath("/Mat/Gone.outputs:rgb");
    copyProperty(elsewhere);
    CHECK(whyNot(panel, emissivePath, "pasteConnection").contains("is not in this stage"), "[%s]",
          qPrintable(whyNot(panel, emissivePath, "pasteConnection")));
}

// A definition's input that isn't authored yet is created by its first paste.
USDCC_TEST(value_paste_creates_shader_input) {
    Fixture f;
    const UsdStageRefPtr& s = f.stage->usdStage();
    UsdShadeMaterial::Define(s, SdfPath("/Mat"));
    UsdShadeShader::Define(s, SdfPath("/Mat/Surface")).CreateIdAttr(VtValue(TfToken("UsdPreviewSurface")));
    UsdShadeShader tex = UsdShadeShader::Define(s, SdfPath("/Mat/Tex"));
    tex.CreateOutput(TfToken("r"), SdfValueTypeNames->Float);

    AttributesViewPanel panel(&f.stages, f.stage, f.undo, QStringLiteral("Attributes"));
    panel.resize(700, 900);
    panel.show();
    f.select("/Mat/Surface");
    const char* roughnessPath = "/Mat/Surface.inputs:roughness";
    const char* metallicPath = "/Mat/Surface.inputs:metallic";
    CHECK(rowFor(panel, roughnessPath) && !s->GetAttributeAtPath(SdfPath(roughnessPath)), "a row for an input not authored");
    if (!rowFor(panel, roughnessPath)) return;

    copyValue(SdfValueTypeNames->Double, VtValue(0.25));
    const int before = f.stack->count();
    CHECK(pick(panel, roughnessPath, "pasteValue"), "Paste Value on it");
    const UsdAttribute roughness = s->GetAttributeAtPath(SdfPath(roughnessPath));
    CHECK(roughness && valueOf<float>(roughness) == 0.25f && f.stack->count() == before + 1, "created with the value, one step");

    CopiedProperty output;
    output.type = SdfValueTypeNames->Float;
    output.connection = SdfPath("/Mat/Tex.outputs:r");
    output.stage = f.key();
    copyProperty(output);
    CHECK(!s->GetAttributeAtPath(SdfPath(metallicPath)), "metallic isn't authored");
    const int count = f.stack->count();
    CHECK(pick(panel, metallicPath, "pasteConnection"), "Paste Connection on it");
    const UsdAttribute metallic = s->GetAttributeAtPath(SdfPath(metallicPath));
    CHECK(metallic && usdcc::usd::connectedSource(metallic) == SdfPath("/Mat/Tex.outputs:r") && f.stack->count() == count + 1,
          "created and connected, one step");
}

// Copy Animation and Paste Animation in a row's menu (§7.3).
USDCC_TEST(value_paste_animation_menu) {
    Fixture f;
    const UsdStageRefPtr& s = f.stage->usdStage();
    s->SetStartTimeCode(0.0);
    s->SetEndTimeCode(24.0);
    const UsdPrim prim = s->DefinePrim(SdfPath("/P"), TfToken("Scope"));
    const UsdAttribute a = prim.CreateAttribute(TfToken("a"), SdfValueTypeNames->Double);
    const UsdAttribute b = prim.CreateAttribute(TfToken("b"), SdfValueTypeNames->Double);
    const UsdAttribute v = prim.CreateAttribute(TfToken("v"), SdfValueTypeNames->Float3);
    const UsdAttribute flag = prim.CreateAttribute(TfToken("flag"), SdfValueTypeNames->Bool);
    a.Set(1.0, UsdTimeCode(0.0));
    a.Set(3.0, UsdTimeCode(10.0));
    a.Set(2.0, UsdTimeCode(20.0));
    b.Set(0.0);
    v.Set(GfVec3f(1, 2, 3), UsdTimeCode(0.0));
    v.Set(GfVec3f(4, 5, 6), UsdTimeCode(8.0));
    flag.Set(false);

    AttributesViewPanel panel(&f.stages, f.stage, f.undo, QStringLiteral("Attributes"));
    panel.resize(700, 900);
    panel.show();
    f.select("/P");
    CHECK(rowFor(panel, "/P.a") && rowFor(panel, "/P.b"), "the rows are there");
    if (!rowFor(panel, "/P.a")) return;

    CHECK(whyNot(panel, "/P.b", "copyAnimation") == "This attribute is not animated" &&
              whyNot(panel, "/P.b", "pasteAnimation") == "No animation to paste",
          "nothing to copy or paste yet: [%s] [%s]", qPrintable(whyNot(panel, "/P.b", "copyAnimation")),
          qPrintable(whyNot(panel, "/P.b", "pasteAnimation")));

    CHECK(pick(panel, "/P.a", "copyAnimation"), "Copy Animation");
    const std::optional<CopiedProperty> copied = copiedProperty();
    CHECK(copied && copied->hasAnimation() && copied->samples.size() == 3 && !copied->hasValue() && copied->type == SdfValueTypeNames->Double &&
              copied->timeCodesPerSecond == 24.0,
          "its keys, and no value");
    CHECK(whyNot(panel, "/P.b", "pasteValue") == "Nothing to paste", "Paste Value never pastes animation");

    // The four ways; Replace is one undo step.
    {
        const std::unique_ptr<QMenu> menu = menuOf(panel, "/P.b");
        QMenu* ways = submenu(*menu, "pasteAnimation");
        CHECK(ways && ways->title() == "Paste Animation", "a submenu");
        QStringList names;
        if (ways) {
            for (const QAction* action : ways->actions()) names << action->text();
        }
        CHECK((names == QStringList{"Replace", "Replace from Current Frame", "Merge", "Merge from Current Frame"}), "the ways: %s",
              qPrintable(names.join(", ")));
    }
    const int before = f.stack->count();
    CHECK(pick(panel, "/P.b", "replaceAnimation"), "Replace");
    CHECK(usdcc::usd::anim::keyTimes({b}) == std::vector<double>({0.0, 10.0, 20.0}) && valueOf<double>(b, UsdTimeCode(10.0)) == 3.0,
          "the keys are on the other attribute");
    CHECK(f.stack->count() == before + 1 && f.stack->undoText() == "Replace Animation of b", "one step: [%s]", qPrintable(f.stack->undoText()));
    f.stack->undo();
    settle();
    CHECK(usdcc::usd::anim::keyTimes({b}).empty(), "undone");

    // From the current frame, past the stage's end: the range grows with it.
    f.stage->setTime(18.0);
    settle();
    CHECK(pick(panel, "/P.b", "mergeAnimationFromFrame"), "Merge from Current Frame");
    CHECK(usdcc::usd::anim::keyTimes({b}) == std::vector<double>({18.0, 28.0, 38.0}) && s->GetEndTimeCode() == 38.0,
          "from frame 18, and the stage ends at %g", s->GetEndTimeCode());
    f.stack->undo();
    settle();
    CHECK(usdcc::usd::anim::keyTimes({b}).empty() && s->GetEndTimeCode() == 24.0, "one undo for both");

    // Another type with a choice: the conversions first, one ticked, then the ways.
    CHECK(pick(panel, "/P.v", "copyAnimation"), "a float3's animation copied");
    {
        const std::unique_ptr<QMenu> menu = menuOf(panel, "/P.b");
        QMenu* ways = submenu(*menu, "pasteAnimation");
        QAction* x = entryStarting(ways, "X: ");
        QAction* y = entryStarting(ways, "Y: ");
        CHECK(x && y && x->isCheckable() && x->isChecked() && !y->isChecked() && x->text() == "X: 1.0",
              "the choices show the first key's value: [%s]", x ? qPrintable(x->text()) : "");
        if (y) y->trigger();
        CHECK(y && y->isChecked() && x && !x->isChecked(), "one at a time");
        if (QAction* replace = entry(*menu, "replaceAnimation")) replace->trigger();
        settle();
    }
    CHECK(usdcc::usd::anim::keyTimes({b}) == std::vector<double>({0.0, 8.0}) && valueOf<double>(b, UsdTimeCode(0.0)) == 2.0 &&
              valueOf<double>(b, UsdTimeCode(8.0)) == 5.0,
          "Y of every key: %g, %g", valueOf<double>(b, UsdTimeCode(0.0)), valueOf<double>(b, UsdTimeCode(8.0)));

    // What doesn't convert says so.
    CopiedProperty text;
    text.type = SdfValueTypeNames->String;
    text.samples = {{0.0, VtValue(std::string("perhaps"))}};
    copyProperty(text);
    const QString why = whyNot(panel, "/P.flag", "pasteAnimation");
    CHECK(!why.startsWith('(') && !why.isEmpty(), "\"perhaps\" is no bool: [%s]", qPrintable(why));
}

// The Array Editor's Copy and Paste (§6).
USDCC_TEST(value_paste_array_editor) {
    Fixture f;
    using usdcc::usd::properties::ArrayEditorDialog;
    ArrayEditorDialog dialog(VtValue(VtArray<float>{1.0f, 2.0f, 3.0f}), SdfValueTypeNames->FloatArray, {}, QStringLiteral("values"));
    auto* view = dialog.findChild<QTableView*>();
    CHECK(view && dialog.findChild<QPushButton*>("copyButton") && dialog.findChild<QPushButton*>("pasteButton"), "Copy and Paste buttons");
    if (!view) return;

    dialog.copy();
    std::optional<CopiedProperty> copied = copiedProperty();
    CHECK(copied && copied->type == SdfValueTypeNames->FloatArray && copied->value == VtValue(VtArray<float>{1.0f, 2.0f, 3.0f}),
          "all of them without a selection");
    CHECK(QApplication::clipboard()->text().contains("2"), "and as text");
    view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    view->selectionModel()->select(view->model()->index(2, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
    dialog.copy();
    copied = copiedProperty();
    CHECK(copied && copied->value == VtValue(VtArray<float>{1.0f, 3.0f}), "the selected rows");

    // A copied array replaces the contents, converted.
    copyValue(SdfValueTypeNames->IntArray, VtValue(VtArray<int>{4, 5}));
    dialog.paste();
    CHECK(dialog.array() == VtValue(VtArray<float>{4.0f, 5.0f}), "an int array pasted as floats: %s", TfStringify(dialog.array()).c_str());
    // A copied value is one more element.
    copyValue(SdfValueTypeNames->Double, VtValue(7.0));
    dialog.paste();
    CHECK(dialog.array() == VtValue(VtArray<float>{4.0f, 5.0f, 7.0f}), "a value appended: %s", TfStringify(dialog.array()).c_str());
    // Text from anywhere: an element a line.
    QApplication::clipboard()->setText(QStringLiteral("1.5\n2.5\n"));
    dialog.paste();
    CHECK(dialog.array() == VtValue(VtArray<float>{1.5f, 2.5f}), "lines replace them: %s", TfStringify(dialog.array()).c_str());
    // What doesn't convert changes nothing.
    copyValue(SdfValueTypeNames->String, VtValue(std::string("abc")));
    dialog.paste();
    CHECK(dialog.array() == VtValue(VtArray<float>{1.5f, 2.5f}), "\"abc\" is no float: unchanged");
}

// The Add Input dialog's default value has the entries too (§6).
USDCC_TEST(value_paste_add_input_dialog) {
    Fixture f;
    const UsdPrim mat = UsdShadeMaterial::Define(f.stage->usdStage(), SdfPath("/Mat")).GetPrim();
    usdcc::usd::AddShadeInputDialog dialog(mat);
    CHECK(dialog.valueEditor() != nullptr, "a default value's editor");
    if (!dialog.valueEditor()) return;
    const SdfValueTypeName type = dialog.typeName();
    const VtValue sample = usdcc::usd::sampleValue(type);
    CHECK(dialog.valueEditor()->value() != sample, "the sample is another value than the default");
    copyValue(type, sample);
    {
        QMenu menu;
        dialog.populateValueMenu(&menu);
        QAction* paste = entry(menu, "pasteValue");
        CHECK(entry(menu, "copyValue") && paste && paste->isEnabled(), "Copy Value and Paste Value");
        if (paste) paste->trigger();
    }
    CHECK(dialog.valueEditor()->value() == sample, "pasted into the default: %s", TfStringify(dialog.valueEditor()->value()).c_str());
    {
        QMenu menu;
        dialog.populateValueMenu(&menu);
        if (QAction* copy = entry(menu, "copyValue")) copy->trigger();
    }
    CHECK(copiedProperty() && copiedProperty()->type == type && copiedProperty()->value == sample, "and copied from it");
    dialog.setDefaultCheck()->setChecked(false);
    {
        QMenu menu;
        dialog.populateValueMenu(&menu);
        const QAction* paste = entry(menu, "pasteValue");
        CHECK(paste && !paste->isEnabled() && !paste->toolTip().isEmpty(), "no paste for an input without a default");
    }
}

// A render settings form's rows (§6): the menu of a field's label.
USDCC_TEST(value_paste_render_settings_form) {
    Fixture f;
    using usdcc::render::RenderSettingField;
    using usdcc::render::RenderSettingsForm;
    RenderSettingField samples;
    samples.attribute = "test:samples";
    samples.label = "Samples";
    samples.type = RenderSettingField::Type::Int;
    samples.defaultValue = VtValue(4);
    samples.hasRange = true;
    samples.minimum = 1;
    samples.maximum = 8;
    RenderSettingField noise;
    noise.attribute = "test:noise";
    noise.label = "Noise";
    noise.type = RenderSettingField::Type::Float;
    noise.defaultValue = VtValue(0.5f);
    RenderSettingField filter;
    filter.attribute = "test:filter";
    filter.label = "Filter";
    filter.type = RenderSettingField::Type::Choice;
    filter.defaultValue = VtValue(std::string("box"));
    filter.choices = {"box", "gauss"};
    RenderSettingField tint;
    tint.attribute = "test:tint";
    tint.label = "Tint";
    tint.type = RenderSettingField::Type::Color;
    tint.defaultValue = VtValue(GfVec3f(1, 1, 1));

    std::map<std::string, VtValue> set;
    RenderSettingsForm form;
    form.setCurrent([&set](const RenderSettingField& field) {
        const auto it = set.find(field.attribute);
        return it == set.end() ? std::make_pair(false, field.defaultValue) : std::make_pair(true, it->second);
    });
    form.setEdited([&set](const RenderSettingField& field, const VtValue& value) {
        if (const std::optional<VtValue> converted = usdcc::render::fieldValueOf(field, value)) set[field.attribute] = *converted;
    });
    form.setFields({samples, noise, filter, tint});
    const auto pickIn = [&form](const RenderSettingField& field, const char* name) {
        QMenu menu;
        form.populateFieldMenu(&menu, field);
        QAction* action = entry(menu, name);
        if (!action || !action->isEnabled()) return false;
        action->trigger();
        return true;
    };
    const auto whyNotIn = [&form](const RenderSettingField& field) {
        QMenu menu;
        form.populateFieldMenu(&menu, field);
        const QAction* action = entry(menu, "pasteValue");
        return !action ? QStringLiteral("(missing)") : action->isEnabled() ? QStringLiteral("(enabled)")
                                                                           : action->toolTip();
    };

    CHECK(pickIn(samples, "copyValue"), "Copy Value");
    CHECK(copiedProperty() && copiedProperty()->type == SdfValueTypeNames->Int && copiedProperty()->value == VtValue(4) &&
              copiedProperty()->from == "test:samples",
          "the value the field shows");
    CHECK(pickIn(noise, "pasteValue") && set["test:noise"] == VtValue(4.0f), "an int onto a float field: %s",
          TfStringify(set["test:noise"]).c_str());
    copyValue(SdfValueTypeNames->Double, VtValue(6.0));
    CHECK(pickIn(samples, "pasteValue") && set["test:samples"] == VtValue(6), "a double onto an int field, in its type: %s",
          TfStringify(set["test:samples"]).c_str());

    // Outside the field's range: clamped, which is a way that loses something.
    copyValue(SdfValueTypeNames->Int, VtValue(99));
    {
        QMenu menu;
        form.populateFieldMenu(&menu, samples);
        QMenu* ways = submenu(menu, "pasteConverted");
        CHECK(ways && ways->actions().size() == 1 && !entry(menu, "pasteValue"), "99 onto 1 to 8: Paste Converted");
        if (ways && !ways->actions().isEmpty()) ways->actions().front()->trigger();
    }
    CHECK(set["test:samples"] == VtValue(8), "clamped: %s", TfStringify(set["test:samples"]).c_str());

    // A choice takes one of its choices.
    copyValue(SdfValueTypeNames->Token, VtValue(TfToken("gauss")));
    CHECK(pickIn(filter, "pasteValue") && set["test:filter"] == VtValue(std::string("gauss")), "a token onto a choice: %s",
          TfStringify(set["test:filter"]).c_str());
    copyValue(SdfValueTypeNames->String, VtValue(std::string("lanczos")));
    CHECK(!whyNotIn(filter).startsWith('(') && !whyNotIn(filter).isEmpty(), "and nothing else: [%s]", qPrintable(whyNotIn(filter)));

    copyValue(SdfValueTypeNames->Color3f, VtValue(GfVec3f(0.1f, 0.2f, 0.3f)));
    CHECK(pickIn(tint, "pasteValue") && set["test:tint"] == VtValue(GfVec3f(0.1f, 0.2f, 0.3f)), "a color onto a color field");
    copyValue(SdfValueTypeNames->String, VtValue(std::string("many")));
    CHECK(!whyNotIn(samples).startsWith('(') && !whyNotIn(samples).isEmpty(), "\"many\" is no number: [%s]", qPrintable(whyNotIn(samples)));

    form.setRowsEnabled(false);
    CHECK(whyNotIn(tint) == "This value is read-only", "rows that take no edits don't paste: [%s]", qPrintable(whyNotIn(tint)));
}
