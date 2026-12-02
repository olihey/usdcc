#include "usdcc/scripting/script_runner.h"

#include "usdcc/scripting/python_runtime.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QString>

namespace usdcc::scripting {

ScriptRunner::ScriptRunner(PythonRuntime& runtime, usdcc::usd::StageManager& stages, usdcc::usd::UndoManager& undo)
    : m_runtime(runtime), m_stages(stages), m_undo(undo) {}

template <typename Run>
bool ScriptRunner::runAsOneStep(const std::string& name, Run&& run) {
    const QString description = QStringLiteral("Run %1").arg(QString::fromStdString(name));
    m_undo.beginGlobalEdit(m_stages, description);
    bool ok = false;
    try {
        ok = run();
    } catch (...) {
        // Ended, or every later edit on every stage would be part of this one.
        m_lastUndoSteps = m_undo.endGlobalEdit(QStringLiteral("%1 (failed)").arg(description));
        throw;
    }
    m_lastUndoSteps = m_undo.endGlobalEdit(ok ? QString() : QStringLiteral("%1 (failed)").arg(description));
    return ok;
}

ScriptRunner::Result ScriptRunner::execute(const std::string& code, const Options& options) {
    Result result;
    const QFileInfo file(QString::fromStdString(options.name));
    const std::string step = file.isAbsolute() ? file.fileName().toStdString() : options.name;
    QElapsedTimer timer;
    timer.start();
    result.ok = runAsOneStep(step, [&] {
        return m_runtime.runString(code, options.name, options.scope, options.firstLine, &result.error);
    });
    result.ms = timer.elapsed();
    result.undoSteps = m_lastUndoSteps;
    return result;
}

bool ScriptRunner::run(const std::string& code, const std::string& name, PythonRuntime::Namespace scope) {
    Options options;
    options.name = name;
    options.scope = scope;
    return execute(code, options).ok;
}

bool ScriptRunner::runFile(const std::filesystem::path& file, PythonRuntime::Namespace scope) {
    const std::u8string fileName = file.filename().u8string();
    return runAsOneStep(std::string(fileName.begin(), fileName.end()),
                        [&] { return m_runtime.runFile(file, scope); });
}

}  // namespace usdcc::scripting
