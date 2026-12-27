#pragma once

#include "usdcc/core/signal.h"

#include <QElapsedTimer>
#include <QString>

#include <memory>

namespace usdcc::scripting {
class PythonRuntime;
class ScriptRunner;
}  // namespace usdcc::scripting

namespace usdcc::mcp {

// What AI clients may do (docs/in-progress/MCP.md §7).
enum class Access {
    Read,  // only the tools that change nothing
    Full,  // all of them: run_python has the user's rights
};

// Lets an AI client see this usdcc, and change it where the user allows that
// (docs/in-progress/MCP.md): an MCP server on 127.0.0.1, whose tools are the Python functions of
// usdcc.mcp. A call to one that edits is one undo step on each stage it changes.
//
// It has a thread of its own, so it answers while the main thread runs a script: what doesn't
// need the app at once, a tool's call with "busy". Calls are queued to the main thread, where
// one runs at a time, in the order they came. One whose client has gone by its turn is dropped;
// one whose client leaves while it runs, or whose time is up, is stopped (§5.2).
//
// Made, used and destroyed on the main thread, outside any run; the runtime and the runner
// outlive it.
class McpServer {
public:
    McpServer(scripting::PythonRuntime& python, scripting::ScriptRunner& runner);
    ~McpServer();
    McpServer(const McpServer&) = delete;
    McpServer& operator=(const McpServer&) = delete;

    // Starts listening, at the first free port from `port` on; 0 is any free one. False, with
    // the reason in `error`, if it couldn't.
    bool listen(quint16 port, QString* error = nullptr);
    // Stops. Also from the destructor.
    void close();
    bool isListening() const;
    // Where it listens; 0 and empty when it doesn't.
    quint16 port() const;
    QString url() const;

    // Read unless set. At once, for calls that wait too.
    void setAccess(Access access);
    Access access() const;

    // The last call that ran, for the status bar.
    struct LastCall {
        QString client;  // "Claude Code"; may be empty
        QString what;    // the tool, or what it said it does: "Scale the cube"
        QElapsedTimer since;  // from its end on; not valid when there was none
    };
    const LastCall& lastCall() const;
    // A call has ended.
    core::Signal<> called;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace usdcc::mcp
