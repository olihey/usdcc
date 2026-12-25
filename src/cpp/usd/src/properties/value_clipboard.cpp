#include "usdcc/usd/properties/value_clipboard.h"

#include "usdcc/usd/value_convert.h"
#include "usdcc/usd/value_type_info.h"

#include <pxr/base/tf/errorMark.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/usd/sdf/attributeSpec.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/relationshipSpec.h>

#include <QApplication>
#include <QByteArray>
#include <QClipboard>
#include <QMimeData>
#include <QStringList>

#include <atomic>
#include <optional>
#include <string>
#include <utility>

namespace usdcc::usd::properties {

using namespace PXR_NS;

namespace {

// The layer's one prim, and what its customLayerData says about the copy.
const char* const kPrimName = "value";
const char* const kPropertyName = "value";
const char* const kTargetsName = "targets";
const char* const kFromKey = "usdcc:from";
const char* const kStageKey = "usdcc:stage";
const char* const kAnchorKey = "usdcc:anchor";
const char* const kColorSpaceKey = "usdcc:colorSpace";
const char* const kTimeCodesKey = "usdcc:timeCodesPerSecond";

std::atomic<int> g_textsWritten{0};

// The clipboard's own data: the copy itself, and its text only when another program asks.
class PropertyMimeData final : public QMimeData {
public:
    PropertyMimeData(CopiedProperty copy, QString text) : m_copy(std::move(copy)), m_text(std::move(text)) {}
    const CopiedProperty& copy() const { return m_copy; }

    bool hasFormat(const QString& mimeType) const override { return formats().contains(mimeType); }
    QStringList formats() const override { return {QString::fromLatin1(kValueMimeType), QStringLiteral("text/plain")}; }

protected:
    QVariant retrieveData(const QString& mimeType, QMetaType type) const override {
        if (mimeType == QLatin1String(kValueMimeType)) return QByteArray::fromStdString(propertyAsUsda(m_copy));
        if (mimeType == QLatin1String("text/plain")) {
            const QString text = m_text.isEmpty() ? propertyAsText(m_copy) : m_text;
            if (type.id() == QMetaType::QByteArray) return text.toUtf8();
            return text;
        }
        return {};
    }

private:
    CopiedProperty m_copy;
    QString m_text;
};

std::string stringIn(const VtDictionary& data, const char* key) {
    const auto it = data.find(key);
    if (it == data.end()) return {};
    if (it->second.IsHolding<std::string>()) return it->second.UncheckedGet<std::string>();
    if (it->second.IsHolding<TfToken>()) return it->second.UncheckedGet<TfToken>().GetString();
    return {};
}

}  // namespace

std::string propertyAsUsda(const CopiedProperty& copy) {
    ++g_textsWritten;
    const SdfLayerRefPtr layer = SdfLayer::CreateAnonymous("clipboard.usda");
    VtDictionary data;
    if (!copy.from.empty()) data[kFromKey] = VtValue(copy.from);
    if (!copy.stage.empty()) data[kStageKey] = VtValue(copy.stage);
    if (!copy.anchor.empty()) data[kAnchorKey] = VtValue(copy.anchor);
    if (!copy.colorSpace.IsEmpty()) data[kColorSpaceKey] = VtValue(copy.colorSpace);
    if (copy.timeCodesPerSecond > 0.0) data[kTimeCodesKey] = VtValue(copy.timeCodesPerSecond);
    if (!data.empty()) layer->SetCustomLayerData(data);

    const SdfPrimSpecHandle prim = SdfPrimSpec::New(layer, kPrimName, SdfSpecifierOver);
    if (copy.type) {
        const SdfAttributeSpecHandle attribute =
            SdfAttributeSpec::New(prim, kPropertyName, copy.type, SdfVariabilityVarying, /*custom=*/true);
        if (attribute) {
            if (!copy.value.IsEmpty()) attribute->SetDefaultValue(copy.value);
            for (const auto& [time, value] : copy.samples) layer->SetTimeSample(attribute->GetPath(), time, value);
            if (!copy.spline.IsEmpty()) attribute->SetSpline(copy.spline);
            if (!copy.connection.IsEmpty()) {
                attribute->GetConnectionPathList().ClearEditsAndMakeExplicit();
                attribute->GetConnectionPathList().GetExplicitItems().push_back(copy.connection);
            }
        }
    }
    if (copy.relationship || !copy.targets.empty()) {
        const SdfRelationshipSpecHandle relationship = SdfRelationshipSpec::New(prim, kTargetsName, /*custom=*/true);
        if (relationship) {
            relationship->GetTargetPathList().ClearEditsAndMakeExplicit();
            for (const SdfPath& target : copy.targets) relationship->GetTargetPathList().GetExplicitItems().push_back(target);
        }
    }
    std::string text;
    layer->ExportToString(&text);
    return text;
}

std::optional<CopiedProperty> propertyFromUsda(const std::string& usda) {
    if (usda.empty()) return std::nullopt;
    const SdfLayerRefPtr layer = SdfLayer::CreateAnonymous("clipboard.usda");
    TfErrorMark mark;
    const bool read = layer->ImportFromString(usda);
    if (!mark.IsClean()) mark.Clear();
    if (!read) return std::nullopt;
    const SdfPath primPath = SdfPath::AbsoluteRootPath().AppendChild(TfToken(kPrimName));
    if (!layer->GetPrimAtPath(primPath)) return std::nullopt;

    CopiedProperty copy;
    const VtDictionary data = layer->GetCustomLayerData();
    copy.from = stringIn(data, kFromKey);
    copy.stage = stringIn(data, kStageKey);
    copy.anchor = stringIn(data, kAnchorKey);
    copy.colorSpace = TfToken(stringIn(data, kColorSpaceKey));
    if (const auto it = data.find(kTimeCodesKey); it != data.end() && it->second.IsHolding<double>()) {
        copy.timeCodesPerSecond = it->second.UncheckedGet<double>();
    }
    if (const SdfAttributeSpecHandle attribute = layer->GetAttributeAtPath(primPath.AppendProperty(TfToken(kPropertyName)))) {
        copy.type = attribute->GetTypeName();
        copy.value = attribute->GetDefaultValue();
        for (const double time : layer->ListTimeSamplesForPath(attribute->GetPath())) {
            VtValue value;
            if (layer->QueryTimeSample(attribute->GetPath(), time, &value)) copy.samples.emplace_back(time, value);
        }
        if (attribute->HasSpline()) copy.spline = attribute->GetSpline();
        const SdfPathVector sources = attribute->GetConnectionPathList().GetAppliedItems();
        if (!sources.empty()) copy.connection = sources.front();
    }
    if (const SdfRelationshipSpecHandle relationship =
            layer->GetRelationshipAtPath(primPath.AppendProperty(TfToken(kTargetsName)))) {
        copy.relationship = true;
        copy.targets = relationship->GetTargetPathList().GetAppliedItems();
    }
    return copy;
}

QString propertyAsText(const CopiedProperty& copy) {
    ++g_textsWritten;
    if (copy.hasValue()) {
        if (arraySize(copy.value) > kTextElementLimit) return QString::fromStdString(formatValue(copy.value, 6, 64));
        return QString::fromStdString(valueAsText(copy.value));
    }
    QStringList lines;
    for (const SdfPath& target : copy.targets) lines << QString::fromStdString(target.GetString());
    if (lines.isEmpty() && !copy.connection.IsEmpty()) lines << QString::fromStdString(copy.connection.GetString());
    return lines.join(QLatin1Char('\n'));
}

SdfPathVector pathsFromText(const QString& text) {
    SdfPathVector paths;
    for (const QString& line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const std::string candidate = line.trimmed().toStdString();
        if (candidate.empty()) continue;
        if (!SdfPath::IsValidPathString(candidate)) return {};
        const SdfPath path(candidate);
        if (!path.IsAbsolutePath() || path == SdfPath::AbsoluteRootPath()) return {};
        paths.push_back(path);
    }
    return paths;
}

QMimeData* propertyMimeData(const CopiedProperty& copy, const QString& text) { return new PropertyMimeData(copy, text); }

std::optional<CopiedProperty> propertyFromMimeData(const QMimeData* data) {
    if (!data) return std::nullopt;
    if (const auto* own = dynamic_cast<const PropertyMimeData*>(data)) return own->copy();
    if (data->hasFormat(QLatin1String(kValueMimeType))) {
        if (std::optional<CopiedProperty> copy = propertyFromUsda(data->data(QLatin1String(kValueMimeType)).toStdString())) {
            return copy;
        }
    }
    if (!data->hasText()) return std::nullopt;
    // Text from anywhere: a string, which converts to what it says. The line break a copied
    // line ends in is no part of it.
    QString text = data->text();
    while (text.endsWith(QLatin1Char('\n')) || text.endsWith(QLatin1Char('\r'))) text.chop(1);
    if (text.isEmpty()) return std::nullopt;
    CopiedProperty copy;
    copy.type = SdfValueTypeNames->String;
    copy.value = VtValue(text.toStdString());
    return copy;
}

void copyProperty(const CopiedProperty& copy, const QString& text) {
    QApplication::clipboard()->setMimeData(propertyMimeData(copy, text));
}

std::optional<CopiedProperty> copiedProperty() { return propertyFromMimeData(QApplication::clipboard()->mimeData()); }

int propertyTextsWritten() { return g_textsWritten.load(); }

}  // namespace usdcc::usd::properties
