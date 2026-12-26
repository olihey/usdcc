#pragma once

// usdcc's command line (docs/done/SCRIPTING.md §6, docs/done/PLUGINS.md §2):
//   usdcc [--script file.py]... [--no-startup-scripts] [--no-plugins] [--open-session name]
//         [--plugin-path folder]... [--mcp[=read|full]] [stage]

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QStringList>

class QCoreApplication;

namespace usdcc::app {

class CommandLine {
public:
    // Reads the arguments, and prints nothing: see endsWithMessage().
    // Qt's own options (-platform, ...) are already gone from the arguments here.
    explicit CommandLine(const QCoreApplication& app);

    // Whether the arguments ask for the help, or can't be read (an unknown option, a missing
    // value): the app then only says so.
    bool endsWithMessage() const { return m_endsWithMessage; }

    // Prints the help on stdout and exits with 0, or what is wrong on stderr and exits with 1.
    // On Windows, without a console or a redirected stream, Qt shows a message box instead.
    // Only for endsWithMessage(), and once nothing captures the two streams.
    [[noreturn]] void showMessageAndExit();

    QCommandLineParser parser;
    const QCommandLineOption script;
    const QCommandLineOption noStartupScripts;
    const QCommandLineOption noPlugins;
    const QCommandLineOption pluginPath;
    const QCommandLineOption studioConfig;
    const QCommandLineOption openSession;
    const QCommandLineOption installPackages;
#if USDCC_FEATURE_PACKS
    const QCommandLineOption installPacks;
    const QCommandLineOption removePacks;
#endif
#if USDCC_FEATURE_EDITOR_LINK
    const QCommandLineOption noEditorLink;
#endif
#if USDCC_FEATURE_MCP
    const QCommandLineOption mcp;
#endif

    bool isSet(const QCommandLineOption& option) const { return parser.isSet(option); }
    QString value(const QCommandLineOption& option) const { return parser.value(option); }
    QStringList values(const QCommandLineOption& option) const { return parser.values(option); }
    QStringList positionalArguments() const { return parser.positionalArguments(); }

    // --install-packs and --remove-packs: the names, the commas between them split.
    QStringList names(const QCommandLineOption& option) const;

#if USDCC_FEATURE_MCP
    // --mcp's value, "read" for --mcp alone; null without it (docs/in-progress/MCP.md §7).
    QString mcpAccess() const { return isSet(mcp) ? value(mcp) : QString(); }
#endif

    // What the app was started with that still applies when it starts again (a restart).
    QStringList restartArguments() const;

private:
    // The app's, as `parser` can read them.
    QStringList m_arguments;
    bool m_endsWithMessage = false;
};

}  // namespace usdcc::app
