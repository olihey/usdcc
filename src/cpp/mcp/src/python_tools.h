#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <memory>

namespace usdcc::scripting {
class PythonRuntime;
}

namespace usdcc::mcp {

// The tools of the Python module usdcc.mcp (docs/in-progress/MCP.md §5.1), as JSON. Main thread
// only.
class PythonTools {
public:
    explicit PythonTools(scripting::PythonRuntime& python);
    ~PythonTools();
    PythonTools(const PythonTools&) = delete;
    PythonTools& operator=(const PythonTools&) = delete;

    // Imports the module. `changed` gets every tool, as tools/list describes it, at once and
    // each time one is added or removed. False, with the reason, when Python can't.
    bool start(std::function<void(const QJsonArray&)> changed, QString* error);
    void stop();

    // The undo step a call is, "AI: Scale the cube"; empty when it is none: the tool only reads,
    // or undoes. `full`: with Full access.
    QString step(const QString& name, const QJsonObject& arguments, bool full);
    // Runs a tool: its result as tools/call gives it. What it raises is a result too, with
    // `isError` and the traceback. Without `full`, only one that reads.
    QJsonObject call(const QString& name, const QJsonObject& arguments, bool full);

private:
    struct Impl;
    scripting::PythonRuntime& m_python;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace usdcc::mcp
