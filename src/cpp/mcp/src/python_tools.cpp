// pybind11 (and with it Python.h) first: Python.h must precede the standard headers.
#if USDCC_HAS_PYTHON
#include <pybind11/embed.h>
#include <pybind11/functional.h>
#endif

#include "python_tools.h"

#include "protocol.h"

#include "usdcc/core/log.h"
#include "usdcc/scripting/python_runtime.h"

#include <QJsonDocument>

#include <exception>
#include <string>
#include <utility>

namespace usdcc::mcp {

#if USDCC_HAS_PYTHON
namespace py = pybind11;

struct PythonTools::Impl {
    std::function<void(const QJsonArray&)> changed;
    bool started = false;
};

namespace {
py::module_ toolsModule() { return py::module_::import("usdcc.mcp"); }
std::string textOf(const QJsonObject& arguments) { return QJsonDocument(arguments).toJson(QJsonDocument::Compact).toStdString(); }
}  // namespace

PythonTools::PythonTools(scripting::PythonRuntime& python) : m_python(python), m_impl(std::make_unique<Impl>()) {}

PythonTools::~PythonTools() { stop(); }

bool PythonTools::start(std::function<void(const QJsonArray&)> changed, QString* error) {
    if (!m_python.isAvailable()) {
        if (error) *error = QString::fromStdString(m_python.unavailableReason());
        return false;
    }
    m_impl->changed = std::move(changed);
    const py::gil_scoped_acquire gil;
    try {
        // Held by the module until stop(), which this object outlives.
        toolsModule().attr("_listen")(py::cpp_function([impl = m_impl.get()](const std::string& tools) {
            impl->changed(QJsonDocument::fromJson(QByteArray::fromStdString(tools)).array());
        }));
    } catch (const std::exception& problem) {
        if (error) *error = QString::fromUtf8(problem.what());
        return false;
    }
    m_impl->started = true;
    return true;
}

void PythonTools::stop() {
    if (!m_impl->started) return;
    m_impl->started = false;
    const py::gil_scoped_acquire gil;
    try {
        toolsModule().attr("_listen")(py::none());
    } catch (const std::exception& problem) {
        USDCC_LOG_WARNING("usdcc.mcp", "The tools' module couldn't be let go: {}", problem.what());
    }
}

QString PythonTools::step(const QString& name, const QJsonObject& arguments, bool full) {
    const py::gil_scoped_acquire gil;
    try {
        const py::object step = toolsModule().attr("_step")(name.toStdString(), textOf(arguments), full);
        return step.is_none() ? QString() : QString::fromStdString(step.cast<std::string>());
    } catch (const std::exception& problem) {
        USDCC_LOG_WARNING("usdcc.mcp", "{} has no name for its undo step: {}", name.toStdString(), problem.what());
        return QStringLiteral("AI: %1").arg(name);
    }
}

QJsonObject PythonTools::call(const QString& name, const QJsonObject& arguments, bool full) {
    const py::gil_scoped_acquire gil;
    try {
        const auto text = toolsModule().attr("_call")(name.toStdString(), textOf(arguments), full).cast<std::string>();
        const QJsonDocument result = QJsonDocument::fromJson(QByteArray::fromStdString(text));
        if (result.isObject()) return result.object();
        return protocol::failure(QStringLiteral("%1 returned something that isn't JSON").arg(name));
    } catch (const std::exception& problem) {
        return protocol::failure(QString::fromUtf8(problem.what()));
    }
}
#else
struct PythonTools::Impl {};

PythonTools::PythonTools(scripting::PythonRuntime& python) : m_python(python) {}
PythonTools::~PythonTools() = default;

bool PythonTools::start(std::function<void(const QJsonArray&)>, QString* error) {
    if (error) *error = QString::fromStdString(m_python.unavailableReason());
    return false;
}
void PythonTools::stop() {}
QString PythonTools::step(const QString&, const QJsonObject&, bool) { return {}; }
QJsonObject PythonTools::call(const QString&, const QJsonObject&, bool) { return {}; }
#endif

}  // namespace usdcc::mcp
