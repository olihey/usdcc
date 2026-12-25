#pragma once

// A renderer's settings as a form (docs/RENDER_VIEW_PANEL.md §9): a row per RenderSettingField,
// under its group's heading, with a reset button. The Render Settings panel shows a final
// renderer's with it, where a value is an attribute of the stage's RenderSettings prim, and a
// render view panel shows its renderer's, where a value is the panel's own. The form only shows
// and edits: where a value comes from and goes is its owner's, through current(), edited() and
// reset().

#include "usdcc/core/export.h"
#include "usdcc/usd/render/final_renderer.h"

#include <pxr/base/vt/value.h>

#include <QString>
#include <QWidget>

#include <functional>
#include <optional>
#include <utility>
#include <vector>

class QFormLayout;
class QLabel;
class QMenu;

namespace usdcc::render {

class USDCC_USD_UI_API RenderSettingsForm : public QWidget {
    Q_OBJECT

public:
    // What a field shows: whether its value is set (bold label, reset on) and the value.
    using Current = std::function<std::pair<bool, PXR_NS::VtValue>(const RenderSettingField&)>;
    // A value typed or picked: in the type of the field's widget (bool, int, double,
    // std::string, GfVec3f). fieldValue() makes it the field's own type.
    using Edited = std::function<void(const RenderSettingField&, const PXR_NS::VtValue&)>;
    using Reset = std::function<void(const RenderSettingField&)>;

    explicit RenderSettingsForm(QWidget* parent = nullptr);

    // Rows for `fields`, replacing any. With none, `empty` in their place.
    void setFields(std::vector<RenderSettingField> fields, const QString& empty = {});
    const std::vector<RenderSettingField>& fields() const { return m_fields; }
    // A message in place of the rows ("No renderer.").
    void setMessage(const QString& message);
    void setCurrent(Current current) { m_current = std::move(current); }
    void setEdited(Edited edited) { m_edited = std::move(edited); }
    void setReset(Reset reset) { m_reset = std::move(reset); }
    // The reset button's tooltip: %1 is the field's attribute.
    void setResetToolTip(const QString& text) { m_resetTip = text; }
    // Shows what current() says now, without calling edited().
    void refresh();
    // Whether the rows take edits (a Render Settings panel without a prim: no).
    void setRowsEnabled(bool enabled);

    QFormLayout* formLayout() const { return m_form; }

    // Copy Value and Paste Value for `field` (docs/VALUE_CLIPBOARD.md §6): the menu of its
    // label. A paste is converted to the field's type, within its range and choices, and goes
    // through edited() as a value typed does.
    void populateFieldMenu(QMenu* menu, const RenderSettingField& field);

private:
    void clearRows();

    QFormLayout* m_form;
    std::vector<RenderSettingField> m_fields;
    Current m_current;
    Edited m_edited;
    Reset m_reset;
    QString m_resetTip;
    bool m_refreshing = false;
    bool m_rowsEnabled = true;
    std::vector<std::function<void()>> m_refreshers;
    std::vector<QWidget*> m_rows;
};

// `value` as `field`'s type, the type of its default (bool, int, float, std::string, TfToken,
// GfVec3f): a number for a number, text for a string or a choice, which must be one of its
// choices. Nothing when it can't be.
USDCC_USD_UI_API std::optional<PXR_NS::VtValue> fieldValueOf(const RenderSettingField& field, const PXR_NS::VtValue& value);

}  // namespace usdcc::render
