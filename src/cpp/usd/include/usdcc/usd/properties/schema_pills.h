#pragma once

#include "usdcc/core/export.h"

#include "usdcc/usd/applied_schemas.h"
#include "usdcc/usd/properties/property_editor.h"

#include <set>
#include <string>
#include <vector>

class QToolButton;

namespace usdcc::usd::properties {

// The Attribute Editor's Applied Schemas row (docs/done/APPLIED_SCHEMAS.md §3): a
// pill for each schema, wrapping to more lines, with an × on those that can be
// removed. A built-in one is dimmed, an unregistered one amber. Its + (the
// row's last control, rowButton()) is for its owner to give a menu.
class USDCC_USD_UI_API SchemaPillsEditor : public PropertyEditor {
    Q_OBJECT

public:
    explicit SchemaPillsEditor(QWidget* parent = nullptr);

    void setSchemas(const std::vector<AppliedSchema>& schemas);
    // The schemas, by name, whose pill is a link to their properties: showRequested().
    void setLinked(const std::set<std::string>& schemas);
    QToolButton* addButton() const { return m_add; }

    // Not a value's editor: the prim's schemas come through setSchemas().
    void setValue(const PXR_NS::VtValue&) override {}
    PXR_NS::VtValue value() const override { return {}; }
    void setReadOnly(bool readOnly) override;
    QWidget* rowButton() const override;

Q_SIGNALS:
    void removeRequested(const QString& schema);
    void showRequested(const QString& schema);

protected:
    void resizeEvent(QResizeEvent* event) override;
    bool event(QEvent* event) override;

private:
    void rebuild();
    void updateHeight();

    std::vector<AppliedSchema> m_schemas;
    std::set<std::string> m_linked;
    QToolButton* m_add;
};

}  // namespace usdcc::usd::properties
