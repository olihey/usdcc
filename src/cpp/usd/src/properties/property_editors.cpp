#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/ui/theme.h"

#include "usdcc/ui/app_settings.h"
#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/assets/context.h"
#include "usdcc/assets/no_wait.h"
#include "usdcc/usd/asset_answers.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/asset_settings.h"
#include "usdcc/usd/asset_path_menu.h"
#include "usdcc/usd/asset_picker.h"
#include "usdcc/usd/color_management.h"
#include "usdcc/usd/file_drop.h"
#include "usdcc/usd/properties/array_editor_dialog.h"
#include "usdcc/usd/properties/color_swatch.h"
#include "usdcc/usd/properties/number_field.h"
#include "usdcc/usd/properties/property_row.h"
#include "usdcc/usd/properties/property_style.h"

#include <pxr/base/tf/errorMark.h>
#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/layerUtils.h>
#include <pxr/usd/sdf/pathExpression.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/attributeLimits.h>
#include <pxr/usd/usd/colorSpaceAPI.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>

namespace usdcc::usd::properties {

using namespace PXR_NS;

// --- Hints / base ----------------------------------------------------------

namespace {
std::optional<std::pair<double, double>> rangeOf(const UsdAttributeLimits& limits) {
    if (!limits || !limits.HasAuthoredMinimum() || !limits.HasAuthoredMaximum()) {
        return std::nullopt;
    }
    const std::vector<double> lo = numericComponents(limits.GetMinimum());
    const std::vector<double> hi = numericComponents(limits.GetMaximum());
    if (lo.size() != 1 || hi.size() != 1 || !(hi[0] > lo[0])) {
        return std::nullopt;
    }
    return std::make_pair(lo[0], hi[0]);
}
}  // namespace

EditorHints EditorHints::forAttribute(const UsdAttribute& attribute) {
    EditorHints hints;
    if (!attribute) {
        return hints;
    }
    VtTokenArray allowed;
    if (attribute.GetMetadata(SdfFieldKeys->AllowedTokens, &allowed)) {
        hints.allowedTokens.assign(allowed.begin(), allowed.end());
    }
    hints.softRange = rangeOf(attribute.GetSoftLimits());
    hints.hardRange = rangeOf(attribute.GetHardLimits());
    // The layer with the strongest opinion is what an authored asset path is
    // relative to.
    for (const auto& spec : attribute.GetPropertyStack()) {
        if (spec) {
            hints.anchorLayer = spec->GetLayer();
            break;
        }
    }
    if (!hints.anchorLayer) {
        hints.anchorLayer = attribute.GetStage()->GetEditTarget().GetLayer();
    }
    hints.editLayer = attribute.GetStage()->GetEditTarget().GetLayer();
    hints.resolverContext = attribute.GetStage()->GetPathResolverContext();
    if (attribute.GetRoleName() == SdfValueRoleNames->Color) {
        hints.colorSpace = UsdColorSpaceAPI::ComputeColorSpaceName(attribute);
    }
    return hints;
}

PropertyEditor::PropertyEditor(ValueTypeInfo info, QWidget* parent) : QWidget(parent), m_info(std::move(info)) {}

void PropertyEditor::setReadOnly(bool readOnly) { m_readOnly = readOnly; }

void PropertyEditor::emitSingleEdit(const VtValue& value) {
    Q_EMIT editStarted();
    Q_EMIT valueEdited(value);
    Q_EMIT editFinished();
}

bool PropertyEditor::applyValue(const VtValue& value, const QString& description) {
    if (m_readOnly || value.IsEmpty()) return false;
    setValue(value);
    m_editDescription = description;
    emitSingleEdit(value);
    m_editDescription.clear();
    return true;
}

namespace {

QHBoxLayout* rowLayout(QWidget* parent, int spacing = 4) {
    auto* layout = new QHBoxLayout(parent);
    layout->setContentsMargins(0, 0, 0, 0);
    usdcc::ui::scaled::spacing(layout, spacing);
    return layout;
}

// A label showing a value must never widen its row: let it shrink (clipping
// the text; the full text is in its tooltip) instead of growing to fit.
QLabel* valueLabel(QWidget* parent) {
    auto* label = new QLabel(parent);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    label->setMinimumWidth(0);
    return label;
}

QColor labelColor(const std::string& label, bool quaternion) {
    if (quaternion && label == "W") return style::axisW();
    if (label == "X" || label == "R" || label == "U") return style::axisX();
    if (label == "Y" || label == "G" || label == "V") return style::axisY();
    if (label == "Z" || label == "B" || (label == "W" && !quaternion)) return style::axisZ();
    return style::axisW();  // A
}

// Range and stepping for one number of the given kind.
void configureNumber(NumberField* field, const ValueTypeInfo& info, int decimals) {
    switch (info.scalarKind) {
        case ScalarKind::UChar:
            field->setRange(0, 255);
            break;
        case ScalarKind::UInt:
            field->setRange(0, std::numeric_limits<unsigned int>::max());
            break;
        case ScalarKind::UInt64:
            field->setRange(0, static_cast<double>(std::numeric_limits<uint64_t>::max()));
            break;
        case ScalarKind::Int:
            field->setRange(std::numeric_limits<int>::lowest(), std::numeric_limits<int>::max());
            break;
        case ScalarKind::Half:
            field->setRange(-65504.0, 65504.0);
            break;
        default:
            break;
    }
    field->setInteger(info.isInteger());
    field->setDecimals(decimals);
    field->setStep(info.isInteger() ? 0.1 : 0.01);
}

// --- Bool ------------------------------------------------------------------

class BoolEditor : public PropertyEditor {
public:
    BoolEditor(const ValueTypeInfo& info, QWidget* parent) : PropertyEditor(info, parent) {
        auto* layout = rowLayout(this);
        m_check = new QCheckBox(this);
        layout->addWidget(m_check);
        layout->addStretch(1);
        connect(m_check, &QCheckBox::clicked, this, [this](bool on) { emitSingleEdit(VtValue(on)); });
    }
    void setValue(const VtValue& value) override {
        m_check->setChecked(value.IsHolding<bool>() && value.UncheckedGet<bool>());
    }
    VtValue value() const override { return VtValue(m_check->isChecked()); }
    void setReadOnly(bool readOnly) override {
        PropertyEditor::setReadOnly(readOnly);
        m_check->setEnabled(!readOnly);
    }

private:
    QCheckBox* m_check;
};

// --- Numbers: scalars, vectors, quaternions, colors ---------------------------

class NumericEditor : public PropertyEditor {
public:
    NumericEditor(const ValueTypeInfo& info, const EditorHints& hints, QWidget* parent)
        : PropertyEditor(info, parent), m_numbers(static_cast<size_t>(info.numberCount()), 0.0), m_colorSpace(hints.colorSpace.GetString()) {
        auto* layout = rowLayout(this);
        const bool isColor = info.role == SdfValueRoleNames->Color;
        if (isColor) {
            m_swatch = new ColorSwatch(this);
            m_swatch->setShowAlpha(info.components == 4);
            layout->addWidget(m_swatch);
            connect(m_swatch, &ColorSwatch::editStarted, this, &PropertyEditor::editStarted);
            connect(m_swatch, &ColorSwatch::editFinished, this, &PropertyEditor::editFinished);
            connect(m_swatch, &ColorSwatch::editCanceled, this, &PropertyEditor::editCanceled);
            connect(m_swatch, &ColorSwatch::colorEdited, this, [this](const QColor& c) {
                // Picked in the picking space; stored in the attribute's own (§7).
                const auto& color = ColorManagement::instance();
                const std::array<float, 3> working =
                    color.fromPicker({static_cast<float>(c.redF()), static_cast<float>(c.greenF()),
                                      static_cast<float>(c.blueF())});
                const std::array<float, 3> stored = ColorManagement::workingToUsd(working, m_colorSpace);
                for (size_t i = 0; i < 3; ++i) m_numbers[i] = stored[i];
                if (m_numbers.size() == 4) {
                    m_numbers[3] = c.alphaF();
                }
                syncFields();
                Q_EMIT valueEdited(makeNumericValue(m_info.scalarTypeName, m_numbers));
            });
            // Settings > Color Management changes what the swatch shows.
            usdcc::ui::onSettingsChanged(this, [this](const std::string& key) {
                if (isColorManagementKey(key)) syncSwatch();
            });
        }

        const std::vector<std::string> labels = info.componentLabels();
        const bool scalar = info.shape == ValueShape::Scalar;
        const int decimals = scalar ? 3 : 2;
        for (int i = 0; i < info.numberCount(); ++i) {
            auto* field = new NumberField(this);
            configureNumber(field, info, decimals);
            if (i < static_cast<int>(labels.size())) {
                field->setPrefix(QString::fromStdString(labels[i]),
                                 labelColor(labels[i], info.shape == ValueShape::Quaternion));
            }
            if (scalar) {
                field->setSuffix(hints.suffix);
                if (hints.hardRange) {
                    field->setRange(hints.hardRange->first, hints.hardRange->second);
                }
                if (hints.softRange) {
                    field->setSliderRange(hints.softRange->first, hints.softRange->second);
                }
            } else if (!hints.suffix.isEmpty()) {
                field->setSuffix(hints.suffix);
            }
            layout->addWidget(field, 1);
            m_fields.push_back(field);
            connect(field, &NumberField::editStarted, this, &PropertyEditor::editStarted);
            connect(field, &NumberField::editFinished, this, &PropertyEditor::editFinished);
            connect(field, &NumberField::editCanceled, this, &PropertyEditor::editCanceled);
            connect(field, &NumberField::valueEdited, this, [this, i](double v) {
                m_numbers[static_cast<size_t>(i)] = v;
                syncSwatch();
                Q_EMIT valueEdited(makeNumericValue(m_info.scalarTypeName, m_numbers));
            });
        }
    }

    void setValue(const VtValue& value) override {
        const std::vector<double> numbers = numericComponents(value);
        if (numbers.size() == m_numbers.size()) {
            m_numbers = numbers;
        }
        syncFields();
        syncSwatch();
    }
    VtValue value() const override { return makeNumericValue(m_info.scalarTypeName, m_numbers); }
    void setReadOnly(bool readOnly) override {
        PropertyEditor::setReadOnly(readOnly);
        for (auto* f : m_fields) f->setReadOnly(readOnly);
        if (m_swatch) m_swatch->setReadOnly(readOnly);
    }

private:
    void syncFields() {
        for (size_t i = 0; i < m_fields.size(); ++i) m_fields[i]->setValue(m_numbers[i]);
    }
    void syncSwatch() {
        if (!m_swatch) return;
        const std::array<float, 3> working = ColorManagement::usdToWorking(
            {static_cast<float>(m_numbers[0]), static_cast<float>(m_numbers[1]), static_cast<float>(m_numbers[2])},
            m_colorSpace);
        const std::array<float, 3> shown = ColorManagement::instance().toPicker(working);
        // A swatch shows 0-1; more (an emission, a light's color times intensity) is marked.
        constexpr float kSlack = 0.5f / 255.0f;
        const bool outOfRange = std::any_of(shown.begin(), shown.end(),
                                            [](float v) { return v > 1.0f + kSlack || v < -kSlack; });
        QColor c;
        c.setRgbF(std::clamp(shown[0], 0.0f, 1.0f), std::clamp(shown[1], 0.0f, 1.0f), std::clamp(shown[2], 0.0f, 1.0f),
                  m_numbers.size() == 4 ? static_cast<float>(std::clamp(m_numbers[3], 0.0, 1.0)) : 1.0f);
        m_swatch->setColor(c);
        m_swatch->setOutOfRange(outOfRange);
        QString tip = tr("Click to pick a color.");
        if (!m_colorSpace.empty()) tip += tr(" The values are in %1.").arg(QString::fromStdString(m_colorSpace));
        if (outOfRange) tip += tr(" Brighter than the swatch can show: type values above 1 in the fields.");
        m_swatch->setToolTip(tip);
    }

    std::vector<double> m_numbers;
    std::string m_colorSpace;  // the attribute's OpenUSD color space; "" for the working space
    std::vector<NumberField*> m_fields;
    ColorSwatch* m_swatch = nullptr;
};

// --- Matrices ----------------------------------------------------------------

class MatrixEditor : public PropertyEditor {
public:
    MatrixEditor(const ValueTypeInfo& info, QWidget* parent)
        : PropertyEditor(info, parent), m_numbers(static_cast<size_t>(info.numberCount()), 0.0) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        usdcc::ui::scaled::spacing(layout, 3);

        auto* header = new QWidget(this);
        auto* headerLayout = rowLayout(header);
        m_toggle = new QToolButton(header);
        m_toggle->setObjectName(QStringLiteral("propertyDisclosure"));
        m_toggle->setCheckable(true);
        m_toggle->setAutoRaise(true);
        m_toggle->setArrowType(Qt::RightArrow);
        m_toggle->setToolTip(tr("Show all %1 values").arg(info.numberCount()));
        m_summary = valueLabel(header);
        // The read-only look (theme/app.qss): it's edited in the grid below.
        m_summary->setObjectName(QStringLiteral("propertyMatrixSummary"));
        headerLayout->addWidget(m_toggle);
        headerLayout->addWidget(m_summary, 1);
        layout->addWidget(header);

        m_grid = new QWidget(this);
        auto* grid = new QGridLayout(m_grid);
        grid->setContentsMargins(0, 0, 0, 0);
        usdcc::ui::scaled::spacing(grid, 3);
        const int n = info.components;
        for (int r = 0; r < n; ++r) {
            for (int c = 0; c < n; ++c) {
                auto* field = new NumberField(m_grid);
                configureNumber(field, info, 3);
                grid->addWidget(field, r, c);
                const size_t index = static_cast<size_t>(r) * n + c;
                m_fields.push_back(field);
                connect(field, &NumberField::editStarted, this, &PropertyEditor::editStarted);
                connect(field, &NumberField::editFinished, this, &PropertyEditor::editFinished);
                connect(field, &NumberField::editCanceled, this, &PropertyEditor::editCanceled);
                connect(field, &NumberField::valueEdited, this, [this, index](double v) {
                    m_numbers[index] = v;
                    updateSummary();
                    Q_EMIT valueEdited(makeNumericValue(m_info.scalarTypeName, m_numbers));
                });
            }
        }
        m_grid->setVisible(false);
        layout->addWidget(m_grid);
        connect(m_toggle, &QToolButton::toggled, this, [this](bool open) {
            m_grid->setVisible(open);
            m_toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        });
    }

    void setValue(const VtValue& value) override {
        const std::vector<double> numbers = numericComponents(value);
        if (numbers.size() == m_numbers.size()) m_numbers = numbers;
        for (size_t i = 0; i < m_fields.size(); ++i) m_fields[i]->setValue(m_numbers[i]);
        updateSummary();
    }
    VtValue value() const override { return makeNumericValue(m_info.scalarTypeName, m_numbers); }
    void setReadOnly(bool readOnly) override {
        PropertyEditor::setReadOnly(readOnly);
        for (auto* f : m_fields) f->setReadOnly(readOnly);
    }

private:
    void updateSummary() {
        const int n = m_info.components;
        bool identity = true;
        for (int r = 0; r < n; ++r)
            for (int c = 0; c < n; ++c)
                identity = identity && m_numbers[static_cast<size_t>(r) * n + c] == (r == c ? 1.0 : 0.0);
        QString text;
        if (identity) {
            text = tr("Identity");
        } else if (n == 4) {
            // A transform's translation is its last row; show that, it's what
            // tells matrices apart at a glance.
            text = tr("Translate %1").arg(QString::fromStdString(formatValue(VtValue(GfVec3d(m_numbers[12], m_numbers[13], m_numbers[14])), 2)));
        } else {
            text = QString::fromStdString(formatValue(value(), 2));
        }
        m_summary->setText(text);
    }

    std::vector<double> m_numbers;
    std::vector<NumberField*> m_fields;
    QToolButton* m_toggle;
    QLabel* m_summary;
    QWidget* m_grid;
};

// --- Text: string, token, path expression -----------------------------------------

class TextEditor : public PropertyEditor {
public:
    TextEditor(const ValueTypeInfo& info, const EditorHints& hints, QWidget* parent) : PropertyEditor(info, parent) {
        auto* layout = rowLayout(this);
        m_edit = new QLineEdit(this);
        layout->addWidget(m_edit, 1);
        if (!hints.placeholder.isEmpty()) {
            m_edit->setPlaceholderText(hints.placeholder);
        } else if (info.scalarKind == ScalarKind::PathExpression) {
            m_edit->setPlaceholderText(tr("e.g. /World/** or //Mesh"));
        }
        connect(m_edit, &QLineEdit::editingFinished, this, [this]() { commit(); });
        connect(m_edit, &QLineEdit::textEdited, this, [this]() { setInvalid(false); });
    }

    void setValue(const VtValue& value) override {
        const QString text = QString::fromStdString(formatValue(value));
        // A refresh with the same value leaves a field being typed in alone: its text,
        // cursor and selection (Tab selects all of it, so typing replaces it).
        if (text == m_text && m_edit->hasFocus()) return;
        m_text = text;
        m_edit->setText(m_text);
        setInvalid(false);
    }
    VtValue value() const override { return toValue(m_text); }
    void setReadOnly(bool readOnly) override {
        PropertyEditor::setReadOnly(readOnly);
        m_edit->setReadOnly(readOnly);
    }

private:
    VtValue toValue(const QString& text) const {
        const std::string s = text.toStdString();
        switch (m_info.scalarKind) {
            case ScalarKind::Token:
                return VtValue(TfToken(s));
            case ScalarKind::PathExpression: {
                TfErrorMark mark;
                SdfPathExpression expression(s);
                const bool valid = mark.IsClean() && (!expression.IsEmpty() || s.empty());
                mark.Clear();
                return valid ? VtValue(expression) : VtValue();
            }
            default:
                return VtValue(s);
        }
    }
    void commit() {
        const QString text = m_edit->text();
        if (m_readOnly || text == m_text) return;
        const VtValue v = toValue(text);
        if (v.IsEmpty()) {
            setInvalid(true);
            return;
        }
        m_text = text;
        emitSingleEdit(v);
    }
    void setInvalid(bool invalid) {
        m_edit->setStyleSheet(invalid ? QStringLiteral("QLineEdit { border-color: %1; }").arg(usdcc::ui::theme::color(usdcc::ui::theme::Token::Error).name()) : QString());
        m_edit->setToolTip(invalid ? tr("Not a valid path expression") : QString());
    }

    QLineEdit* m_edit;
    QString m_text;
};

class TokenComboEditor : public PropertyEditor {
public:
    TokenComboEditor(const ValueTypeInfo& info, const std::vector<TfToken>& allowed, QWidget* parent)
        : PropertyEditor(info, parent), m_allowed(allowed) {
        auto* layout = rowLayout(this);
        m_combo = new QComboBox(this);
        layout->addWidget(m_combo, 1);
        for (const auto& token : allowed) m_combo->addItem(QString::fromStdString(token.GetString()));
        connect(m_combo, &QComboBox::activated, this, [this](int index) {
            if (index >= 0) emitSingleEdit(valueOf(m_combo->itemText(index)));
        });
    }
    void setValue(const VtValue& value) override {
        // A string input with options (docs/done/MATERIAL_EDITOR.md §7.1) is a combo too.
        const QString text = value.IsHolding<TfToken>()       ? QString::fromStdString(value.UncheckedGet<TfToken>().GetString())
                             : value.IsHolding<std::string>() ? QString::fromStdString(value.UncheckedGet<std::string>())
                                                              : QString();
        int index = m_combo->findText(text);
        if (index < 0 && !text.isEmpty()) {
            // A value outside allowedTokens is still shown, not silently replaced.
            m_combo->addItem(text);
            index = m_combo->count() - 1;
        }
        m_combo->setCurrentIndex(index);
    }
    VtValue value() const override { return valueOf(m_combo->currentText()); }
    void setReadOnly(bool readOnly) override {
        PropertyEditor::setReadOnly(readOnly);
        m_combo->setEnabled(!readOnly);
    }

private:
    VtValue valueOf(const QString& text) const {
        if (m_info.scalarKind == ScalarKind::String) return VtValue(text.toStdString());
        return VtValue(TfToken(text.toStdString()));
    }

    std::vector<TfToken> m_allowed;
    QComboBox* m_combo;
};

// An int with named values, an MDL enum's: the names, writing their numbers.
class IntEnumEditor : public PropertyEditor {
public:
    IntEnumEditor(const ValueTypeInfo& info, const std::vector<std::pair<std::string, int>>& options, QWidget* parent)
        : PropertyEditor(info, parent) {
        auto* layout = rowLayout(this);
        m_combo = new QComboBox(this);
        layout->addWidget(m_combo, 1);
        for (const auto& [name, number] : options) m_combo->addItem(QString::fromStdString(name), number);
        connect(m_combo, &QComboBox::activated, this, [this](int index) {
            if (index >= 0) emitSingleEdit(VtValue(m_combo->itemData(index).toInt()));
        });
    }
    void setValue(const VtValue& value) override {
        if (!value.IsHolding<int>()) {
            m_combo->setCurrentIndex(-1);
            return;
        }
        const int number = value.UncheckedGet<int>();
        int index = m_combo->findData(number);
        if (index < 0) {
            // A number none of the names has is still shown, not silently replaced.
            m_combo->addItem(QString::number(number), number);
            index = m_combo->count() - 1;
        }
        m_combo->setCurrentIndex(index);
    }
    VtValue value() const override {
        return m_combo->currentIndex() < 0 ? VtValue() : VtValue(m_combo->currentData().toInt());
    }
    void setReadOnly(bool readOnly) override {
        PropertyEditor::setReadOnly(readOnly);
        m_combo->setEnabled(!readOnly);
    }

private:
    QComboBox* m_combo;
};

// --- Asset paths ------------------------------------------------------------------

class AssetEditor : public PropertyEditor {
public:
    AssetEditor(const ValueTypeInfo& info, const EditorHints& hints, QWidget* parent)
        : PropertyEditor(info, parent),
          m_anchor(hints.anchorLayer),
          m_editLayer(hints.editLayer ? hints.editLayer : hints.anchorLayer),
          m_context(hints.resolverContext),
          m_pathContext(hints.assetPathContext) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        usdcc::ui::scaled::spacing(layout, 2);

        auto* row = new QWidget(this);
        // Spaced like the row's own buttons (PropertyRow), which follow these.
        auto* rowLay = rowLayout(row, 8);
        m_edit = new QLineEdit(row);
        // As tall as the row's icon buttons, but as wide as its label: squared, "Rel" and
        // "Abs" were cut to "…" and looked like a second Browse button. Wide enough for
        // either, so it doesn't change width as it toggles.
        m_relative = iconButton(QString(), tr("Switch between a path relative to the layer and an absolute path"), row);
        m_relative->setObjectName(QStringLiteral("propertyTextIconButton"));  // styled by theme/app.qss
        usdcc::ui::UiScaleController::instance().bind(m_relative, "width", [button = m_relative]() {
            const QFontMetrics metrics(button->font());
            const int text = std::max(metrics.horizontalAdvance(tr("Rel")), metrics.horizontalAdvance(tr("Abs")));
            button->setFixedWidth(std::max(text + usdcc::ui::scaled::pixels(10), usdcc::ui::scaled::pixels(style::kFieldHeight)));
        });
        // Which revision, for a path that has them (docs/done/ASSET_PATH_ACTIONS.md §4.2): its pin,
        // and a menu of the others, filled when it opens.
        m_revision = iconButton(QString(), tr("Which revision of the file this path uses"), row);
        m_revision->setObjectName(QStringLiteral("propertyTextIconButton"));
        m_revision->setAccessibleName(tr("Revision"));
        m_revision->setPopupMode(QToolButton::InstantPopup);
        auto* revisionMenu = new QMenu(m_revision);
        m_revision->setMenu(revisionMenu);
        connect(revisionMenu, &QMenu::aboutToShow, this, [this, revisionMenu]() {
            fillRevisionMenu(revisionMenu, pathContext(located(), false),
                             [this](const QString&, const std::string& path) { commit(QString::fromStdString(path)); });
        });
        m_browse = iconButton(QString(), tr("Browse for a file"), row);
        m_browse->setText(QString::fromUtf8("\xE2\x80\xA6"));
        // The path's commands: the built-in ones and a resolver's (docs/done/ASSET_PATH_ACTIONS.md
        // §5.4), made when it opens, so a plugin's and the path's sites are current.
        m_more = iconButton(QString(), tr("More for this path: copy it, and what its server offers"), row);
        m_more->setText(QString::fromUtf8("\xE2\x8B\xAE"));  // ⋮
        m_more->setAccessibleName(tr("More for this path"));
        m_more->setPopupMode(QToolButton::InstantPopup);
        auto* moreMenu = new QMenu(m_more);
        m_more->setMenu(moreMenu);
        connect(moreMenu, &QMenu::aboutToShow, this, [this, moreMenu]() { fillMenu(moreMenu); });
        rowLay->addWidget(m_edit, 1);
        rowLay->addWidget(m_relative);
        rowLay->addWidget(m_revision);
        rowLay->addWidget(m_browse);
        rowLay->addWidget(m_more);
        m_more->setVisible(hints.assetMoreButton);
        layout->addWidget(row);

        m_resolved = valueLabel(this);
        m_resolved->setObjectName(QStringLiteral("propertySubLine"));
        m_resolved->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(m_resolved);

        connect(m_edit, &QLineEdit::editingFinished, this, [this]() { commit(m_edit->text()); });
        connect(m_browse, &QToolButton::clicked, this, [this]() { browse(); });
        connect(m_relative, &QToolButton::clicked, this, [this]() { toggleRelative(); });
        connect(&AssetAnswers::instance(), &AssetAnswers::changed, this, [this]() {
            // Not a path being typed.
            if (!m_path.isEmpty() && !m_edit->hasFocus()) updateDisplay();
        });
        // A file dropped on the field sets the path (docs/done/FILE_DROP.md §2), written as
        // Browse writes it. On the line edit too, which would take the drop as text.
        file_drop::WidgetDrop fileDrop;
        fileDrop.whyNot = [this](const std::vector<std::string>& files, Qt::KeyboardModifiers) {
            if (m_readOnly) return tr("This path can't be edited here");
            return files.size() == 1 ? QString() : tr("One file at a time: the field holds one path");
        };
        fileDrop.dropped = [this](const std::vector<std::string>& files, Qt::KeyboardModifiers) {
            const QString path = assetPathForFile(QString::fromStdString(files.front()), layerDir());
            // Queued: the edit can rebuild the panel this field is in.
            QMetaObject::invokeMethod(this, [this, path]() { commit(path); }, Qt::QueuedConnection);
        };
        file_drop::acceptFiles(m_edit, fileDrop);
        file_drop::acceptFiles(this, fileDrop);
        updateDisplay();
    }

    void setValue(const VtValue& value) override {
        const QString path = value.IsHolding<SdfAssetPath>()
                                 ? QString::fromStdString(value.UncheckedGet<SdfAssetPath>().GetAssetPath())
                                 : QString();
        // As TextEditor: the same value leaves a field being typed in alone.
        if (path == m_path && m_edit->hasFocus()) return;
        m_path = path;
        updateDisplay();
    }
    VtValue value() const override { return VtValue(SdfAssetPath(m_path.toStdString())); }
    // The resolved path: in a PropertyRow, the full width of the row.
    QWidget* subLineWidget() const override { return m_resolved; }
    void setReadOnly(bool readOnly) override {
        PropertyEditor::setReadOnly(readOnly);
        m_edit->setReadOnly(readOnly);
        m_browse->setEnabled(!readOnly);
        updateDisplay();
    }

private:
    // Where a new path goes, which is what it has to be relative to.
    QString layerDir() const { return layerFolder(m_editLayer); }
    std::string anchoredPath() const {
        return m_anchor ? SdfComputeAssetPathRelativeToLayer(m_anchor, m_path.toStdString()) : m_path.toStdString();
    }
    // With the stage's context, so a server's path means its environment's servers. Asked on
    // every refresh, on the UI thread: it doesn't wait for one
    // (docs/in-progress/REMOTE_ASSETS.md §10).
    LocatedAsset located() const {
        if (m_path.isEmpty()) return {};
        const usdcc::assets::NoWait noWait;
        const PXR_NS::ArResolverContextBinder binder(m_context);
        const std::string anchored = anchoredPath();
        const std::size_t unanswered = usdcc::assets::NoWait::unanswered();
        const std::string resolved = ArGetResolver().Resolve(anchored).GetPathString();
        LocatedAsset located;
        located.resolving = resolved.empty() && usdcc::assets::NoWait::unanswered() != unanswered;
        located.path = displayAssetPath(resolved);
        located.origin = assetOrigin(anchored, resolved);
        return located;
    }
    QString resolvedPath() const { return QString::fromStdString(located().path); }
    static bool isRelative(const QString& path) { return path.startsWith(QStringLiteral("./")) || path.startsWith(QStringLiteral("../")); }

    void updateDisplay() {
        m_edit->setText(m_path);
        m_relative->setText(isRelative(m_path) ? tr("Rel") : tr("Abs"));
        m_relative->setEnabled(!m_readOnly && !layerDir().isEmpty() && !m_path.isEmpty());
        m_relative->setToolTip(isPackageLayer(m_editLayer)
                                   ? tr("A path in a .usdz can only be relative to a file inside it, so a file outside it is written absolute")
                                   : tr("Switch between a path relative to the layer and an absolute path"));
        const LocatedAsset asset = located();
        const QString resolved = QString::fromStdString(asset.path);
        if (m_path.isEmpty()) {
            m_revision->setVisible(false);
            m_resolved->setText(QString());
            m_resolved->setVisible(false);
            return;
        }
        // Which revision: its pin on the button, what that is on the second line.
        const AssetPathContext context = pathContext(asset, false);
        const QString revision = revisionSummary(context);
        m_revision->setVisible(context.versioning() != nullptr);
        m_revision->setEnabled(!m_readOnly);
        const std::string pin = context.pin().value_or("");
        m_revision->setText(pin.empty() ? tr("Newest") : QStringLiteral("@") + QString::fromStdString(pin));
        m_resolved->setVisible(true);
        m_resolved->setProperty("unresolved", resolved.isEmpty() && !asset.resolving);
        // A server's file says which server delivered it ("test", "prod"): with an
        // overlay, that's what tells two of the same path apart
        // (docs/in-progress/REMOTE_ASSETS.md §5).
        const QString origin = QString::fromStdString(asset.origin);
        // "@approved → 12 · newer: 14" before where it's from.
        const QString where = revision.isEmpty() ? origin : origin.isEmpty() ? revision
                                                                             : revision + tr(" \xC2\xB7 ") + origin;
        if (asset.resolving) {
            m_resolved->setText(tr("Resolving..."));
        } else if (resolved.isEmpty()) {
            m_resolved->setText(tr("Unresolved"));
        } else if (where.isEmpty()) {
            m_resolved->setText(tr("Resolved \xC2\xB7 %1").arg(resolved));
        } else {
            m_resolved->setText(tr("Resolved \xC2\xB7 %1 \xC2\xB7 %2").arg(where, resolved));
        }
        m_resolved->setToolTip(origin.isEmpty() ? resolved : tr("%1\nfrom the server '%2'").arg(resolved, origin));
        m_resolved->style()->unpolish(m_resolved);
        m_resolved->style()->polish(m_resolved);
    }
    void commit(const QString& path) {
        if (m_readOnly || path == m_path) return;
        m_path = path;
        // It goes into the edit target now, which is what it's relative to.
        m_anchor = m_editLayer;
        updateDisplay();
        emitSingleEdit(value());
    }
    void browse() {
        const QString resolved = resolvedPath();
        // A file inside a .usdz resolves to "bike.usdz[tex.png]", which isn't a folder,
        // and one on a server has none on disk.
        const bool local = isLocalAssetPath(resolved.toStdString());
        AssetPickerOptions options;
        options.title = tr("Choose Asset");
        // The file's own, where it resolves; else the layer's folder.
        options.start = resolved.isEmpty() || resolved.contains(QLatin1Char('[')) ? layerFileFolder(m_editLayer)
                        : local                                                   ? QFileInfo(resolved).absoluteFilePath()
                                                                                  : resolved;
        options.context = m_context;
        // Written into the edit target, relative to it when asked.
        options.anchorLayer = m_editLayer;
        const QString path = pickAsset(this, options);
        if (!path.isEmpty()) commit(path);
    }
    // The path's context, made now: the value may have changed since the field was. Where the
    // file is, as this field shows it (`asset`). Without `whereWritten` the path alone, for its
    // revisions: the panel's context, which finds where it's written, is made for the menu.
    AssetPathContext pathContext(const LocatedAsset& asset, bool whereWritten = true) const {
        AssetPathContext context =
            m_pathContext && whereWritten ? m_pathContext() : pickedPathContext(m_path.toStdString());
        // The stage's environment, as its servers are found in.
        if (const usdcc::assets::Context* assets = m_context.Get<usdcc::assets::Context>()) {
            if (context.environment.empty()) context.environment = assets->environment();
        }
        context.place = AssetPathContext::Place::AssetField;
        context.resolvedPath = asset.path;
        // A relative path on a server takes the server's scheme.
        if (const std::string scheme = assetPathScheme(asset.path); !scheme.empty()) context.scheme = scheme;
        if (!asset.origin.empty()) context.origin = asset.origin;
        context.state = !asset.path.empty() ? AssetPathContext::State::Found
                        : asset.resolving   ? AssetPathContext::State::Resolving
                                            : AssetPathContext::State::Missing;
        return context;
    }
    void fillMenu(QMenu* menu) {
        menu->clear();
        QAction* browseAction = menu->addAction(tr("Browse..."), this, [this]() { browse(); });
        browseAction->setEnabled(!m_readOnly);
        if (m_path.isEmpty()) return;
        // The path's block and commands (docs/done/ASSET_PATH_ACTIONS.md §5.4); a plugin may have
        // added or removed one since the field was made.
        const AssetPathContext context = pathContext(located());
        // Add Input's field writes nothing yet: the app's own block alone (§5.4).
        if (m_pathContext) {
            addAssetPathActions(menu, context, this);
        } else {
            addBuiltInAssetPathActions(menu, context, this);
        }
    }
    void toggleRelative() {
        const QString dir = layerDir();
        const QString resolved = resolvedPath();
        if (dir.isEmpty() || resolved.isEmpty()) return;
        // A server's file has no path relative to a folder on disk.
        if (!isLocalAssetPath(resolved.toStdString())) {
            if (isRelative(m_path)) commit(resolved);
            return;
        }
        if (isRelative(m_path)) {
            commit(QDir::cleanPath(resolved));
        } else {
            commit(assetPathForFile(resolved, dir));
        }
    }

    SdfLayerHandle m_anchor;
    SdfLayerHandle m_editLayer;
    PXR_NS::ArResolverContext m_context;
    QString m_path;
    QLineEdit* m_edit;
    QToolButton* m_relative;
    QToolButton* m_revision;
    QToolButton* m_browse;
    QToolButton* m_more;
    QLabel* m_resolved;
    std::function<AssetPathContext()> m_pathContext;
};

// --- Arrays -------------------------------------------------------------------------

class ArrayEditor : public PropertyEditor {
public:
    ArrayEditor(const ValueTypeInfo& info, const EditorHints& hints, QWidget* parent)
        : PropertyEditor(info, parent), m_hints(hints) {
        auto* layout = rowLayout(this);
        m_summary = valueLabel(this);
        m_summary->setObjectName(QStringLiteral("propertyArraySummary"));
        // In a PropertyRow, rowButton() moves it to the row's end.
        m_edit = iconButton(QStringLiteral(":/usdcc/theme/pencil.png"), tr("Edit the values"), this);
        layout->addWidget(m_summary, 1);
        layout->addWidget(m_edit);
        connect(m_edit, &QPushButton::clicked, this, [this]() { openDialog(); });
        m_value = emptyArray(info.typeName);
    }
    void setValue(const VtValue& value) override {
        m_full = nullptr;
        m_value = value.IsEmpty() ? emptyArray(m_info.typeName) : value;
        showSummary(QString::fromStdString(formatValue(m_value, 2)));
    }
    VtValue value() const override {
        if (m_full) {  // read now, once
            const VtValue full = m_full();
            m_full = nullptr;
            m_value = full.IsEmpty() ? emptyArray(m_info.typeName) : full;
        }
        return m_value;
    }
    bool showsArraySummary() const override { return true; }
    void setArraySummary(std::size_t size, const VtValue& head, const std::function<VtValue()>& full) override {
        m_full = full;
        m_value = VtValue();
        showSummary(QString::fromStdString(formatArraySummary(size, head, 2)));
    }
    void setReadOnly(bool readOnly) override {
        PropertyEditor::setReadOnly(readOnly);
        m_edit->setIcon(usdcc::ui::theme::icon(readOnly ? QStringLiteral(":/usdcc/theme/eye.png") : QStringLiteral(":/usdcc/theme/pencil.png")));
        m_edit->setToolTip(readOnly ? tr("View the values") : tr("Edit the values"));
    }
    QWidget* rowButton() const override { return m_edit; }

private:
    void showSummary(const QString& text) {
        m_summary->setText(text);
        m_summary->setToolTip(text);
    }
    void openDialog() {
        value();  // the whole array, if only its summary was read
        ArrayEditorDialog dialog(m_value, m_info.typeName, m_hints,
                                 QString::fromStdString(m_info.typeName.GetAsToken().GetString()), window());
        if (m_readOnly) dialog.setEnabled(true);
        if (dialog.exec() == QDialog::Accepted && !m_readOnly) {
            const VtValue edited = dialog.array();
            if (edited != m_value) {
                setValue(edited);
                emitSingleEdit(edited);
            }
        }
    }

    EditorHints m_hints;
    mutable VtValue m_value;
    mutable std::function<VtValue()> m_full;  // reads the whole array, when only a summary was given
    QLabel* m_summary;
    QToolButton* m_edit;
};

// --- Values that can't be edited ----------------------------------------------------

class ReadOnlyTextEditor : public PropertyEditor {
public:
    ReadOnlyTextEditor(const ValueTypeInfo& info, bool fallback, QWidget* parent)
        : PropertyEditor(info, parent), m_fallback(fallback) {
        auto* layout = rowLayout(this);
        m_label = valueLabel(this);
        m_label->setObjectName(QStringLiteral("propertyReadOnlyText"));  // read-only look, theme/app.qss
        m_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(m_label, 1);
        if (fallback) {
            setToolTip(tr("No editor for %1 values yet").arg(QString::fromStdString(info.typeName.GetAsToken().GetString())));
        } else {
            setToolTip(tr("%1 attributes have no value").arg(QString::fromStdString(info.typeName.GetAsToken().GetString())));
        }
        m_readOnly = true;
    }
    void setValue(const VtValue& value) override {
        m_value = value;
        m_label->setText(m_fallback ? QString::fromStdString(formatValue(value)) : tr("(no value)"));
    }
    VtValue value() const override { return m_value; }
    void setReadOnly(bool) override {}
    bool isFallback() const override { return m_fallback; }

private:
    bool m_fallback;
    VtValue m_value;
    QLabel* m_label;
};

}  // namespace

QString assetPathForFile(const QString& file, const QString& layerDir) {
    const QString absolute = QDir::cleanPath(QFileInfo(file).absoluteFilePath());
    if (layerDir.isEmpty()) return absolute;
    // On another drive QDir gives back the absolute path, which "./" would break.
    QString relative = QDir(layerDir).relativeFilePath(absolute);
    if (QDir::isAbsolutePath(relative)) return absolute;
    if (!relative.startsWith(QStringLiteral("../"))) relative.prepend(QStringLiteral("./"));
    return relative;
}

bool isPackageLayer(const SdfLayerHandle& layer) {
    if (!layer) return false;
    if (ArIsPackageRelativePath(layer->GetIdentifier())) return true;
    const SdfFileFormatConstPtr format = layer->GetFileFormat();
    return format && format->IsPackage();
}

QString layerFolder(const SdfLayerHandle& layer) {
    if (!layer || layer->IsAnonymous() || layer->GetRealPath().empty()) return {};
    // USD anchors a relative path in a package (.usdz) inside the package, so
    // "../tex.png" there is never the file beside the .usdz: only an absolute
    // path reaches a file outside it.
    if (isPackageLayer(layer)) return {};
    return QFileInfo(QString::fromStdString(layer->GetRealPath())).absolutePath();
}

QString layerFileFolder(const SdfLayerHandle& layer) {
    if (!layer || layer->IsAnonymous()) return {};
    std::string path = layer->GetRealPath();
    // "bike.usdz[bike.usdc]": the folder of the .usdz.
    if (ArIsPackageRelativePath(path)) path = ArSplitPackageRelativePathOuter(path).first;
    if (path.empty()) return {};
    return QFileInfo(QString::fromStdString(path)).absolutePath();
}

PropertyEditor* createPropertyEditor(const SdfValueTypeName& typeName, const EditorHints& hints, QWidget* parent) {
    const ValueTypeInfo info = ValueTypeInfo::classify(typeName);
    PropertyEditor* editor = nullptr;
    if (info.isArray) {
        editor = info.scalarKind == ScalarKind::Unknown || info.scalarKind == ScalarKind::Opaque
                     ? static_cast<PropertyEditor*>(new ReadOnlyTextEditor(info, true, parent))
                     : new ArrayEditor(info, hints, parent);
    } else if (info.scalarKind == ScalarKind::Int && info.shape == ValueShape::Scalar && !hints.intOptions.empty()) {
        editor = new IntEnumEditor(info, hints.intOptions, parent);
    } else if (info.shape == ValueShape::Matrix) {
        editor = new MatrixEditor(info, parent);
    } else if (info.isNumeric()) {
        editor = new NumericEditor(info, hints, parent);
    } else {
        switch (info.scalarKind) {
            case ScalarKind::Bool:
                editor = new BoolEditor(info, parent);
                break;
            case ScalarKind::Token:
                editor = hints.allowedTokens.empty() ? static_cast<PropertyEditor*>(new TextEditor(info, hints, parent))
                                                     : new TokenComboEditor(info, hints.allowedTokens, parent);
                break;
            case ScalarKind::String:
                editor = hints.allowedTokens.empty() ? static_cast<PropertyEditor*>(new TextEditor(info, hints, parent))
                                                     : new TokenComboEditor(info, hints.allowedTokens, parent);
                break;
            case ScalarKind::PathExpression:
                editor = new TextEditor(info, hints, parent);
                break;
            case ScalarKind::Asset:
                editor = new AssetEditor(info, hints, parent);
                break;
            case ScalarKind::Opaque:
                editor = new ReadOnlyTextEditor(info, false, parent);
                break;
            default:
                editor = new ReadOnlyTextEditor(info, true, parent);
                break;
        }
    }
    editor->setHints(hints);
    editor->setValue(VtValue());
    return editor;
}

}  // namespace usdcc::usd::properties
