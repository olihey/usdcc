#include "usdcc/usd/properties/attribute_binding.h"

#include "usdcc/usd/anim_edit.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/base/gf/half.h>
#include <pxr/base/gf/math.h>
#include <pxr/base/gf/matrix2d.h>
#include <pxr/base/gf/matrix3d.h>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/quatd.h>
#include <pxr/base/gf/quatf.h>
#include <pxr/base/gf/quath.h>
#include <pxr/base/gf/timeCode.h>
#include <pxr/base/gf/vec2d.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec2h.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/gf/vec3h.h>
#include <pxr/base/gf/vec4d.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/gf/vec4h.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/usd/interpolation.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/timeCode.h>

#include <algorithm>

namespace usdcc::usd::properties {

using namespace PXR_NS;

AttributeBinding::AttributeBinding(UsdAttribute attribute, PropertyEditor* editor, StageRefPtr stage,
                                   UndoManager* undoManager, QObject* parent)
    : QObject(parent),
      m_attribute(std::move(attribute)),
      m_editor(editor),
      m_stage(std::move(stage)),
      m_undoManager(undoManager) {
    connect(editor, &PropertyEditor::editStarted, this, &AttributeBinding::onEditStarted);
    connect(editor, &PropertyEditor::valueEdited, this, &AttributeBinding::onValueEdited);
    connect(editor, &PropertyEditor::editFinished, this, &AttributeBinding::onEditFinished);
    connect(editor, &PropertyEditor::editCanceled, this, &AttributeBinding::onEditCanceled);
    refresh();
}

AttributeBinding::AttributeBinding(const UsdPrim& prim, const TfToken& name, const SdfValueTypeName& type, VtValue fallback,
                                   PropertyEditor* editor, StageRefPtr stage, UndoManager* undoManager, QObject* parent)
    : QObject(parent),
      m_attribute(prim.GetAttribute(name)),
      m_editor(editor),
      m_stage(std::move(stage)),
      m_undoManager(undoManager),
      m_prim(prim),
      m_name(name),
      m_type(type),
      m_fallback(std::move(fallback)),
      m_creates(true) {
    connect(editor, &PropertyEditor::editStarted, this, &AttributeBinding::onEditStarted);
    connect(editor, &PropertyEditor::valueEdited, this, &AttributeBinding::onValueEdited);
    connect(editor, &PropertyEditor::editFinished, this, &AttributeBinding::onEditFinished);
    connect(editor, &PropertyEditor::editCanceled, this, &AttributeBinding::onEditCanceled);
    refresh();
}

AttributeBinding::~AttributeBinding() {
    if (m_editing && m_undoManager && m_stage) m_undoManager->endEdit(m_stage);
}

bool AttributeBinding::exists() const { return m_attribute.IsValid() && m_attribute.IsDefined(); }

bool AttributeBinding::ensureAttribute() {
    if (exists()) return true;
    if (!m_creates || !m_prim || !m_type) return false;
    m_attribute = m_prim.CreateAttribute(m_name, m_type, /*custom=*/false);
    return exists();
}

VtValue AttributeBinding::currentValue(const UsdAttribute& attribute, UsdTimeCode time) {
    VtValue value;
    if (!attribute.Get(&value, time) && time.IsDefault() && attribute.GetNumTimeSamples() > 0) {
        attribute.Get(&value, UsdTimeCode::EarliestTime());
    }
    return value;
}

namespace {
// As USD interpolates a value (usd/interpolators.h): slerp for quaternions, else GfLerp.
template <class T>
T lerp(double alpha, const T& lower, const T& upper) {
    if constexpr (std::is_same_v<T, GfQuatd> || std::is_same_v<T, GfQuatf> || std::is_same_v<T, GfQuath>) {
        return GfSlerp(alpha, lower, upper);
    } else {
        return GfLerp(alpha, lower, upper);
    }
}

// The first `count` elements between `lower` and `upper`, if they hold arrays of a type USD
// interpolates (USD_LINEAR_INTERPOLATION_TYPES) of one size.
template <class... Ts>
std::optional<VtValue> interpolatedHead(const VtValue& lower, const VtValue& upper, double alpha, std::size_t count) {
    std::optional<VtValue> head;
    const auto one = [&]<class T>() {
        if (head || !lower.IsHolding<VtArray<T>>() || !upper.IsHolding<VtArray<T>>()) return;
        const VtArray<T>& a = lower.UncheckedGet<VtArray<T>>();
        const VtArray<T>& b = upper.UncheckedGet<VtArray<T>>();
        if (a.size() != b.size()) return;  // USD holds the lower one then
        VtArray<T> first(std::min(count, a.size()));
        for (std::size_t i = 0; i < first.size(); ++i) first[i] = lerp(alpha, a.cdata()[i], b.cdata()[i]);
        head = VtValue(std::move(first));
    };
    (one.template operator()<Ts>(), ...);
    return head;
}
}  // namespace

std::optional<AttributeBinding::ArraySummary> AttributeBinding::arraySummary(const UsdAttribute& attribute, UsdTimeCode time,
                                                                             std::size_t count) {
    if (time.IsDefault() || !attribute || !attribute.GetTypeName().IsArray()) return std::nullopt;
    double lower = 0.0, upper = 0.0;
    bool hasSamples = false;
    if (!attribute.GetBracketingTimeSamples(time.GetValue(), &lower, &upper, &hasSamples) || !hasSamples || lower == upper) {
        return std::nullopt;  // on a sample, or held before the first or after the last: nothing to interpolate
    }
    // The samples themselves, which a layer in memory hands over without a copy.
    VtValue a, b;
    if (!attribute.Get(&a, UsdTimeCode(lower)) || !a.IsArrayValued()) return std::nullopt;
    ArraySummary summary;
    summary.size = a.GetArraySize();
    if (attribute.GetStage()->GetInterpolationType() == UsdInterpolationTypeLinear && attribute.Get(&b, UsdTimeCode(upper))) {
        const double alpha = (time.GetValue() - lower) / (upper - lower);
        if (std::optional<VtValue> head =
                interpolatedHead<GfHalf, float, double, GfTimeCode, GfMatrix2d, GfMatrix3d, GfMatrix4d, GfVec2d, GfVec2f, GfVec2h,
                                 GfVec3d, GfVec3f, GfVec3h, GfVec4d, GfVec4f, GfVec4h, GfQuatd, GfQuatf, GfQuath>(a, b, alpha, count)) {
            summary.head = std::move(*head);
            return summary;
        }
    }
    summary.head = std::move(a);  // held: the lower sample is the value
    return summary;
}

UsdTimeCode AttributeBinding::time() const { return m_stage ? m_stage->timeCode() : UsdTimeCode::Default(); }

void AttributeBinding::refresh() {
    if (m_editing) return;
    if (exists()) {
        if (m_editor->showsArraySummary()) {
            // A summary shows formatValue()'s first three elements.
            if (std::optional<ArraySummary> summary = arraySummary(m_attribute, time(), 3)) {
                if (summary->head.GetArraySize() == summary->size) {
                    m_editor->setValue(summary->head);  // held: that's all of it
                } else {
                    m_editor->setArraySummary(summary->size, summary->head,
                                              [attribute = m_attribute, at = time()]() { return currentValue(attribute, at); });
                }
                return;
            }
        }
        m_editor->setValue(currentValue(m_attribute, time()));
    } else if (m_creates) {
        m_editor->setValue(m_fallback);
    }
}

void AttributeBinding::resetToDefault() {
    if (!exists()) return;
    if (m_undoManager && m_stage) {
        m_undoManager->apply(m_stage, tr("Reset %1").arg(QString::fromStdString(m_attribute.GetName().GetString())),
                             [this]() { return m_attribute.Clear(); });
    } else {
        m_attribute.Clear();
    }
    refresh();
}

void AttributeBinding::onEditStarted() {
    if (m_editing) return;
    m_editing = true;
    const bool existed = exists();
    m_startValue = existed ? currentValue(m_attribute, time()) : m_fallback;
    m_startAuthored = existed && m_attribute.HasAuthoredValue();
    const std::string name = existed ? m_attribute.GetName().GetString() : m_name.GetString();
    if (m_undoManager && m_stage) {
        // A paste names its own step (PropertyEditor::applyValue()).
        const QString& described = m_editor->editDescription();
        m_undoManager->beginEdit(m_stage, (described.isEmpty() ? tr("Edit %1") : described).arg(QString::fromStdString(name)));
    }
    // Inside the session, so that undoing the edit removes it again.
    if (!existed) ensureAttribute();
}

void AttributeBinding::onValueEdited(const VtValue& value) {
    if (value.IsEmpty() || (!exists() && !m_creates)) return;
    // A single-shot edit can arrive without a gesture around it in odd cases;
    // treat it as one.
    const bool implicitGesture = !m_editing;
    if (implicitGesture) onEditStarted();
    // A default, or a key at the stage's time when the attribute is animated or auto-key
    // is on (docs/done/ANIMATION.md §4.5).
    if (exists() && anim::setValue(m_attribute, value, time(), anim::autoKey())) {
        Q_EMIT valueWritten(value);
    }
    if (implicitGesture) onEditFinished();
}

void AttributeBinding::onEditFinished() {
    if (!m_editing) return;
    m_editing = false;
    if (m_undoManager && m_stage) {
        m_undoManager->endEdit(m_stage);
    }
    refresh();
    Q_EMIT editCommitted();
}

void AttributeBinding::onEditCanceled() {
    if (!m_editing) return;
    m_editing = false;
    if (m_undoManager && m_stage) {
        m_undoManager->cancelEdit(m_stage);
    } else if (m_startAuthored) {
        anim::setValue(m_attribute, m_startValue, time(), /*autoKey=*/false);
    } else if (exists()) {
        m_attribute.ClearDefault();
    }
    refresh();
}

}  // namespace usdcc::usd::properties
