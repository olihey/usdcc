#pragma once

// usdcc's command line (docs/SCRIPTING.md §6, docs/PLUGINS.md §2):
// usdcc [--script file.py]... [--no-startup-scripts] [--no-plugins] [--open-session name]
// [--plugin-path folder]... [stage]

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QStringList>

class QCoreApplication;

namespace usdcc::app {

class CommandLine {
public:
    // Reads the arguments. Shows a message box and exits for --help and unknown options.
    // Qt's own options (-platform, ...) are already gone from the arguments here.
    explicit CommandLine(QCoreApplication& app);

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

    bool isSet(const QCommandLineOption& option) const { return parser.isSet(option); }
    QString value(const QCommandLineOption& option) const { return parser.value(option); }
    QStringList values(const QCommandLineOption& option) const { return parser.values(option); }
    QStringList positionalArguments() const { return parser.positionalArguments(); }

    // --install-packs and --remove-packs: the names, the commas between them split.
    QStringList names(const QCommandLineOption& option) const;

    // What the app was started with that still applies when it starts again (a restart).
    QStringList restartArguments() const;
};

}  // namespace usdcc::app
