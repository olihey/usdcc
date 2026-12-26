#pragma once

#include "usdcc/core/signal.h"
#include "usdcc/mcp/mcp_server.h"

#include <QString>

#include <string>

namespace usdcc::mcp {

// Settings > AI (docs/in-progress/MCP.md §7): whether AI clients may connect, and where.
inline constexpr auto kEnabledKey = "Mcp/enabled";
inline constexpr auto kPortKey = "Mcp/port";
inline constexpr auto kClientSetupKey = "Mcp/clientSetup";
inline constexpr int kDefaultPort = 47811;

// Whether, and how, the command line turns the server on: --mcp, or --mcp=read.
enum class CommandLineAccess {
    None,
    Read,
    Unknown,  // anything else: "full" isn't there yet
};
CommandLineAccess accessFromText(const QString& text);

// The app's MCP server, as the settings have it: started and stopped as they change.
class McpService {
public:
    // Settings > AI. Before anything reads them; makes no service.
    static void defineSettings();

    explicit McpService(scripting::PythonRuntime& python);
    ~McpService();
    McpService(const McpService&) = delete;
    McpService& operator=(const McpService&) = delete;

    // Starts following the settings. `forced` (--mcp) turns the server on for this run without
    // changing them, until the user changes the setting; not where a studio locked it off.
    void start(bool forced);
    // Stops for good: nothing starts it again. Also from the destructor.
    void stop();

    const McpServer& server() const { return m_server; }
    // What connects Claude Code to it: a line for a terminal.
    QString clientSetup() const;

private:
    void defineClientSetup();
    void apply();
    void changed(const std::string& key);

    McpServer m_server;
    bool m_started = false;
    bool m_forced = false;
    QString m_problem;  // why it isn't listening although it should be
    core::Signal<const std::string&>::Connection m_settingChanged;
};

}  // namespace usdcc::mcp
