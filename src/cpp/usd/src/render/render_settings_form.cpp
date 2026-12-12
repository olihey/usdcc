#include "usdcc/usd/render/render_settings_form.h"

#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/token.h>

#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>

#include <algorithm>
#include <cmath>
#include <memory>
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

RenderSettingsForm::RenderSettingsForm(QWidget* parent) : QWidget(parent), m_form(new QFormLayout(this)) {
    m_resetTip = tr("Back to the default");
}

void RenderSettingsForm::clearRows() {
    m_refreshers.clear();
    m_rows.clear();
    while (m_form->rowCount() > 0) m_form->removeRow(0);
}

void RenderSettingsForm::setMessage(const QString& message) {
    clearRows();
    m_fields.clear();
    m_form->addRow(new QLabel(message, this));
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
        if (!empty.isEmpty()) m_form->addRow(new QLabel(empty, this));
        return;
    }
    std::string group;
    for (const RenderSettingField& field : m_fields) {
        if (field.group != group) {
            group = field.group;
            m_form->addRow(new QLabel(QStringLiteral("<b>%1</b>").arg(text(group).toHtmlEscaped()), this));
        }
        auto* label = new QLabel(text(field.label), this);
        const QString tip = text(field.attribute) + (field.help.empty() ? QString() : QStringLiteral("\n") + text(field.help));
        label->setToolTip(tip);
        auto* row = new QWidget(this);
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
        m_form->addRow(label, row);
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
    refresh();
}

}  // namespace usdcc::render
