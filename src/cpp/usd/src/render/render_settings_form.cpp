#include "usdcc/usd/render/render_settings_form.h"

#include "setting_sections.h"
#include "usdcc/ui/category_section.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/properties/value_clipboard.h"
#include "usdcc/usd/properties/value_menu.h"

#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/token.h>

#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFontMetrics>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <string>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::render {

namespace {

QString text(const std::string& s) { return QString::fromStdString(s); }

bool isNumber(const VtValue& value) {
    return value.IsHolding<int>() || value.IsHolding<unsigned int>() || value.IsHolding<float>() ||
           value.IsHolding<double>() || value.IsHolding<long>() || value.IsHolding<long long>() ||
           value.IsHolding<int64_t>() || value.IsHolding<uint64_t>();
}

std::optional<double> numberOf(const VtValue& value) {
    if (!isNumber(value)) return std::nullopt;
    const VtValue cast = VtValue::Cast<double>(value);
    if (!cast.IsHolding<double>()) return std::nullopt;
    return cast.UncheckedGet<double>();
}

std::optional<std::string> textOf(const VtValue& value) {
    if (value.IsHolding<std::string>()) return value.UncheckedGet<std::string>();
    if (value.IsHolding<TfToken>()) return value.UncheckedGet<TfToken>().GetString();
    return std::nullopt;
}

double asDouble(const VtValue& value, double fallback = 0.0) {
    if (const std::optional<double> number = numberOf(value)) return *number;
    if (value.IsHolding<bool>()) return value.UncheckedGet<bool>() ? 1.0 : 0.0;
    return fallback;
}

std::string asString(const VtValue& value) { return textOf(value).value_or(std::string()); }

// The USD type a field's value has on the clipboard.
SdfValueTypeName clipboardType(const RenderSettingField& field) {
    using Type = RenderSettingField::Type;
    switch (field.type) {
        case Type::Bool: return SdfValueTypeNames->Bool;
        case Type::Int: return SdfValueTypeNames->Int;
        case Type::Float: return SdfValueTypeNames->Double;
        case Type::Color: return SdfValueTypeNames->Color3f;
        case Type::Choice: return SdfValueTypeNames->Token;
        case Type::String:
        default: return SdfValueTypeNames->String;
    }
}

// `value` as that type.
VtValue clipboardValue(const RenderSettingField& field, const VtValue& value) {
    using Type = RenderSettingField::Type;
    switch (field.type) {
        case Type::Bool: return VtValue(asDouble(value) != 0.0);
        case Type::Int: return VtValue(static_cast<int>(std::lround(asDouble(value))));
        case Type::Float: return VtValue(asDouble(value));
        case Type::Color: {
            const VtValue cast = VtValue::Cast<GfVec3f>(value);
            return cast.IsHolding<GfVec3f>() ? cast : VtValue();
        }
        case Type::Choice: return VtValue(TfToken(asString(value)));
        case Type::String:
        default: return VtValue(asString(value));
    }
}

}  // namespace

std::optional<VtValue> fieldValueOf(const RenderSettingField& field, const VtValue& value) {
    using Type = RenderSettingField::Type;
    const VtValue& like = field.defaultValue;
    const auto inRange = [&field](double number) {
        return !field.hasRange || (number >= field.minimum - 1e-9 && number <= field.maximum + 1e-9);
    };
    switch (field.type) {
        case Type::Bool:
            if (value.IsHolding<bool>()) return value;
            return std::nullopt;
        case Type::Int:
        case Type::Float: {
            std::optional<double> number = numberOf(value);
            if (!number || !std::isfinite(*number) || !inRange(*number)) return std::nullopt;
            if (field.type == Type::Int && std::floor(*number) != *number) return std::nullopt;
            if (like.IsHolding<unsigned int>()) {
                if (*number < 0) return std::nullopt;
                return VtValue(static_cast<unsigned int>(*number));
            }
            if (like.IsHolding<double>()) return VtValue(*number);
            if (like.IsHolding<float>() || (like.IsEmpty() && field.type == Type::Float)) return VtValue(static_cast<float>(*number));
            if (like.IsHolding<int>() || like.IsEmpty()) return VtValue(static_cast<int>(*number));
            return std::nullopt;
        }
        case Type::Choice: {
            const std::optional<std::string> chosen = textOf(value);
            if (!chosen || std::find(field.choices.begin(), field.choices.end(), *chosen) == field.choices.end()) {
                return std::nullopt;
            }
            if (like.IsHolding<TfToken>()) return VtValue(TfToken(*chosen));
            return VtValue(*chosen);
        }
        case Type::Color: {
            if (value.IsHolding<GfVec3f>()) return value;
            if (value.IsHolding<GfVec3d>()) return VtValue(GfVec3f(value.UncheckedGet<GfVec3d>()));
            return std::nullopt;
        }
        case Type::String:
        default: {
            const std::optional<std::string> string = textOf(value);
            if (!string) return std::nullopt;
            if (like.IsHolding<TfToken>()) return VtValue(TfToken(*string));
            return VtValue(*string);
        }
    }
}

RenderSettingsForm::RenderSettingsForm(QWidget* parent) : QWidget(parent), m_layout(new QVBoxLayout(this)) {
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(0);
    // In a row of its own with the margins the rows have. Hidden, the row takes no room.
    m_groupSwitch = new QCheckBox(tr("Show in groups"), this);
    m_groupSwitch->setObjectName(QStringLiteral("renderSettingsGrouped"));
    m_groupSwitch->setToolTip(tr("Off: the settings as the renderer lists them. The same switch as Settings > Renderers > Group settings."));
    m_groupSwitch->hide();
    connect(m_groupSwitch, &QCheckBox::clicked, this, [this](bool grouped) {
        if (m_groupedClicked) m_groupedClicked(grouped);
    });
    auto* switchRow = new QHBoxLayout;
    switchRow->setContentsMargins(style()->pixelMetric(QStyle::PM_LayoutLeftMargin), style()->pixelMetric(QStyle::PM_LayoutTopMargin),
                                  style()->pixelMetric(QStyle::PM_LayoutRightMargin), 0);
    switchRow->addWidget(m_groupSwitch);
    switchRow->addStretch(1);
    m_layout->addLayout(switchRow);
    auto* plain = new QWidget(this);
    m_form = new QFormLayout(plain);
    m_layout->addWidget(plain);
    m_sectionLayout = new QVBoxLayout;
    m_sectionLayout->setContentsMargins(0, 0, 0, 0);
    m_sectionLayout->setSpacing(0);
    m_layout->addLayout(m_sectionLayout);
    m_layout->addStretch(1);
    m_resetTip = tr("Back to the default");
}

void RenderSettingsForm::populateFieldMenu(QMenu* menu, const RenderSettingField& field) {
    using namespace usdcc::usd::properties;
    const SdfValueTypeName type = clipboardType(field);
    menu->setToolTipsVisible(true);
    QAction* copy = menu->addAction(tr("Copy Value"), this, [this, field, type]() {
        const VtValue shown = m_current ? m_current(field).second : VtValue();
        CopiedProperty copied;
        copied.type = type;
        copied.value = clipboardValue(field, shown.IsEmpty() ? field.defaultValue : shown);
        copied.from = field.attribute;
        if (copied.hasValue()) copyProperty(copied);
    });
    copy->setObjectName(QStringLiteral("copyValue"));

    if (!m_rowsEnabled || !m_edited) return addNoPaste(menu, tr("This value is read-only"));
    const std::optional<CopiedProperty> copied = copiedProperty();
    if (!copied || !copied->hasValue()) return addNoPaste(menu, tr("Nothing to paste"));
    EditorHints hints;
    if (field.hasRange) hints.hardRange = std::make_pair(field.minimum, field.maximum);
    if (field.type == RenderSettingField::Type::Choice) {
        for (const std::string& choice : field.choices) hints.allowedTokens.emplace_back(choice);
    }
    PasteOffer offer = pasteOffer(*copied, type, hints);
    // What the field itself won't take is no way to paste.
    std::erase_if(offer.choices, [&field](const PasteChoice& choice) { return !fieldValueOf(field, choice.value); });
    if (offer.choices.empty() && offer.reason.isEmpty()) offer.reason = tr("This setting can't take the value");
    addPasteActions(menu, offer, copied->type, type, TfToken(), [this, field](const VtValue& value) {
        // A choice is text in its widget, and so for edited().
        m_edited(field, value.IsHolding<TfToken>() ? VtValue(value.UncheckedGet<TfToken>().GetString()) : value);
        refresh();
    });
}

RenderSettingsForm::~RenderSettingsForm() = default;

void RenderSettingsForm::setGroupSwitch(bool shown, bool grouped) {
    m_groupSwitch->setVisible(shown);
    m_groupSwitch->setChecked(grouped);
}

void RenderSettingsForm::setGroupedClicked(std::function<void(bool)> clicked) { m_groupedClicked = std::move(clicked); }

void RenderSettingsForm::setSections(const QString& stateKey, std::vector<std::string> folded) {
    m_useSections = true;
    m_stateKey = stateKey;
    m_folded = std::move(folded);
}

void RenderSettingsForm::clearRows() {
    m_refreshers.clear();
    m_rows.clear();
    while (m_form->rowCount() > 0) m_form->removeRow(0);
    m_groupRows.clear();
    m_sections.reset();
    // A section takes the sections inside it, and their rows, with it.
    while (QLayoutItem* item = m_sectionLayout->takeAt(0)) {
        delete item->widget();
        delete item;
    }
}

QFormLayout* RenderSettingsForm::rowsOf(const std::string& group) {
    if (!m_useSections || group.empty()) return m_form;
    for (const auto& [name, rows] : m_groupRows) {
        if (name == group) return rows;
    }
    if (!m_sections) {
        m_sections = std::make_unique<SettingSections>(m_sectionLayout, this, m_stateKey);
        m_sections->setFoldedByDefault(std::set<std::string>(m_folded.begin(), m_folded.end()));
    }
    ui::CategorySection* section = m_sections->section(group);
    auto* holder = new QWidget(section);
    auto* rows = new QFormLayout(holder);
    rows->setContentsMargins(0, 0, 0, 0);
    section->addRow(holder);
    m_groupRows.emplace_back(group, rows);
    return rows;
}

void RenderSettingsForm::setMessage(const QString& message) {
    clearRows();
    m_fields.clear();
    m_form->addRow(new QLabel(message, m_form->parentWidget()));
    m_form->parentWidget()->setVisible(true);
}

void RenderSettingsForm::setRowsEnabled(bool enabled) {
    m_rowsEnabled = enabled;
    for (QWidget* row : m_rows) row->setEnabled(enabled);
}

void RenderSettingsForm::refresh() {
    for (const auto& refresher : m_refreshers) refresher();
}

void RenderSettingsForm::setFields(std::vector<RenderSettingField> fields, const QString& empty) {
    clearRows();
    m_fields = std::move(fields);
    if (m_fields.empty()) {
        if (!empty.isEmpty()) m_form->addRow(new QLabel(empty, m_form->parentWidget()));
        m_form->parentWidget()->setVisible(m_form->rowCount() > 0);
        return;
    }
    std::string group;
    std::vector<QLabel*> labels;
    for (const RenderSettingField& field : m_fields) {
        if (field.hidden) continue;
        QFormLayout* rows = rowsOf(field.group);
        QWidget* holder = rows->parentWidget();
        if (!m_useSections && field.group != group) {
            group = field.group;
            // A group inside another, as "Light Paths / Max Bounces".
            const QString heading = text(group).replace(QLatin1Char(':'), QStringLiteral(" / "));
            rows->addRow(new QLabel(QStringLiteral("<b>%1</b>").arg(heading.toHtmlEscaped()), holder));
        }
        auto* label = new QLabel(text(field.label), holder);
        labels.push_back(label);
        const QString tip = text(field.attribute) + (field.help.empty() ? QString() : QStringLiteral("\n") + text(field.help));
        label->setToolTip(tip);
        label->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(label, &QLabel::customContextMenuRequested, this, [this, field, label](const QPoint& pos) {
            QMenu menu(window());
            populateFieldMenu(&menu, field);
            menu.exec(label->mapToGlobal(pos));
        });
        auto* row = new QWidget(holder);
        row->setObjectName(QStringLiteral("renderSetting_%1").arg(text(field.attribute)));
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        auto* reset = new QToolButton(row);
        reset->setText(QStringLiteral("↺"));
        reset->setToolTip(m_resetTip.contains(QStringLiteral("%1")) ? m_resetTip.arg(text(field.attribute)) : m_resetTip);
        reset->setAutoRaise(true);

        const auto setValue = [this, field](const VtValue& value) {
            if (m_refreshing || !m_edited) return;
            m_edited(field, value);
        };
        std::function<void(const VtValue&)> show;
        using Type = RenderSettingField::Type;
        switch (field.type) {
            case Type::Bool: {
                auto* box = new QCheckBox(row);
                connect(box, &QCheckBox::toggled, this, [setValue](bool on) { setValue(VtValue(on)); });
                // Named, not read from the temporary: UncheckedGet() on a temporary VtValue moves
                // the value out by swapping it with a bool it never set (found by UBSan).
                show = [box](const VtValue& v) {
                    const VtValue cast = VtValue::Cast<bool>(v);
                    box->setChecked(cast.IsHolding<bool>() && cast.UncheckedGet<bool>());
                };
                rowLayout->addWidget(box);
                break;
            }
            case Type::Int: {
                auto* box = new QSpinBox(row);
                box->setRange(field.hasRange ? static_cast<int>(field.minimum) : -1000000000,
                              field.hasRange ? static_cast<int>(field.maximum) : 1000000000);
                connect(box, &QSpinBox::editingFinished, this, [setValue, box]() { setValue(VtValue(box->value())); });
                show = [box](const VtValue& v) { box->setValue(static_cast<int>(std::lround(asDouble(v)))); };
                rowLayout->addWidget(box, 1);
                break;
            }
            case Type::Float: {
                auto* box = new QDoubleSpinBox(row);
                box->setDecimals(4);
                box->setRange(field.hasRange ? field.minimum : -1e9, field.hasRange ? field.maximum : 1e9);
                box->setSingleStep(0.1);
                connect(box, &QDoubleSpinBox::editingFinished, this, [setValue, box]() { setValue(VtValue(box->value())); });
                show = [box](const VtValue& v) { box->setValue(asDouble(v)); };
                rowLayout->addWidget(box, 1);
                break;
            }
            case Type::Choice: {
                auto* box = new QComboBox(row);
                for (const std::string& choice : field.choices) box->addItem(text(choice));
                connect(box, &QComboBox::activated, this, [setValue, box](int) { setValue(VtValue(box->currentText().toStdString())); });
                show = [box](const VtValue& v) { box->setCurrentIndex(std::max(0, box->findText(text(asString(v))))); };
                rowLayout->addWidget(box, 1);
                break;
            }
            case Type::Color: {
                auto* button = new QPushButton(row);
                button->setFixedWidth(48);
                auto color = std::make_shared<GfVec3f>(1.0f, 1.0f, 1.0f);
                connect(button, &QPushButton::clicked, this, [setValue, button, color]() {
                    const QColor chosen = QColorDialog::getColor(QColor::fromRgbF((*color)[0], (*color)[1], (*color)[2]), button);
                    if (chosen.isValid()) setValue(VtValue(GfVec3f(chosen.redF(), chosen.greenF(), chosen.blueF())));
                });
                show = [button, color](const VtValue& v) {
                    const VtValue cast = VtValue::Cast<GfVec3f>(v);
                    if (cast.IsHolding<GfVec3f>()) *color = cast.UncheckedGet<GfVec3f>();
                    button->setStyleSheet(QStringLiteral("background-color: %1;")
                                              .arg(QColor::fromRgbF(std::clamp((*color)[0], 0.0f, 1.0f), std::clamp((*color)[1], 0.0f, 1.0f),
                                                                    std::clamp((*color)[2], 0.0f, 1.0f))
                                                       .name()));
                };
                rowLayout->addWidget(button);
                rowLayout->addStretch(1);
                break;
            }
            case Type::String:
            default: {
                auto* line = new QLineEdit(row);
                connect(line, &QLineEdit::editingFinished, this, [setValue, line]() { setValue(VtValue(line->text().toStdString())); });
                show = [line](const VtValue& v) { line->setText(text(asString(v))); };
                rowLayout->addWidget(line, 1);
                break;
            }
        }
        rowLayout->addWidget(reset);
        connect(reset, &QToolButton::clicked, this, [this, field]() {
            if (m_reset) m_reset(field);
        });
        row->setToolTip(tip);
        row->setEnabled(m_rowsEnabled);
        rows->addRow(label, row);
        m_rows.push_back(row);
        m_refreshers.push_back([this, field, show, label, reset]() {
            const auto [isSet, value] = m_current ? m_current(field) : std::make_pair(false, field.defaultValue);
            const bool wasRefreshing = m_refreshing;
            m_refreshing = true;
            show(value.IsEmpty() ? field.defaultValue : value);
            m_refreshing = wasRefreshing;
            QFont font = label->font();
            font.setBold(isSet);
            label->setFont(font);
            reset->setEnabled(isSet);
        });
    }
    if (m_useSections) {
        // One width for every label, the one of the widest when it is bold (a set field's is), so
        // that the editors of one section start where the next one's do.
        int labelWidth = 0;
        for (const QLabel* label : labels) {
            QFont bold = label->font();
            bold.setBold(true);
            labelWidth = std::max(labelWidth, QFontMetrics(bold).horizontalAdvance(label->text()));
        }
        for (QLabel* label : labels) label->setMinimumWidth(labelWidth);
    }
    // Without a row of no group, its margins would be a gap above the first section.
    m_form->parentWidget()->setVisible(m_form->rowCount() > 0);
    refresh();
}

}  // namespace usdcc::render
