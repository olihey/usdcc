#pragma once

// A renderer's settings between Python and C++ (docs/done/FINAL_RENDER.md §6.1,
// docs/done/RENDER_VIEW_PANEL.md §9): usdcc.render.setting() dicts as RenderSettingFields, and
// their values both ways. For the final renderers and the render view panels written in Python.
// Include after python_object.h.

#include "python_object.h"

#include "usdcc/usd/render/final_renderer.h"

#include <pxr/base/vt/value.h>

#include <string>
#include <vector>

namespace usdcc::scripting {

// A value as Python has it: bool, int, float, str, an (r, g, b) tuple; None for anything else.
pybind11::object pythonSettingValue(const PXR_NS::VtValue& value);

// A Python value as a field of `type` stores its default: bool, int, float, TfToken for a choice,
// GfVec3f for a color, std::string. None is empty. Raises (pybind11's cast) for another kind.
PXR_NS::VtValue fieldDefaultValue(const pybind11::handle& value, usdcc::render::RenderSettingField::Type type);

// Any Python value as it is (bool, int, float, str, a 3-sequence of numbers as GfVec3d), for
// render::fieldValueOf() to make the field's type of. Empty for None or another kind.
PXR_NS::VtValue pythonValueAsIs(const pybind11::handle& value);

// usdcc.render.setting() dicts (an iterable of them) as fields. Raises a ValueError for an
// unknown type and what pybind11's casts raise.
std::vector<usdcc::render::RenderSettingField> settingFieldsFromPython(const pybind11::handle& schema);

}  // namespace usdcc::scripting
