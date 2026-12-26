// usdcc.primvars.register_visualizer()'s native part (docs/done/PRIMVAR_VISUALIZERS.md §9): a
// PrimvarVisualizer whose lines come from Python, built on the main thread.
// pybind11 (and with it Python.h) first: Python.h must precede the standard headers.
#include "python_object.h"

#include "usdcc/usd/primvar_visualizers.h"

#include <pybind11/stl.h>

#include <pxr/base/tf/type.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/schemaRegistry.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdUtils/stageCache.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace usdcc::scripting {

namespace py = pybind11;
using namespace PXR_NS;

namespace {

py::object primvarsBridge(const char* name) { return py::module_::import("usdcc.primvars").attr(name); }

// The visualizers registered from Python, which call into it.
std::set<std::string>& pythonVisualizers() {
    static std::set<std::string> ids;
    return ids;
}

const char* sourceName(usdcc::usd::VisualizerSource source) {
    switch (source) {
        case usdcc::usd::VisualizerSource::Primvar:
            return "primvar";
        case usdcc::usd::VisualizerSource::Attribute:
            return "attribute";
        case usdcc::usd::VisualizerSource::Computed:
            return "computed";
    }
    return "";
}

// A subject as Python's VisualizerSubject is made from.
py::tuple subjectArgs(const usdcc::usd::VisualizerSubject& subject) {
    return py::make_tuple(subject.name, sourceName(subject.source), subject.type ? subject.type.GetAsToken().GetString() : std::string(),
                          subject.interpolation.GetString(), subject.elementSize, subject.indexed, subject.timeVarying);
}

long cacheIdOf(const UsdPrim& prim) {
    const UsdStageWeakPtr stage = prim.GetStage();
    if (!stage) return -1;
    return UsdUtilsStageCache::Get().GetId(UsdStageRefPtr(stage)).ToLongInt();
}

// Doubles from what _visualizer_build() returns: bytes of native doubles.
std::vector<double> doublesOf(const py::bytes& bytes) {
    const std::string data = bytes;
    std::vector<double> values(data.size() / sizeof(double));
    if (!values.empty()) std::memcpy(values.data(), data.data(), values.size() * sizeof(double));
    return values;
}

// Python's answer for one prim, as _visualizer_build() returns it: (segments, colors, problem,
// elements, stride), the segments six doubles a line in world space, the colors none, one for
// all or one a line, four doubles each.
void readAnswer(const py::tuple& answer, const GfVec4f& color, usdcc::usd::VisualizerOutput& output) {
    const std::vector<double> segments = doublesOf(answer[0].cast<py::bytes>());
    const std::vector<double> colors = doublesOf(answer[1].cast<py::bytes>());
    output.problem = answer[2].cast<std::string>();
    const std::size_t lines = segments.size() / 6;
    output.elements = std::max<std::size_t>(answer[3].cast<std::size_t>(), lines);
    output.stride = std::max<std::size_t>(answer[4].cast<std::size_t>(), 1);
    output.lines.reserve(lines);
    const bool each = colors.size() == lines * 4 && lines > 0;
    const GfVec4f all = colors.size() == 4 ? GfVec4f(float(colors[0]), float(colors[1]), float(colors[2]), float(colors[3])) : color;
    for (std::size_t line = 0; line < lines; ++line) {
        const double* s = segments.data() + line * 6;
        const GfVec4f lineColor =
            each ? GfVec4f(float(colors[line * 4]), float(colors[line * 4 + 1]), float(colors[line * 4 + 2]), float(colors[line * 4 + 3])) : all;
        output.lines.push_back({GfVec3d(s[0], s[1], s[2]), GfVec3d(s[3], s[4], s[5]), lineColor});
    }
}

std::vector<TfType> primTypesOf(const std::vector<std::string>& names) {
    std::vector<TfType> types;
    for (const std::string& name : names) {
        TfType type = UsdSchemaRegistry::GetTypeFromSchemaTypeName(TfToken(name));
        if (type.IsUnknown()) type = TfType::FindByName(name);
        if (type.IsUnknown()) throw py::value_error("no prim type '" + name + "'");
        types.push_back(type);
    }
    return types;
}

std::vector<SdfValueTypeName> valueTypesOf(const std::vector<std::string>& names) {
    std::vector<SdfValueTypeName> types;
    for (const std::string& name : names) {
        const SdfValueTypeName type = SdfSchema::GetInstance().FindType(name);
        if (!type) throw py::value_error("no value type '" + name + "'");
        types.push_back(type);
    }
    return types;
}

std::vector<usdcc::usd::VisualizerSource> sourcesOf(const std::vector<std::string>& names) {
    std::vector<usdcc::usd::VisualizerSource> sources;
    for (const std::string& name : names) {
        if (name == "primvar") {
            sources.push_back(usdcc::usd::VisualizerSource::Primvar);
        } else if (name == "attribute") {
            sources.push_back(usdcc::usd::VisualizerSource::Attribute);
        } else if (name == "computed") {
            sources.push_back(usdcc::usd::VisualizerSource::Computed);
        } else {
            throw py::value_error("a source is 'primvar', 'attribute' or 'computed', not '" + name + "'");
        }
    }
    return sources;
}

template <class T>
std::vector<TfToken> tokensOf(const std::vector<T>& names) {
    return std::vector<TfToken>(names.begin(), names.end());
}

}  // namespace

void bindPrimvarVisualizers(py::module_& m) {
    m.def(
        "register_primvar_visualizer",
        [](const std::string& id, const std::string& label, py::object build, const std::vector<std::string>& primTypes,
           const std::vector<std::string>& names, const std::vector<std::string>& roles, const std::vector<std::string>& types,
           const std::vector<std::string>& interpolations, const std::vector<std::string>& sources, py::object applies,
           std::tuple<float, float, float, float> color) {
            if (id.empty()) throw py::value_error("a primvar visualizer has an id");
            if (build.is_none()) throw py::value_error("a primvar visualizer builds its lines");
            const usdcc::usd::PrimvarVisualizer* existing = usdcc::usd::PrimvarVisualizers::instance().find(id);
            if (existing && !pythonVisualizers().count(id)) throw py::value_error("'" + id + "' isn't a visualizer from Python");
            usdcc::usd::PrimvarVisualizer visualizer;
            visualizer.id = id;
            visualizer.label = label.empty() ? id : label;
            visualizer.primTypes = primTypesOf(primTypes);
            visualizer.names = names;
            visualizer.roles = tokensOf(roles);
            visualizer.types = valueTypesOf(types);
            visualizer.interpolations = tokensOf(interpolations);
            visualizer.sources = sourcesOf(sources);
            visualizer.color = GfVec4f(std::get<0>(color), std::get<1>(color), std::get<2>(color), std::get<3>(color));
            auto pythonBuild = std::make_shared<PythonObject>(std::move(build));
            const GfVec4f lineColor = visualizer.color;
            visualizer.buildOnMainThread = [pythonBuild, lineColor](const UsdPrim& prim, UsdTimeCode time,
                                                                    const usdcc::usd::VisualizerInput& input,
                                                                    usdcc::usd::VisualizerOutput& output) {
                py::gil_scoped_acquire gil;
                try {
                    const usdcc::usd::PrimvarVisualizerOptions& options = input.options;
                    py::object seconds = time.IsDefault() ? py::none() : py::object(py::float_(time.GetValue()));
                    const py::tuple answer =
                        primvarsBridge("_visualizer_build")(pythonBuild->object, cacheIdOf(prim), input.prim.GetString(), seconds,
                                                            subjectArgs(input.subject), options.length, options.scaleByValue, input.maxLines);
                    readAnswer(answer, lineColor, output);
                } catch (std::exception& error) {
                    logPythonError(error);
                    output = usdcc::usd::VisualizerOutput();
                    output.problem = "Its Python code failed; the Log panel has the details.";
                }
            };
            if (!applies.is_none()) {
                auto pythonApplies = std::make_shared<PythonObject>(std::move(applies));
                visualizer.applies = [pythonApplies](const UsdPrim& prim, const usdcc::usd::VisualizerSubject& subject) {
                    py::gil_scoped_acquire gil;
                    try {
                        return primvarsBridge("_visualizer_applies")(pythonApplies->object, cacheIdOf(prim), prim.GetPath().GetString(),
                                                                     subjectArgs(subject))
                            .cast<bool>();
                    } catch (std::exception& error) {
                        logPythonError(error);
                        return false;
                    }
                };
            }
            usdcc::usd::PrimvarVisualizers::instance().add(std::move(visualizer));
            pythonVisualizers().insert(id);
        },
        py::arg("id"), py::arg("label"), py::arg("build"), py::arg("prim_types"), py::arg("names"), py::arg("roles"), py::arg("types"),
        py::arg("interpolations"), py::arg("sources"), py::arg("applies"), py::arg("color"));
    m.def(
        "unregister_primvar_visualizer",
        [](const std::string& id) {
            if (!pythonVisualizers().erase(id)) return false;
            return usdcc::usd::PrimvarVisualizers::instance().remove(id);
        },
        py::arg("id"));
    // Every visualizer, as (id, label).
    m.def("primvar_visualizers", []() {
        std::vector<std::pair<std::string, std::string>> result;
        for (const usdcc::usd::PrimvarVisualizer& visualizer : usdcc::usd::PrimvarVisualizers::instance().visualizers()) {
            result.emplace_back(visualizer.id, visualizer.label);
        }
        return result;
    });
}

void removeScriptedPrimvarVisualizers() {
    for (const std::string& id : pythonVisualizers()) usdcc::usd::PrimvarVisualizers::instance().remove(id);
    pythonVisualizers().clear();
}

}  // namespace usdcc::scripting
