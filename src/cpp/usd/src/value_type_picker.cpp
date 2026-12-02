#include "usdcc/usd/value_type_picker.h"

#include "usdcc/usd/value_type_info.h"

#include <pxr/usd/sdf/schema.h>

#include <QAction>
#include <QCheckBox>
#include <QHBoxLayout>
#include <QMenu>
#include <QPushButton>

#include <functional>

namespace usdcc::usd {

using namespace PXR_NS;

namespace {
QString qs(const std::string& text) { return QString::fromStdString(text); }

constexpr auto kRelationship = "relationship";
const QString kArraySuffix = QStringLiteral("[]");

// What a type is, for its tooltip: the C++ type and the role, as the data-type gallery says it.
QString describe(const ValueTypeInfo& info) {
    QString text = qs(info.typeName.GetType().GetTypeName());
    if (!info.role.IsEmpty()) text += QString::fromUtf8(" \xC2\xB7 ") + qs(info.role.GetString());
    return text;
}

QAction* addType(QMenu* menu, const SdfValueTypeName& type) {
    const QString token = qs(type.GetAsToken().GetString());
    QAction* action = menu->addAction(token);
    action->setData(token);
    action->setCheckable(true);
    action->setToolTip(describe(ValueTypeInfo::classify(type)));
    return action;
}

// Like a context menu, not a long list: the types a shading network uses most, then a submenu
// per group, in the order a shader's inputs need them.
void populateTypes(QMenu* menu) {
    const SdfSchemaBase& schema = SdfSchema::GetInstance();
    for (const char* name : {"float", "color3f", "float2", "float3", "normal3f", "int", "bool", "string", "token", "asset"}) {
        if (const SdfValueTypeName type = schema.FindType(name)) addType(menu, type);
    }
    menu->addSeparator();
    const std::vector<SdfValueTypeName> types = canonicalValueTypes(false);
    for (TypeGroup group : {TypeGroup::Scalars, TypeGroup::Colors, TypeGroup::Vectors, TypeGroup::PointsNormalsVectors,
                            TypeGroup::TextureCoordinates, TypeGroup::StringsAndPaths, TypeGroup::Matrices,
                            TypeGroup::Quaternions, TypeGroup::Other}) {
        QMenu* submenu = nullptr;
        for (const SdfValueTypeName& type : types) {
            if (ValueTypeInfo::classify(type).group != group) continue;
            if (!submenu) {
                submenu = menu->addMenu(ValueTypePicker::tr(typeGroupLabel(group)));
                submenu->setToolTipsVisible(true);
            }
            addType(submenu, type);
        }
    }
}

// Every type action of `menu` and its submenus.
void forEachTypeAction(QMenu* menu, const std::function<void(QAction*)>& visit) {
    for (QAction* action : menu->actions()) {
        if (QMenu* submenu = action->menu()) {
            forEachTypeAction(submenu, visit);
        } else if (!action->isSeparator()) {
            visit(action);
        }
    }
}

// The scalar type of `type` as USDA spells it, not a legacy alias ("Vec3f" is "float3").
QString canonicalScalar(const SdfValueTypeName& type) {
    const SdfValueTypeName scalar = type.GetScalarType();
    for (const SdfValueTypeName& canonical : canonicalValueTypes(false)) {
        if (canonical == scalar) return qs(canonical.GetAsToken().GetString());
    }
    return qs(scalar.GetAsToken().GetString());
}
}  // namespace

ValueTypePicker::ValueTypePicker(bool offerRelationship, QWidget* parent) : QWidget(parent), m_offerRelationship(offerRelationship) {
    m_button = new QPushButton(this);
    m_button->setStyleSheet(QStringLiteral("text-align: left;"));
    m_menu = new QMenu(m_button);
    m_menu->setToolTipsVisible(true);
    if (offerRelationship) {
        QAction* relationship = m_menu->addAction(QLatin1String(kRelationship));
        relationship->setData(QLatin1String(kRelationship));
        relationship->setCheckable(true);
        relationship->setToolTip(tr("Targets prims or properties; holds no value"));
        m_menu->addSeparator();
    }
    populateTypes(m_menu);
    m_button->setMenu(m_menu);
    forEachTypeAction(m_menu, [this](QAction* action) {
        connect(action, &QAction::triggered, this, [this, action]() {
            const QString token = action->data().toString();
            if (token == QLatin1String(kRelationship)) {
                setType(token);
            } else {
                setScalarType(token);
            }
        });
    });

    m_array = new QCheckBox(tr("Array"), this);
    m_array->setToolTip(tr("Many values of the type, as an array"));
    connect(m_array, &QCheckBox::toggled, this, [this]() { Q_EMIT typeChanged(); });

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_button, 1);
    layout->addWidget(m_array);

    m_scalar = QStringLiteral("float");
    showScalar();
}

QString ValueTypePicker::type() const {
    if (isRelationship()) return m_scalar;
    return m_array->isChecked() ? m_scalar + kArraySuffix : m_scalar;
}

bool ValueTypePicker::isRelationship() const { return m_offerRelationship && m_scalar == QLatin1String(kRelationship); }

SdfValueTypeName ValueTypePicker::typeName() const {
    if (isRelationship()) return {};
    return SdfSchema::GetInstance().FindType(type().toStdString());
}

void ValueTypePicker::setType(const QString& text) {
    const QString before = type();
    QString scalar = text.trimmed();
    bool array = false;
    if (m_offerRelationship && scalar == QLatin1String(kRelationship)) {
        // as it is
    } else if (const SdfValueTypeName known = SdfSchema::GetInstance().FindType(scalar.toStdString())) {
        array = known.IsArray();
        scalar = canonicalScalar(known);
    } else if (scalar.endsWith(kArraySuffix)) {
        array = true;
        scalar.chop(kArraySuffix.size());
    }
    m_scalar = scalar;
    {
        const QSignalBlocker block(m_array);
        m_array->setChecked(array);
    }
    showScalar();
    if (type() != before) Q_EMIT typeChanged();
}

bool ValueTypePicker::setScalarType(const QString& token) {
    const SdfValueTypeName type = SdfSchema::GetInstance().FindType(token.toStdString());
    if (!type || type.IsArray()) return false;
    const QString name = canonicalScalar(type);
    if (name == m_scalar) {
        showScalar();
        return true;
    }
    m_scalar = name;
    showScalar();
    Q_EMIT typeChanged();
    return true;
}

void ValueTypePicker::showScalar() {
    m_button->setText(m_scalar);
    const bool known = isRelationship() || SdfSchema::GetInstance().FindType(m_scalar.toStdString());
    m_button->setToolTip(known ? QString() : tr("%1 isn't a type this USD knows").arg(m_scalar));
    // A type in both the common ones and its group has two actions: both show it picked.
    forEachTypeAction(m_menu, [this](QAction* action) { action->setChecked(action->data().toString() == m_scalar); });
    const bool relationship = isRelationship();
    m_array->setEnabled(!relationship);
    if (relationship) {
        const QSignalBlocker block(m_array);
        m_array->setChecked(false);
    }
}

}  // namespace usdcc::usd
