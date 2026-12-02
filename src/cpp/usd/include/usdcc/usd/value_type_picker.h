#pragma once

#include "usdcc/core/export.h"

#include <pxr/usd/sdf/valueTypeName.h>

#include <QString>
#include <QWidget>

class QAction;
class QCheckBox;
class QMenu;
class QPushButton;

namespace usdcc::usd {

// Picks a value type as the Attribute Editor knows them: a button that shows the type and
// opens a menu of them (the ones a shading network uses most, then a submenu per group), and
// an Array checkbox. Shared by the Add Input dialog and the Schema Editor's property table.
class USDCC_USD_UI_API ValueTypePicker : public QWidget {
    Q_OBJECT

public:
    // With `offerRelationship`, "relationship" is offered first, for a schema's property.
    explicit ValueTypePicker(bool offerRelationship = false, QWidget* parent = nullptr);

    // As USDA spells it: "float", "color3f[]", or "relationship".
    QString type() const;
    // Any text: a type this USD doesn't know (a typo in a hand-written library) is shown and
    // kept as it is, not replaced. Emits typeChanged() only if it changes.
    void setType(const QString& type);
    // The SdfValueTypeName of type(); empty for a relationship or a type that isn't one.
    PXR_NS::SdfValueTypeName typeName() const;

    // The type picked in the menu ("float", "color3f", ...), not an array; Array stays as it
    // is. False for what isn't one, which changes nothing.
    bool setScalarType(const QString& token);
    QString scalarType() const { return m_scalar; }
    bool isRelationship() const;

    QPushButton* button() const { return m_button; }
    QMenu* menu() const { return m_menu; }
    QCheckBox* arrayCheck() const { return m_array; }

Q_SIGNALS:
    void typeChanged();

private:
    // Shows m_scalar on the button and ticks its actions; Array only for a value type.
    void showScalar();

    bool m_offerRelationship = false;
    QPushButton* m_button = nullptr;
    QMenu* m_menu = nullptr;
    QCheckBox* m_array = nullptr;
    QString m_scalar;
};

}  // namespace usdcc::usd
