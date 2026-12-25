#include "usdcc/usd/add_shade_input_dialog.h"

#include "usdcc/core/qt_text.h"
#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/properties/value_menu.h"
#include "usdcc/usd/value_type_info.h"
#include "usdcc/usd/value_type_picker.h"

#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/connectableAPI.h>
#include <pxr/usd/usdShade/input.h>
#include <pxr/usd/usdShade/tokens.h>

#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QMenu>
#include <QDialogButtonBox>
#include <QFontMetrics>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

namespace usdcc::usd {

using namespace PXR_NS;

namespace {
using usdcc::core::qs;

// "inputs:x" typed whole is taken as "x".
std::string baseName(const QString& text) {
    std::string name = text.trimmed().toStdString();
    const std::string prefix = UsdShadeTokens->inputs.GetString();
    if (name.rfind(prefix, 0) == 0) name.erase(0, prefix.size());
    return name;
}
}  // namespace

AddShadeInputDialog::AddShadeInputDialog(const UsdPrim& prim, QWidget* parent) : QDialog(parent), m_prim(prim) {
    setWindowTitle(tr("Add Input to %1").arg(qs(prim.GetName().GetString())));
    setObjectName(QStringLiteral("addShadeInputDialog"));

    m_name = new QLineEdit(this);
    m_name->setObjectName(QStringLiteral("addInputName"));
    m_name->setPlaceholderText(tr("e.g. baseColor"));

    // The types as the Attribute Editor knows them, in a menu; arrays by the checkbox.
    m_type = new ValueTypePicker(false, this);
    m_type->setObjectName(QStringLiteral("addInputTypePicker"));
    m_type->button()->setObjectName(QStringLiteral("addInputType"));
    m_type->menu()->setObjectName(QStringLiteral("addInputTypeMenu"));
    m_type->arrayCheck()->setObjectName(QStringLiteral("addInputArray"));

    m_allowedTokens = new QLineEdit(this);
    m_allowedTokens->setObjectName(QStringLiteral("addInputAllowedTokens"));
    m_allowedTokens->setPlaceholderText(tr("Optional, comma separated: a, b, c"));

    m_setDefault = new QCheckBox(this);
    m_setDefault->setObjectName(QStringLiteral("addInputSetDefault"));
    m_setDefault->setChecked(true);
    m_setDefault->setToolTip(tr("Author a default value; without one the input has none until it's set"));
    m_valueHolder = new QWidget(this);
    auto* valueLayout = new QHBoxLayout(m_valueHolder);
    valueLayout->setContentsMargins(0, 0, 0, 0);
    valueLayout->addWidget(m_setDefault);

    m_connectability = new QComboBox(this);
    m_connectability->setObjectName(QStringLiteral("addInputConnectability"));
    m_connectability->addItem(tr("Full"), qs(UsdShadeTokens->full.GetString()));
    m_connectability->addItem(tr("Interface only"), qs(UsdShadeTokens->interfaceOnly.GetString()));
    m_connectability->setItemData(0, tr("Can be connected to any output or input"), Qt::ToolTipRole);
    m_connectability->setItemData(1, tr("Can only be connected to an input of a Material's or NodeGraph's interface"), Qt::ToolTipRole);

    m_displayName = new QLineEdit(this);
    m_displayName->setObjectName(QStringLiteral("addInputDisplayName"));
    m_displayName->setPlaceholderText(tr("Optional: the label the editors show"));
    m_displayGroup = new QLineEdit(this);
    m_displayGroup->setObjectName(QStringLiteral("addInputDisplayGroup"));
    m_displayGroup->setPlaceholderText(tr("Optional: the page it's shown on"));
    QStringList groups;
    for (const UsdShadeInput& input : UsdShadeConnectableAPI(prim).GetInputs()) {
        const std::string existing = input.GetDisplayGroup();
        if (!existing.empty() && !groups.contains(qs(existing))) groups << qs(existing);
    }
    if (!groups.isEmpty()) {
        groups.sort(Qt::CaseInsensitive);
        auto* completer = new QCompleter(groups, m_displayGroup);
        completer->setCaseSensitivity(Qt::CaseInsensitive);
        m_displayGroup->setCompleter(completer);
    }
    m_documentation = new QPlainTextEdit(this);
    m_documentation->setObjectName(QStringLiteral("addInputDocumentation"));
    m_documentation->setPlaceholderText(tr("Optional: shown as its tooltip"));
    m_documentation->setTabChangesFocus(true);
    m_documentation->setFixedHeight(QFontMetrics(m_documentation->font()).lineSpacing() * 3 + 12);

    m_problem = new QLabel(this);
    m_problem->setObjectName(QStringLiteral("propertyNote"));
    m_problem->setWordWrap(true);

    m_form = new QFormLayout;
    m_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_form->addRow(tr("Name"), m_name);
    m_form->addRow(tr("Type"), m_type);
    m_form->addRow(tr("Allowed tokens"), m_allowedTokens);
    m_form->addRow(tr("Default value"), m_valueHolder);
    for (QWidget* widget : {m_valueHolder, m_form->labelForField(m_valueHolder)}) {
        widget->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(widget, &QWidget::customContextMenuRequested, this, [this, widget](const QPoint& pos) {
            QMenu menu(this);
            populateValueMenu(&menu);
            if (!menu.isEmpty()) menu.exec(widget->mapToGlobal(pos));
        });
    }
    m_form->addRow(tr("Connectability"), m_connectability);
    m_form->addRow(tr("Display name"), m_displayName);
    m_form->addRow(tr("Display group"), m_displayGroup);
    m_form->addRow(tr("Documentation"), m_documentation);

    auto* buttons = new QDialogButtonBox(this);
    m_add = buttons->addButton(tr("Add Input"), QDialogButtonBox::AcceptRole);
    m_add->setDefault(true);
    buttons->addButton(QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, [this]() {
        if (m_add->isEnabled()) accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    usdcc::ui::scaled::margins(layout, 12, 12, 12, 10);
    layout->addLayout(m_form);
    layout->addWidget(m_problem);
    layout->addStretch(1);
    layout->addWidget(buttons);
    usdcc::ui::scaled::minimumWidth(this, 460);

    connect(m_name, &QLineEdit::textChanged, this, [this]() { updateState(); });
    connect(m_type, &ValueTypePicker::typeChanged, this, [this]() { rebuildValueEditor(); });
    connect(m_allowedTokens, &QLineEdit::editingFinished, this, [this]() { rebuildValueEditor(); });
    connect(m_setDefault, &QCheckBox::toggled, this, [this]() { updateState(); });

    rebuildValueEditor();
    m_name->setFocus();
}

bool AddShadeInputDialog::setScalarType(const QString& token) { return m_type->setScalarType(token); }

QString AddShadeInputDialog::scalarType() const { return m_type->scalarType(); }

SdfValueTypeName AddShadeInputDialog::typeName() const { return m_type->typeName(); }

QPushButton* AddShadeInputDialog::typeButton() const { return m_type->button(); }

QMenu* AddShadeInputDialog::typeMenu() const { return m_type->menu(); }

QCheckBox* AddShadeInputDialog::arrayCheck() const { return m_type->arrayCheck(); }

std::vector<TfToken> AddShadeInputDialog::allowedTokens() const {
    std::vector<TfToken> tokens;
    if (typeName().GetScalarType() != SdfValueTypeNames->Token) return tokens;
    for (const QString& part : m_allowedTokens->text().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const TfToken token(part.trimmed().toStdString());
        if (!token.IsEmpty() && std::find(tokens.begin(), tokens.end(), token) == tokens.end()) tokens.push_back(token);
    }
    return tokens;
}

void AddShadeInputDialog::rebuildValueEditor() {
    const SdfValueTypeName type = typeName();
    if (!type) return;
    const VtValue old = m_value ? m_value->value() : VtValue();
    delete m_value;
    m_value = nullptr;

    properties::EditorHints hints;
    hints.allowedTokens = allowedTokens();
    if (const UsdStageRefPtr stage = m_prim.GetStage()) {
        hints.editLayer = stage->GetEditTarget().GetLayer();
        hints.anchorLayer = hints.editLayer;
        hints.resolverContext = stage->GetPathResolverContext();
    }
    m_value = properties::createPropertyEditor(type, hints, m_valueHolder);
    m_value->setObjectName(QStringLiteral("addInputValue"));
    VtValue start = type.GetDefaultValue();
    if (!old.IsEmpty() && old.GetType() == start.GetType()) start = old;
    if (!hints.allowedTokens.empty() && start.IsHolding<TfToken>() &&
        std::find(hints.allowedTokens.begin(), hints.allowedTokens.end(), start.UncheckedGet<TfToken>()) == hints.allowedTokens.end()) {
        start = VtValue(hints.allowedTokens.front());
    }
    m_value->setValue(start);
    m_valueHolder->layout()->addWidget(m_value);
    static_cast<QHBoxLayout*>(m_valueHolder->layout())->setStretchFactor(m_value, 1);

    const bool tokens = type.GetScalarType() == SdfValueTypeNames->Token;
    m_form->setRowVisible(m_allowedTokens, tokens);
    // `opaque` and `group` hold no value.
    const bool valued = ValueTypeInfo::classify(type).scalarKind != ScalarKind::Opaque;
    m_setDefault->setEnabled(valued);
    if (!valued) m_setDefault->setChecked(false);
    updateState();
}

void AddShadeInputDialog::populateValueMenu(QMenu* menu) {
    if (!m_value) return;
    properties::ValueMenuOptions options;
    if (!m_setDefault->isChecked()) options.whyNotPaste = tr("The input gets no default value");
    properties::addValueActions(menu, m_value, options);
}

void AddShadeInputDialog::updateState() {
    if (m_value) m_value->setEnabled(m_setDefault->isChecked());
    const std::string name = baseName(m_name->text());
    const std::string problem = shade_actions::inputNameProblem(m_prim, name);
    m_add->setEnabled(problem.empty() && typeName());
    // Not scolded for a name not typed yet.
    m_problem->setText(name.empty() ? QString() : qs(problem));
    m_problem->setVisible(!m_problem->text().isEmpty());
}

shade_actions::InputSpec AddShadeInputDialog::spec() const {
    shade_actions::InputSpec spec;
    spec.name = baseName(m_name->text());
    spec.typeName = typeName().GetAsToken().GetString();
    if (m_setDefault->isChecked() && m_value) spec.value = m_value->value();
    spec.connectability = TfToken(m_connectability->currentData().toString().toStdString());
    spec.displayName = m_displayName->text().trimmed().toStdString();
    spec.displayGroup = m_displayGroup->text().trimmed().toStdString();
    spec.documentation = m_documentation->toPlainText().trimmed().toStdString();
    spec.allowedTokens = allowedTokens();
    return spec;
}

bool addShadeInputInteractively(UndoManager& undo, const StageRefPtr& stage, const SdfPath& path, QWidget* parent) {
    if (!stage) return false;
    const UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
    if (!shade_actions::canAddInput(prim)) return false;
    AddShadeInputDialog dialog(prim, parent);
    if (dialog.exec() != QDialog::Accepted) return false;
    return shade_actions::addInput(undo, stage, path, dialog.spec());
}

}  // namespace usdcc::usd
