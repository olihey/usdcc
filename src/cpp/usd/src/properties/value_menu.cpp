#include "usdcc/usd/properties/value_menu.h"

#include "usdcc/core/qt_text.h"
#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/usd/color_management.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/value_type_info.h"

#include <pxr/base/vt/array.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/types.h>

#include <QAction>
#include <QDir>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd::properties {

using namespace PXR_NS;
using usdcc::core::qs;

namespace {
USDCC_DECLARE_TR_FUNCTION("usdcc::usd::properties::ValueMenu")

// A path relative to the folder `from`, written for a layer in `to` (docs/done/VALUE_CLIPBOARD.md
// decision 3). Any other path stays as it is written.
SdfAssetPath reanchored(const SdfAssetPath& path, const QString& from, const QString& to) {
    const QString written = qs(path.GetAssetPath());
    if (!written.startsWith(QLatin1String("./")) && !written.startsWith(QLatin1String("../"))) return path;
    const QString file = QDir::cleanPath(QDir(from).absoluteFilePath(written));
    return SdfAssetPath(assetPathForFile(file, to).toStdString());
}

VtValue reanchored(const VtValue& value, const CopiedProperty& copy, const EditorHints& hints) {
    const SdfLayerHandle layer = hints.editLayer ? hints.editLayer : hints.anchorLayer;
    if (copy.anchor.empty() || !layer) return value;
    const QString from = qs(copy.anchor);
    const QString to = layerFolder(layer);
    if (!to.isEmpty() && QDir(from) == QDir(to)) return value;
    if (value.IsHolding<SdfAssetPath>()) return VtValue(reanchored(value.UncheckedGet<SdfAssetPath>(), from, to));
    if (value.IsHolding<VtArray<SdfAssetPath>>()) {
        VtArray<SdfAssetPath> paths = value.UncheckedGet<VtArray<SdfAssetPath>>();
        for (SdfAssetPath& path : paths) path = reanchored(path, from, to);
        return VtValue(paths);
    }
    return value;
}

}  // namespace

ValueLimits valueLimits(const EditorHints& hints) {
    ValueLimits limits;
    limits.allowedTokens = hints.allowedTokens;
    for (const auto& [name, number] : hints.intOptions) limits.intOptions.push_back(number);
    limits.hardRange = hints.hardRange;
    limits.targetColorSpace = hints.colorSpace;
    return limits;
}

PasteOffer pasteOffer(const CopiedProperty& copy, const SdfValueTypeName& target, const EditorHints& hints) {
    PasteOffer offer;
    VtValue value = copy.value;
    SdfValueTypeName source = copy.type;
    if (!copy.hasValue()) {
        if (copy.targets.empty()) {
            offer.reason = tr("Nothing to paste");
            return offer;
        }
        // Targets as text: the path, or an element a path.
        if (copy.targets.size() == 1) {
            value = VtValue(copy.targets.front().GetString());
            source = SdfValueTypeNames->String;
        } else {
            VtArray<std::string> paths;
            for (const SdfPath& path : copy.targets) paths.push_back(path.GetString());
            value = VtValue(paths);
            source = SdfValueTypeNames->StringArray;
        }
    }
    ValueLimits limits = valueLimits(hints);
    limits.sourceColorSpace = copy.colorSpace;
    for (const Conversion& way : conversions(value, source, target, limits)) {
        if (way.fidelity == Fidelity::Impossible) {
            offer.reason = qs(way.reason);
            offer.choices.clear();
            break;
        }
        offer.choices.push_back({qs(way.label), reanchored(way.value, copy, hints), way.fidelity});
    }
    return offer;
}

QString pasteChoiceText(const PasteChoice& choice) {
    QString value = qs(formatValue(choice.value, 3, 3));
    if (value.size() > 48) value = value.left(47) + QChar(0x2026);
    return choice.label.isEmpty() ? value : choice.label + QStringLiteral(": ") + value;
}

std::optional<Swatch> swatchOf(const VtValue& value, const SdfValueTypeName& type, const TfToken& colorSpace) {
    const ValueTypeInfo info = ValueTypeInfo::classify(type);
    if (info.role != SdfValueRoleNames->Color || info.components < 3) return std::nullopt;
    const VtValue first = info.isArray ? arrayElement(value, 0) : value;
    const std::vector<double> numbers = numericComponents(first);
    if (numbers.size() < 3) return std::nullopt;
    const std::array<float, 3> working = ColorManagement::usdToWorking(
        {static_cast<float>(numbers[0]), static_cast<float>(numbers[1]), static_cast<float>(numbers[2])}, colorSpace.GetString());
    const std::array<float, 3> shown = ColorManagement::instance().toPicker(working);
    // As the row's swatch: 0-1, and a mark for more.
    constexpr float kSlack = 0.5f / 255.0f;
    Swatch swatch;
    swatch.outOfRange = std::any_of(shown.begin(), shown.end(), [](float v) { return v > 1.0f + kSlack || v < -kSlack; });
    swatch.color.setRgbF(std::clamp(shown[0], 0.0f, 1.0f), std::clamp(shown[1], 0.0f, 1.0f), std::clamp(shown[2], 0.0f, 1.0f));
    return swatch;
}

QIcon swatchIcon(const VtValue& value, const SdfValueTypeName& type, const TfToken& colorSpace) {
    const std::optional<Swatch> swatch = swatchOf(value, type, colorSpace);
    if (!swatch) return {};
    const int side = usdcc::ui::scaled::pixels(14);
    QPixmap pixmap(side, side);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF rect = QRectF(pixmap.rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath shape;
    shape.addRoundedRect(rect, 2.0, 2.0);
    painter.fillPath(shape, swatch->color);
    if (swatch->outOfRange) {
        // The swatch's corner triangle, light or dark against the color.
        const qreal size = rect.width() * 0.45;
        QPainterPath corner;
        corner.moveTo(rect.topRight());
        corner.lineTo(rect.topRight() - QPointF(size, 0));
        corner.lineTo(rect.topRight() + QPointF(0, size));
        corner.closeSubpath();
        painter.setClipPath(shape);
        painter.fillPath(corner, swatch->color.lightness() > 128 ? Qt::black : Qt::white);
    }
    return QIcon(pixmap);
}

CopiedProperty copyOf(const PropertyEditor* editor, const ValueMenuOptions& options) {
    CopiedProperty copy;
    copy.type = editor->typeInfo().typeName;
    copy.value = editor->value();
    copy.from = options.from.toStdString();
    copy.colorSpace = editor->hints().colorSpace;
    copy.anchor = layerFolder(editor->hints().anchorLayer).toStdString();
    if (options.details) options.details(copy);
    return copy;
}

void addNoPaste(QMenu* menu, const QString& why) {
    menu->setToolTipsVisible(true);
    QAction* paste = menu->addAction(tr("Paste Value"));
    paste->setObjectName(QStringLiteral("pasteValue"));
    paste->setEnabled(false);
    paste->setToolTip(why);
}

void addPasteActions(QMenu* menu, const PasteOffer& offer, const SdfValueTypeName& copiedType, const SdfValueTypeName& type,
                     const TfToken& colorSpace, std::function<void(const VtValue&)> paste) {
    if (offer.choices.empty()) return addNoPaste(menu, offer.reason);
    const auto pasteAction = [&](QMenu* into, const QString& text, const PasteChoice& choice) {
        return into->addAction(swatchIcon(choice.value, type, colorSpace), text, menu, [paste, value = choice.value]() { paste(value); });
    };
    if (offer.direct()) {
        const PasteChoice& choice = offer.choices.front();
        QString text = tr("Paste Value");
        const std::string from = copiedType ? copiedType.GetAsToken().GetString() : std::string();
        const std::string to = type.GetAsToken().GetString();
        if (choice.fidelity != Fidelity::Same && !from.empty() && from != to) {
            text = tr("Paste Value (%1 %2 %3)").arg(qs(from), QString(QChar(0x2192)), qs(to));
        }
        pasteAction(menu, text, choice)->setObjectName(QStringLiteral("pasteValue"));
        return;
    }
    // Something is lost, or there is a choice: each way shows the value it gives.
    const bool lossy = std::any_of(offer.choices.begin(), offer.choices.end(),
                                   [](const PasteChoice& choice) { return choice.fidelity == Fidelity::Lossy; });
    QMenu* ways = menu->addMenu(lossy ? tr("Paste Converted") : tr("Paste Value"));
    ways->setObjectName(QStringLiteral("pasteConverted"));
    ways->setToolTipsVisible(true);
    for (const PasteChoice& choice : offer.choices) pasteAction(ways, pasteChoiceText(choice), choice);
}

void addValueActions(QMenu* menu, PropertyEditor* editor, const ValueMenuOptions& options) {
    menu->setToolTipsVisible(true);
    const QPointer<PropertyEditor> target(editor);
    QAction* copy = menu->addAction(tr("Copy Value"), editor, [target, options]() {
        if (!target) return;
        const CopiedProperty copied = copyOf(target, options);
        if (!copied.empty()) copyProperty(copied);
    });
    copy->setObjectName(QStringLiteral("copyValue"));
    if (!options.paste) return;

    if (!options.whyNotPaste.isEmpty()) return addNoPaste(menu, options.whyNotPaste);
    if (editor->isReadOnly()) return addNoPaste(menu, tr("This value is read-only"));
    const std::optional<CopiedProperty> copied = copiedProperty();
    if (!copied || (!copied->hasValue() && copied->targets.empty())) return addNoPaste(menu, tr("Nothing to paste"));

    const SdfValueTypeName type = editor->typeInfo().typeName;
    addPasteActions(menu, pasteOffer(*copied, type, editor->hints()), copied->hasValue() ? copied->type : SdfValueTypeName(), type,
                    editor->hints().colorSpace, [target](const VtValue& value) {
                        if (target) target->applyValue(value, tr("Paste %1"));
                    });
}

}  // namespace usdcc::usd::properties
