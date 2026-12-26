#pragma once

// A renderer's settings as a form (docs/done/RENDER_VIEW_PANEL.md §9): a row per
// RenderSettingField, under its group's heading or, with setSections(), in its group's collapsible
// section, with a reset button. The Render Settings panel shows a final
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
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class QCheckBox;
class QFormLayout;
class QLabel;
class QMenu;
class QVBoxLayout;

namespace usdcc::render {

class SettingSections;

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
    ~RenderSettingsForm() override;

    // Shows each group as a collapsible section (docs/done/RENDERER_HINTS.md §4), a group named
    // "A:B" inside the section of "A", in place of a heading. `stateKey` says whose settings
    // they are: what the user folds is remembered under it. `folded` are the groups that
    // start folded. For the next setFields(). A form in a menu keeps its headings: a menu
    // doesn't follow a section that opens.
    void setSections(const QString& stateKey, std::vector<std::string> folded = {});
    // A "Show in groups" check box above the rows, for a renderer whose settings come in
    // groups or as a plain list: `shown` shows it, `grouped` is its state. A click calls what
    // setGroupedClicked() was given with the state asked for; the form changes nothing itself.
    void setGroupSwitch(bool shown, bool grouped);
    void setGroupedClicked(std::function<void(bool)> clicked);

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

    // Copy Value and Paste Value for `field` (docs/done/VALUE_CLIPBOARD.md §6): the menu of its
    // label. A paste is converted to the field's type, within its range and choices, and goes
    // through edited() as a value typed does.
    void populateFieldMenu(QMenu* menu, const RenderSettingField& field);

private:
    void clearRows();
    // The layout the rows of `group` go to, made when first asked for.
    QFormLayout* rowsOf(const std::string& group);

    QVBoxLayout* m_layout;
    QCheckBox* m_groupSwitch;
    std::function<void(bool)> m_groupedClicked;
    QFormLayout* m_form;  // the rows of no group and, without sections, all of them
    QVBoxLayout* m_sectionLayout;  // the sections of no other group, under those rows
    bool m_useSections = false;
    QString m_stateKey;
    std::vector<std::string> m_folded;
    std::unique_ptr<SettingSections> m_sections;
    std::vector<std::pair<std::string, QFormLayout*>> m_groupRows;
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
