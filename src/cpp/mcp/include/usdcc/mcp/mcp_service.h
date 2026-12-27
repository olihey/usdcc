#pragma once

#include "usdcc/core/signal.h"
#include "usdcc/mcp/mcp_server.h"

#include <QString>

#include <string>

namespace usdcc::mcp {

// Settings > AI (docs/in-progress/MCP.md §7): whether AI clients may connect, what they may do,
// and where.
inline constexpr auto kEnabledKey = "Mcp/enabled";
inline constexpr auto kAccessKey = "Mcp/access";
inline constexpr auto kPortKey = "Mcp/port";
inline constexpr auto kClientSetupKey = "Mcp/clientSetup";
inline constexpr int kDefaultPort = 47811;
// The values of the access setting.
inline constexpr auto kReadOnly = "Read only";
inline constexpr auto kFull = "Full";

// Whether, and how, the command line turns the server on: --mcp, --mcp=read or --mcp=full.
enum class CommandLineAccess {
    None,
    Read,
    Full,
    Unknown,  // anything else
};
CommandLineAccess accessFromText(const QString& text);

// The app's MCP server, as the settings have it: started and stopped as they change.
class McpService {
public:
    // Settings > AI. Before anything reads them; makes no service.
    static void defineSettings();

    McpService(scripting::PythonRuntime& python, scripting::ScriptRunner& runner);
    ~McpService();
    McpService(const McpService&) = delete;
    McpService& operator=(const McpService&) = delete;

    // Starts following the settings. `forced` (--mcp) turns the server on for this run, with that
    // access, without changing them, until the user changes one of the two; not where a studio
    // locked it off, or to reading.
    void start(CommandLineAccess forced = CommandLineAccess::None);
    // Stops for good: nothing starts it again. Also from the destructor.
    void stop();

    McpServer& server() { return m_server; }
    const McpServer& server() const { return m_server; }
    // What connects Claude Code to it: a line for a terminal.
    QString clientSetup() const;

private:
    void defineClientSetup();
    Access wantedAccess() const;
    void apply();
    void changed(const std::string& key);

    McpServer m_server;
    bool m_started = false;
    CommandLineAccess m_forced = CommandLineAccess::None;
    QString m_problem;  // why it isn't listening although it should be
    core::Signal<const std::string&>::Connection m_settingChanged;
};

}  // namespace usdcc::mcp
