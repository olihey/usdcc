#pragma once

#include <QString>

#include <memory>

namespace usdcc::scripting {
class PythonRuntime;
}

namespace usdcc::mcp {

// Lets an AI client see this usdcc (docs/in-progress/MCP.md): an MCP server on 127.0.0.1, whose
// tools are the Python functions of usdcc.mcp. Only the reading ones are offered and run.
//
// It has a thread of its own, so it answers while the main thread runs a script: what doesn't
// need the app at once, a tool's call with "busy". Calls are queued to the main thread, where
// one runs at a time, in the order they came. One whose client has gone by its turn is dropped.
//
// Made and destroyed on the main thread, outside any run; the runtime outlives it.
class McpServer {
public:
    explicit McpServer(scripting::PythonRuntime& python);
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

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace usdcc::mcp
