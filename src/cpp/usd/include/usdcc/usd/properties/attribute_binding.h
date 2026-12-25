#pragma once

#include "usdcc/core/export.h"

#include "usdcc/usd/stage.h"

#include <pxr/base/tf/token.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/valueTypeName.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>

#include <QObject>
#include <QPointer>

#include <cstddef>
#include <optional>
#include <QString>

namespace usdcc::usd {
class UndoManager;
}

namespace usdcc::usd::properties {

class PropertyEditor;

// Connects one PropertyEditor to one UsdAttribute (docs/done/ATTRIBUTE_EDITOR.md
// §2.1): an edit gesture opens an undo session, every live value is written
// with UsdAttribute::Set() so the viewport follows, and the gesture's end
// commits the session (one undo step) or, on cancel, rolls it back.
//
// Without an UndoManager (the data-type gallery's scratch stage) edits are
// written directly and a cancel restores the value the gesture started from.
//
// refresh() pulls the attribute's value at the stage's time into the editor; it is
// skipped while a gesture is in progress so live notices can't fight the user.
// Edits go through usdcc::usd::anim::setValue() (docs/done/ANIMATION.md §4.5): the default, or a
// key at the stage's time when the attribute is animated or auto-key is on.
class USDCC_USD_UI_API AttributeBinding : public QObject {
    Q_OBJECT

public:
    AttributeBinding(PXR_NS::UsdAttribute attribute, PropertyEditor* editor, StageRefPtr stage,
                     UndoManager* undoManager, QObject* parent = nullptr);
    // For an attribute that may not exist yet, such as a shader input its definition
    // describes (docs/done/MATERIAL_EDITOR.md §7.1): until it does, the editor shows `fallback`,
    // and the first edit creates it as `type`, in the same undo step.
    AttributeBinding(const PXR_NS::UsdPrim& prim, const PXR_NS::TfToken& name, const PXR_NS::SdfValueTypeName& type,
                     PXR_NS::VtValue fallback, PropertyEditor* editor, StageRefPtr stage, UndoManager* undoManager,
                     QObject* parent = nullptr);
    // Destroyed mid-gesture (the sheet rebuilt under a drag, for a script's or a peer's
    // edit): the gesture ends as if released, so its undo session doesn't stay open.
    ~AttributeBinding() override;

    const PXR_NS::UsdAttribute& attribute() const { return m_attribute; }
    // Whether the attribute exists: always, unless made with a fallback.
    bool exists() const;
    PropertyEditor* editor() const { return m_editor; }
    bool isEditing() const { return m_editing; }

    void refresh();
    // Clears the authored value in the edit target (undoable).
    void resetToDefault();

    // The value shown for an attribute: the one it has at `time`. At the default time
    // (no stage, so no timeline: the data-type gallery), an attribute that only has
    // samples shows its first.
    static PXR_NS::VtValue currentValue(const PXR_NS::UsdAttribute& attribute,
                                        PXR_NS::UsdTimeCode time = PXR_NS::UsdTimeCode::Default());
    // What an array's summary shows at `time` (PropertyEditor::setArraySummary()), when
    // that's cheaper than reading it: between two time samples, where USD would
    // interpolate every element, the first `count` interpolated the same way, and the size.
    // Empty when reading the whole array costs no more (a default, a time on a sample).
    struct ArraySummary {
        std::size_t size = 0;
        PXR_NS::VtValue head;  // an array of the first elements; the whole one if it's held
    };
    static std::optional<ArraySummary> arraySummary(const PXR_NS::UsdAttribute& attribute, PXR_NS::UsdTimeCode time,
                                                    std::size_t count);
    // The time values are read at: the stage's (Stage::timeCode()), the default without one.
    PXR_NS::UsdTimeCode time() const;

Q_SIGNALS:
    void valueWritten(const PXR_NS::VtValue& value);
    void editCommitted();

private:
    void onEditStarted();
    void onValueEdited(const PXR_NS::VtValue& value);
    void onEditFinished();
    void onEditCanceled();

    // Creates the attribute if it doesn't exist, as the fallback constructor said.
    bool ensureAttribute();

    PXR_NS::UsdAttribute m_attribute;
    PropertyEditor* m_editor;
    StageRefPtr m_stage;
    QPointer<UndoManager> m_undoManager;  // a panel's, which may go first
    bool m_editing = false;
    PXR_NS::VtValue m_startValue;
    bool m_startAuthored = false;
    PXR_NS::UsdPrim m_prim;  // with a fallback: where it's created
    PXR_NS::TfToken m_name;
    PXR_NS::SdfValueTypeName m_type;
    PXR_NS::VtValue m_fallback;
    bool m_creates = false;
};

}  // namespace usdcc::usd::properties
