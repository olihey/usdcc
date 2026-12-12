// pybind11 (and with it Python.h) first: Python.h must precede the standard headers.
#include "render_setting_python.h"

#include <pybind11/stl.h>

#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/token.h>

#include <cstdint>

namespace py = pybind11;

namespace usdcc::scripting {

using usdcc::render::RenderSettingField;

py::object pythonSettingValue(const PXR_NS::VtValue& value) {
    if (value.IsHolding<bool>()) return py::bool_(value.UncheckedGet<bool>());
    if (value.IsHolding<int>()) return py::int_(value.UncheckedGet<int>());
    if (value.IsHolding<unsigned int>()) return py::int_(value.UncheckedGet<unsigned int>());
    if (value.IsHolding<float>()) return py::float_(value.UncheckedGet<float>());
    if (value.IsHolding<double>()) return py::float_(value.UncheckedGet<double>());
    if (value.IsHolding<std::string>()) return py::str(value.UncheckedGet<std::string>());
    if (value.IsHolding<PXR_NS::TfToken>()) return py::str(value.UncheckedGet<PXR_NS::TfToken>().GetString());
    if (value.IsHolding<PXR_NS::GfVec3f>()) {
        const PXR_NS::GfVec3f v = value.UncheckedGet<PXR_NS::GfVec3f>();
        return py::make_tuple(v[0], v[1], v[2]);
    }
    if (value.IsHolding<PXR_NS::GfVec3d>()) {
        const PXR_NS::GfVec3d v = value.UncheckedGet<PXR_NS::GfVec3d>();
        return py::make_tuple(v[0], v[1], v[2]);
    }
    return py::none();
}

PXR_NS::VtValue fieldDefaultValue(const py::handle& value, RenderSettingField::Type type) {
    using Type = RenderSettingField::Type;
    if (value.is_none()) return {};
    switch (type) {
        case Type::Bool: return PXR_NS::VtValue(value.cast<bool>());
        case Type::Int: return PXR_NS::VtValue(value.cast<int>());
        case Type::Float: return PXR_NS::VtValue(value.cast<float>());
        case Type::Color: {
            const auto rgb = value.cast<std::vector<float>>();
            if (rgb.size() != 3) throw py::value_error("a color is three numbers");
            return PXR_NS::VtValue(PXR_NS::GfVec3f(rgb[0], rgb[1], rgb[2]));
        }
        case Type::Choice: return PXR_NS::VtValue(PXR_NS::TfToken(value.cast<std::string>()));
        case Type::String:
        default: return PXR_NS::VtValue(value.cast<std::string>());
    }
}

PXR_NS::VtValue pythonValueAsIs(const py::handle& value) {
    if (value.is_none()) return {};
    // bool before int: Python's bool is an int.
    if (py::isinstance<py::bool_>(value)) return PXR_NS::VtValue(value.cast<bool>());
    if (py::isinstance<py::int_>(value)) {
        const long long number = value.cast<long long>();
        if (number >= INT32_MIN && number <= INT32_MAX) return PXR_NS::VtValue(static_cast<int>(number));
        return PXR_NS::VtValue(static_cast<double>(number));
    }
    if (py::isinstance<py::float_>(value)) return PXR_NS::VtValue(value.cast<double>());
    if (py::isinstance<py::str>(value)) return PXR_NS::VtValue(value.cast<std::string>());
    if (py::isinstance<py::sequence>(value) && py::len(value) == 3) {
        try {
            const auto rgb = value.cast<std::vector<double>>();
            return PXR_NS::VtValue(PXR_NS::GfVec3d(rgb[0], rgb[1], rgb[2]));
        } catch (const py::cast_error&) {
            return {};
        }
    }
    return {};
}

namespace {
RenderSettingField::Type fieldType(const std::string& name) {
    using Type = RenderSettingField::Type;
    if (name == "bool") return Type::Bool;
    if (name == "int") return Type::Int;
    if (name == "float") return Type::Float;
    if (name == "choice") return Type::Choice;
    if (name == "color") return Type::Color;
    if (name == "string") return Type::String;
    throw py::value_error("no setting type '" + name + "' (bool, int, float, string, choice or color)");
}
}  // namespace

std::vector<RenderSettingField> settingFieldsFromPython(const py::handle& schema) {
    std::vector<RenderSettingField> fields;
    if (schema.is_none()) return fields;
    for (const py::handle item : schema) {
        const py::dict d = py::reinterpret_borrow<py::dict>(item);
        RenderSettingField field;
        field.attribute = py::str(d["attribute"]);
        field.rendererKey = PXR_NS::TfToken(d.contains("key") && !d["key"].is_none() ? std::string(py::str(d["key"])) : field.attribute);
        field.label = d.contains("label") ? std::string(py::str(d["label"])) : field.attribute;
        if (d.contains("group") && !d["group"].is_none()) field.group = py::str(d["group"]);
        if (d.contains("help") && !d["help"].is_none()) field.help = py::str(d["help"]);
        field.type = fieldType(d.contains("type") ? std::string(py::str(d["type"])) : "string");
        if (d.contains("choices") && !d["choices"].is_none()) field.choices = d["choices"].cast<std::vector<std::string>>();
        if (d.contains("minimum") && d.contains("maximum") && !d["minimum"].is_none() && !d["maximum"].is_none()) {
            field.hasRange = true;
            field.minimum = d["minimum"].cast<double>();
            field.maximum = d["maximum"].cast<double>();
        }
        const py::object defaultValue = d.contains("default") ? py::object(d["default"]) : py::object(py::none());
        field.defaultValue = fieldDefaultValue(defaultValue, field.type);
        if (d.contains("role") && !d["role"].is_none()) {
            field.role = py::str(d["role"]);
            if (!usdcc::render::roles::known(field.role)) throw py::value_error("'" + field.role + "' isn't a role");
        }
        if (d.contains("role_scale") && !d["role_scale"].is_none()) field.roleScale = d["role_scale"].cast<double>();
        fields.push_back(std::move(field));
    }
    return fields;
}

}  // namespace usdcc::scripting
