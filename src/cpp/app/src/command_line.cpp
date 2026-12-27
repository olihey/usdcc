#include "command_line.h"

#include <QCoreApplication>
#include <QObject>

#include <algorithm>
#include <cstdlib>

namespace usdcc::app {

CommandLine::CommandLine(const QCoreApplication& app)
    : script(QStringLiteral("script"), QObject::tr("Run <file> once the window is up, after the startup scripts. Repeatable."),
             QObject::tr("file")),
      noStartupScripts(QStringLiteral("no-startup-scripts"), QObject::tr("Don't run the scripts in the startup folder.")),
      noPlugins(QStringLiteral("no-plugins"), QObject::tr("Don't load any plugins, to start clean when one breaks the app.")),
      pluginPath(QStringLiteral("plugin-path"), QObject::tr("Also look for plugins in the folders inside <folder>. Repeatable."),
                 QObject::tr("folder")),
      studioConfig(QStringLiteral("studio-config"),
                   QObject::tr("Also use the studio config at <file>, a path or an https:// URL (docs/done/STUDIO_CONFIG.md). Repeatable."),
                   QObject::tr("file")),
      openSession(QStringLiteral("open-session"),
                  QObject::tr("Start with a session: its name, or a session file's path (docs/done/SESSIONS.md)."), QObject::tr("name")),
      installPackages(
          QStringLiteral("install-plugin-packages"),
          QObject::tr("Install the Python packages the plugins ask for, and exit. Exit code: 0 done, 2 some left out, 1 failed."))
#if USDCC_FEATURE_PACKS
      ,
      // For farm machines too (docs/in-progress/USD_PLUGINS.md §10): a render node loads the packs
      // the app installed.
      installPacks(QStringLiteral("install-packs"),
                   QObject::tr("Install optional packs for this version of usdcc, and exit: their names, separated by commas, or "
                               "\"chosen\" for those chosen in View > Side Panels > Plugins. Exit code: 0 done, 2 some aren't offered, 1 failed."),
                   QObject::tr("names")),
      removePacks(QStringLiteral("remove-packs"), QObject::tr("Remove optional packs, and exit: their names, separated by commas."),
                  QObject::tr("names"))
#endif
#if USDCC_FEATURE_EDITOR_LINK
      ,
      noEditorLink(QStringLiteral("no-editor-link"), QObject::tr("Don't let editors connect this time (docs/done/VSCODE.md)."))
#endif
#if USDCC_FEATURE_MCP
      ,
      mcp(QStringLiteral("mcp"),
          QObject::tr("Let AI clients on this machine connect this time (docs/in-progress/MCP.md): \"read\" to look, \"full\" to edit and run Python too. "
                      "--mcp alone is --mcp=read."),
          QObject::tr("access"))
#endif
{
    parser.setApplicationDescription(QObject::tr("usdcc, a USD editor"));
    parser.addHelpOption();
    parser.addOption(script);
    parser.addOption(noStartupScripts);
    parser.addOption(noPlugins);
    parser.addOption(pluginPath);
    parser.addOption(studioConfig);
    parser.addOption(openSession);
    parser.addOption(installPackages);
#if USDCC_FEATURE_PACKS
    parser.addOption(installPacks);
    parser.addOption(removePacks);
#endif
#if USDCC_FEATURE_EDITOR_LINK
    parser.addOption(noEditorLink);
#endif
#if USDCC_FEATURE_MCP
    parser.addOption(mcp);
#endif
    parser.addPositionalArgument(QStringLiteral("stage"), QObject::tr("A USD file to open."), QStringLiteral("[stage]"));
    m_arguments = app.arguments();
#if USDCC_FEATURE_MCP
    // An option takes a value or none, and this one may go without: the parser would take the
    // stage after it for the value.
    std::replace(m_arguments.begin(), m_arguments.end(), QStringLiteral("--mcp"), QStringLiteral("--mcp=read"));
#endif
    // "help-all" is the second option addHelpOption() adds.
    m_endsWithMessage = !parser.parse(m_arguments) || parser.isSet(QStringLiteral("help")) ||
                        parser.isSet(QStringLiteral("help-all"));
}

void CommandLine::showMessageAndExit() {
    parser.process(m_arguments);
    // Not reached with endsWithMessage(): process() has exited.
    std::exit(EXIT_FAILURE);
}

QStringList CommandLine::names(const QCommandLineOption& option) const {
    QStringList list;
    for (const QString& value : parser.values(option)) {
        for (const QString& name : value.split(QLatin1Char(','), Qt::SkipEmptyParts)) list << name.trimmed();
    }
    return list;
}

QStringList CommandLine::restartArguments() const {
    QStringList arguments;
    for (const QString& folder : values(pluginPath)) arguments << QStringLiteral("--plugin-path") << folder;
    if (isSet(noStartupScripts)) arguments << QStringLiteral("--no-startup-scripts");
#if USDCC_FEATURE_EDITOR_LINK
    if (isSet(noEditorLink)) arguments << QStringLiteral("--no-editor-link");
#endif
#if USDCC_FEATURE_MCP
    if (isSet(mcp)) arguments << QStringLiteral("--mcp=%1").arg(value(mcp));
#endif
    return arguments;
}

}  // namespace usdcc::app
