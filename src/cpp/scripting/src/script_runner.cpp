#include "usdcc/scripting/script_runner.h"

#include "usdcc/scripting/python_runtime.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QString>

#include <algorithm>
#include <vector>

namespace usdcc::scripting {

namespace {
// The undo step of a script of this name.
QString stepOf(const std::string& name) { return QStringLiteral("Run %1").arg(QString::fromStdString(name)); }
}  // namespace

ScriptRunner::ScriptRunner(PythonRuntime& runtime, usdcc::usd::StageManager& stages, usdcc::usd::UndoManager& undo)
    : m_runtime(runtime), m_stages(stages), m_undo(undo) {}

bool ScriptRunner::runAsOneStep(const QString& step, const std::function<bool()>& work) {
    m_undo.beginGlobalEdit(m_stages, step);
    bool ok = false;
    try {
        ok = work();
    } catch (...) {
        // Ended, or every later edit on every stage would be part of this one.
        m_lastUndoSteps = m_undo.endGlobalEdit(QStringLiteral("%1 (failed)").arg(step));
        throw;
    }
    m_lastUndoSteps = m_undo.endGlobalEdit(ok ? QString() : QStringLiteral("%1 (failed)").arg(step));
    return ok;
}

bool ScriptRunner::isMidEdit() const {
    if (m_undo.isGlobalEditing()) return true;
    const std::vector<usdcc::usd::StageRefPtr> stages = m_stages.stages();
    return std::any_of(stages.begin(), stages.end(), [this](const usdcc::usd::StageRefPtr& stage) { return m_undo.isEditing(stage); });
}

ScriptRunner::Result ScriptRunner::execute(const std::string& code, const Options& options) {
    Result result;
    const QFileInfo file(QString::fromStdString(options.name));
    const std::string step = file.isAbsolute() ? file.fileName().toStdString() : options.name;
    QElapsedTimer timer;
    timer.start();
    result.ok = runAsOneStep(stepOf(step), [&] {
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
    return runAsOneStep(stepOf(std::string(fileName.begin(), fileName.end())),
                        [&] { return m_runtime.runFile(file, scope); });
}

}  // namespace usdcc::scripting
