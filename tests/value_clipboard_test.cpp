// A copied property on the clipboard (docs/done/VALUE_CLIPBOARD.md §4, §7.1): its USDA text and
// back for every value type, animation, a connection and targets; a copy inside one usdcc that
// writes no text and shares an array's data; text from anywhere as a string to convert; and
// what a paste offers: a relative asset path rewritten, targets as paths, a color's swatch.
// Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/anim_edit.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/properties/value_clipboard.h"
#include "usdcc/usd/properties/value_menu.h"
#include "usdcc/usd/value_convert.h"
#include "usdcc/usd/value_type_info.h"

#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/cube.h>

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QImage>
#include <QMimeData>
#include <QTemporaryDir>

#include <memory>
#include <optional>
#include <string>

using namespace PXR_NS;
using namespace usdcc::usd;
using namespace usdcc::usd::properties;

// Every value type as USDA text and back, with what a copy says about where it came from.
USDCC_TEST(value_clipboard_usda) {
    int tried = 0;
    for (const SdfValueTypeName& type : canonicalValueTypes()) {
        CopiedProperty copy;
        copy.type = type;
        copy.value = sampleValue(type);
        if (copy.value.IsEmpty()) continue;  // opaque and group hold none
        ++tried;
        const std::string text = propertyAsUsda(copy);
        const std::optional<CopiedProperty> back = propertyFromUsda(text);
        const std::string name = type.GetAsToken().GetString();
        CHECK(back.has_value(), "%s reads back", name.c_str());
        if (!back) continue;
        CHECK(back->type == type, "%s: the type, got %s", name.c_str(), back->type.GetAsToken().GetText());
        CHECK(back->value == copy.value, "%s: the value, got %s", name.c_str(), TfStringify(back->value).c_str());
        CHECK(back->hasValue() && !back->hasAnimation() && back->connection.IsEmpty() && !back->relationship, "%s: and nothing else",
              name.c_str());
    }
    CHECK(tried > 60, "most types have a sample: %d", tried);

    CopiedProperty copy;
    copy.type = SdfValueTypeNames->Color3f;
    copy.value = VtValue(GfVec3f(0.1f, 0.2f, 0.3f));
    copy.from = "/World/Mat.inputs:tint";
    copy.stage = "anon:0x1234:scene.usda";
    copy.anchor = "C:/project/assets";
    copy.colorSpace = TfToken("lin_ap1_scene");
    copy.timeCodesPerSecond = 30.0;
    const std::string text = propertyAsUsda(copy);
    CHECK(text.find("over \"value\"") != std::string::npos && text.find("custom color3f value") != std::string::npos,
          "a layer with the one property:\n%s", text.c_str());
    const std::optional<CopiedProperty> back = propertyFromUsda(text);
    CHECK(back && back->from == copy.from && back->stage == copy.stage && back->anchor == copy.anchor &&
              back->colorSpace == copy.colorSpace && back->timeCodesPerSecond == 30.0,
          "where it came from reads back");

    CHECK(!propertyFromUsda("") && !propertyFromUsda("0.2 0.4 0.8") && !propertyFromUsda("#usda 1.0\ndef \"other\" {}\n"),
          "nothing for text that is no such layer");
}

// What a row has besides a value: time samples, a spline, a connection, targets.
USDCC_TEST(value_clipboard_usda_animation_and_paths) {
    CopiedProperty samples;
    samples.type = SdfValueTypeNames->Float3;
    samples.samples = {{1.0, VtValue(GfVec3f(1, 2, 3))}, {12.5, VtValue(GfVec3f(4, 5, 6))}};
    samples.timeCodesPerSecond = 24.0;
    std::optional<CopiedProperty> back = propertyFromUsda(propertyAsUsda(samples));
    CHECK(back && back->hasAnimation() && !back->hasValue() && back->samples == samples.samples && back->spline.IsEmpty(),
          "time samples read back");

    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    const UsdAttribute size = UsdGeomCube::Define(stage, SdfPath("/Cube")).GetSizeAttr();
    size.Set(1.0, 0.0);
    size.Set(3.0, 10.0);
    CHECK(anim::convertToCurve(size), "a curve to copy");
    CopiedProperty curve;
    curve.type = SdfValueTypeNames->Double;
    curve.spline = size.GetSpline();
    const std::string text = propertyAsUsda(curve);
    back = propertyFromUsda(text);
    CHECK(back && back->hasAnimation() && back->samples.empty() && back->spline == curve.spline, "a spline reads back:\n%s", text.c_str());

    CopiedProperty connected;
    connected.type = SdfValueTypeNames->Color3f;
    connected.value = VtValue(GfVec3f(1, 0, 0));
    connected.connection = SdfPath("/Mat/Tex.outputs:rgb");
    back = propertyFromUsda(propertyAsUsda(connected));
    CHECK(back && back->connection == connected.connection && back->value == connected.value, "a connection's source reads back");
    CopiedProperty output;  // a shader output: its path and no value
    output.type = SdfValueTypeNames->Float3;
    output.connection = SdfPath("/Mat/Tex.outputs:rgb");
    back = propertyFromUsda(propertyAsUsda(output));
    CHECK(back && !back->hasValue() && !back->empty() && back->connection == output.connection, "and an output's own path");
    CHECK(propertyAsText(output) == "/Mat/Tex.outputs:rgb", "which is its text");

    CopiedProperty targets;
    targets.relationship = true;
    targets.targets = {SdfPath("/World/A"), SdfPath("/World/B")};
    back = propertyFromUsda(propertyAsUsda(targets));
    CHECK(back && back->relationship && back->targets == targets.targets && !back->type, "targets read back");
    CHECK(propertyAsText(targets) == "/World/A\n/World/B", "as text, a path a line");
    CopiedProperty none;
    none.relationship = true;
    back = propertyFromUsda(propertyAsUsda(none));
    CHECK(back && back->relationship && back->targets.empty() && back->empty(), "a relationship without targets is one still");
}

// Inside one usdcc nothing is written: the value itself is pasted, an array's data shared.
USDCC_TEST(value_clipboard_in_process) {
    VtArray<GfVec3f> points(1000000, GfVec3f(1, 2, 3));
    CopiedProperty copy;
    copy.type = SdfValueTypeNames->Point3fArray;
    copy.value = VtValue(points);
    copy.from = "/Mesh.points";
    const int written = propertyTextsWritten();
    copyProperty(copy);
    const std::optional<CopiedProperty> back = copiedProperty();
    CHECK(back && back->type == copy.type && back->from == copy.from && back->value.IsHolding<VtArray<GfVec3f>>(), "the copy comes back");
    if (back && back->value.IsHolding<VtArray<GfVec3f>>()) {
        CHECK(back->value.UncheckedGet<VtArray<GfVec3f>>().cdata() == points.cdata(), "with the same data, not a copy of it");
    }
    CHECK(propertyTextsWritten() == written, "and no text was made: %d", propertyTextsWritten() - written);

    // Another program asks for it as text or as the layer.
    const QMimeData* data = QApplication::clipboard()->mimeData();
    CHECK(data && data->hasFormat(QLatin1String(kValueMimeType)) && data->hasText(), "both formats are there");
    const QString text = data->text();
    CHECK(propertyTextsWritten() == written + 1 && text.size() < 2000 && text.contains("1000000"), "a long array's text is its summary: %s",
          qPrintable(text.left(120)));

    CopiedProperty small;
    small.type = SdfValueTypeNames->Float3;
    small.value = VtValue(GfVec3f(1, 2.5f, 3));
    copyProperty(small);
    data = QApplication::clipboard()->mimeData();
    CHECK(data->text() == QString::fromStdString(valueAsText(small.value)), "a value's text is valueAsText(): %s", qPrintable(data->text()));
    const std::optional<CopiedProperty> read = propertyFromUsda(data->data(QLatin1String(kValueMimeType)).toStdString());
    CHECK(read && read->type == small.type && read->value == small.value, "and its layer reads back, as another usdcc reads it");
    // Text of the copier's own choosing: a table's cells.
    copyProperty(small, QStringLiteral("x\ty\tz"));
    CHECK(QApplication::clipboard()->text() == "x\ty\tz" && copiedProperty() && copiedProperty()->value == small.value,
          "other text for a text editor, the same value");

    // Mime data from another process has only the layer.
    QMimeData other;
    other.setData(QLatin1String(kValueMimeType), QByteArray::fromStdString(propertyAsUsda(small)));
    const std::optional<CopiedProperty> foreign = propertyFromMimeData(&other);
    CHECK(foreign && foreign->type == small.type && foreign->value == small.value, "read from the layer");
}

// Text from anywhere is a string, which converts to what it says.
USDCC_TEST(value_clipboard_text_from_elsewhere) {
    QApplication::clipboard()->setText(QStringLiteral("0.2 0.4 0.8\r\n"));
    const std::optional<CopiedProperty> copy = copiedProperty();
    CHECK(copy && copy->type == SdfValueTypeNames->String && copy->value == VtValue(std::string("0.2 0.4 0.8")),
          "a string, without the line's end");
    if (copy) {
        const PasteOffer offer = pasteOffer(*copy, SdfValueTypeNames->Color3f, EditorHints());
        CHECK(offer.direct() && offer.choices.front().value.IsHolding<GfVec3f>() &&
                  GfIsClose(offer.choices.front().value.Get<GfVec3f>(), GfVec3f(0.2f, 0.4f, 0.8f), 1e-6),
              "which pastes onto a color3f");
        const PasteOffer refused = pasteOffer(*copy, SdfValueTypeNames->Bool, EditorHints());
        CHECK(refused.choices.empty() && !refused.reason.isEmpty(), "and not onto a bool: [%s]", qPrintable(refused.reason));
    }
    QApplication::clipboard()->clear();
    CHECK(!copiedProperty(), "nothing on an empty clipboard");
    auto* image = new QMimeData;
    image->setImageData(QImage(4, 4, QImage::Format_RGB32));
    QApplication::clipboard()->setMimeData(image);
    CHECK(!copiedProperty(), "nor for an image");
    QApplication::clipboard()->clear();

    CHECK(pathsFromText("/World/A") == SdfPathVector({SdfPath("/World/A")}), "a prim path");
    CHECK(pathsFromText("/World/A\r\n /World/B \n").size() == 2, "a line each");
    CHECK(pathsFromText("/World/A.size").size() == 1, "a property path is a path too");
    CHECK(pathsFromText("hello").empty() && pathsFromText("/World/A\nnot a path").empty() && pathsFromText("/").empty() &&
              pathsFromText("").empty(),
          "nothing unless every line is one");
}

// What a paste offers besides conversions().
USDCC_TEST(value_clipboard_paste_offer) {
    // A swatch icon is sized by the UI scale. Without a controller of this test's own, asking
    // for the scale makes one that stays for the tests after it.
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    // Targets as text: the path, or an element a path.
    CopiedProperty targets;
    targets.relationship = true;
    targets.targets = {SdfPath("/World/A")};
    PasteOffer offer = pasteOffer(targets, SdfValueTypeNames->String, EditorHints());
    CHECK(offer.direct() && offer.choices.front().value == VtValue(std::string("/World/A")), "one target onto a string");
    targets.targets.push_back(SdfPath("/World/B"));
    offer = pasteOffer(targets, SdfValueTypeNames->TokenArray, EditorHints());
    CHECK(offer.direct() && offer.choices.front().value == VtValue(VtArray<TfToken>{TfToken("/World/A"), TfToken("/World/B")}),
          "two onto a token array");
    CHECK(pasteOffer(CopiedProperty(), SdfValueTypeNames->String, EditorHints()).choices.empty(), "nothing from an empty copy");

    // A relative asset path is rewritten for the layer it is pasted into (decision 3).
    QTemporaryDir folder;
    QDir(folder.path()).mkpath(QStringLiteral("a/tex"));
    QDir(folder.path()).mkpath(QStringLiteral("b"));
    const SdfLayerRefPtr layer = SdfLayer::CreateNew(QDir(folder.path()).filePath(QStringLiteral("b/scene.usda")).toStdString());
    EditorHints hints;
    hints.editLayer = layer;
    hints.anchorLayer = layer;
    CopiedProperty asset;
    asset.type = SdfValueTypeNames->Asset;
    asset.value = VtValue(SdfAssetPath("./tex/wood.png"));
    asset.anchor = QDir(folder.path()).filePath(QStringLiteral("a")).toStdString();
    offer = pasteOffer(asset, SdfValueTypeNames->Asset, hints);
    CHECK(offer.direct() && offer.choices.front().value.IsHolding<SdfAssetPath>() &&
              offer.choices.front().value.Get<SdfAssetPath>().GetAssetPath() == "../a/tex/wood.png",
          "from a/ into b/: '%s'",
          offer.choices.empty() ? "" : offer.choices.front().value.Get<SdfAssetPath>().GetAssetPath().c_str());
    asset.anchor = QDir(folder.path()).filePath(QStringLiteral("b")).toStdString();
    offer = pasteOffer(asset, SdfValueTypeNames->Asset, hints);
    CHECK(offer.direct() && offer.choices.front().value == asset.value, "the same folder: as written");
    asset.anchor.clear();
    CHECK(pasteOffer(asset, SdfValueTypeNames->Asset, hints).choices.front().value == asset.value, "a copy from no file: as written");
    asset.anchor = QDir(folder.path()).filePath(QStringLiteral("a")).toStdString();
    asset.value = VtValue(SdfAssetPath("textures/wood.png"));
    CHECK(pasteOffer(asset, SdfValueTypeNames->Asset, hints).choices.front().value == asset.value, "a path that isn't relative: as written");
    asset.type = SdfValueTypeNames->AssetArray;
    asset.value = VtValue(VtArray<SdfAssetPath>{SdfAssetPath("./tex/wood.png"), SdfAssetPath("C:/abs/stone.png")});
    offer = pasteOffer(asset, SdfValueTypeNames->AssetArray, hints);
    CHECK(offer.direct() && offer.choices.front().value ==
                                VtValue(VtArray<SdfAssetPath>{SdfAssetPath("../a/tex/wood.png"), SdfAssetPath("C:/abs/stone.png")}),
          "each path of an array");

    // The limits of the editor's hints.
    EditorHints tokens;
    tokens.allowedTokens = {TfToken("none"), TfToken("vertex")};
    CopiedProperty token;
    token.type = SdfValueTypeNames->Token;
    token.value = VtValue(TfToken("uniform"));
    offer = pasteOffer(token, SdfValueTypeNames->Token, tokens);
    CHECK(offer.choices.empty() && offer.reason.contains("uniform"), "a token that isn't allowed: [%s]", qPrintable(offer.reason));

    // Colors: a choice for two spaces, a swatch for each.
    CopiedProperty color;
    color.type = SdfValueTypeNames->Color3f;
    color.value = VtValue(GfVec3f(0.5f, 0.3f, 0.1f));
    color.colorSpace = TfToken("lin_ap1_scene");
    offer = pasteOffer(color, SdfValueTypeNames->Color3f, EditorHints());
    CHECK(offer.choices.size() == 2 && !offer.direct(), "two spaces: two ways");
    if (offer.choices.size() == 2) {
        CHECK(pasteChoiceText(offer.choices[0]).startsWith("Converted to lin_rec709_scene: ") &&
                  pasteChoiceText(offer.choices[1]).startsWith("Numbers as They Are (lin_ap1_scene): "),
              "named, with the value: [%s] [%s]", qPrintable(pasteChoiceText(offer.choices[0])), qPrintable(pasteChoiceText(offer.choices[1])));
        const std::optional<Swatch> converted = swatchOf(offer.choices[0].value, SdfValueTypeNames->Color3f, TfToken());
        const std::optional<Swatch> asIs = swatchOf(offer.choices[1].value, SdfValueTypeNames->Color3f, TfToken());
        CHECK(converted && asIs && converted->color != asIs->color, "and the two swatches differ");
        CHECK(!swatchIcon(offer.choices[0].value, SdfValueTypeNames->Color3f, TfToken()).isNull(), "as a menu entry's icon");
    }
    color.colorSpace = TfToken();
    CHECK(pasteOffer(color, SdfValueTypeNames->Color3f, EditorHints()).direct(), "one space: one way");
    const std::optional<Swatch> bright = swatchOf(VtValue(GfVec3f(4, 0.2f, 0.2f)), SdfValueTypeNames->Color3f, TfToken());
    CHECK(bright && bright->outOfRange, "a color a swatch can't show is marked");
    const std::optional<Swatch> grey = swatchOf(VtValue(GfVec3f(0.2f, 0.2f, 0.2f)), SdfValueTypeNames->Color3f, TfToken());
    CHECK(grey && !grey->outOfRange, "one it can isn't");
    CHECK(swatchOf(VtValue(VtArray<GfVec3f>{GfVec3f(0.2f), GfVec3f(4.0f)}), SdfValueTypeNames->Color3fArray, TfToken()).has_value(),
          "an array shows its first color");
    CHECK(!swatchOf(VtValue(GfVec3f(0.2f)), SdfValueTypeNames->Float3, TfToken()) &&
              swatchIcon(VtValue(1.0f), SdfValueTypeNames->Float, TfToken()).isNull(),
          "nothing for what isn't a color");
}
