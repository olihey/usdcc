#pragma once

// usdcc_node (docs/in-progress/RENDER_NODE.md): usdcc on a machine with nobody at it. The commands,
// each run once main() has done what usdcc does to start (startup.h).

#include <QByteArray>
#include <QCommandLineParser>
#include <QString>
#include <QStringList>

#include <functional>
#include <string>

namespace usdcc::scripting {
class PluginManager;
class PythonRuntime;
}  // namespace usdcc::scripting

namespace usdcc::node {

// Exit codes (docs/in-progress/RENDER_NODE.md §4.1).
inline constexpr int kExitDone = 0;
inline constexpr int kExitFailed = 1;
inline constexpr int kExitUsage = 2;
inline constexpr int kExitCancelled = 130;

// One line to stdout, flushed: progress a farm manager reads. The log goes to stderr.
void printLine(const QString& line);
// To stderr, as the reason an exit code gives.
void printError(const QString& line);

// Whether Ctrl+C (or the console closing) has asked the node to stop; `onStop` runs on the
// main thread when it does, once.
void installStopHandler(std::function<void()> onStop);

// usdcc_node render <stage> [...]: one render, then exit (§4.1).
int runRender(const QCommandLineParser& parser);
// usdcc_node renderers [--json]: what this machine can render with, and why not (§4.1).
int runRenderers(const QCommandLineParser& parser);
// usdcc_node serve [...]: a render node for peers' rooms, until stopped (§4.2).
int runServe(const QCommandLineParser& parser);
// usdcc_node queue [...]: a render queue server, until stopped (§4.4, §4.5).
int runQueue(const QCommandLineParser& parser);
// Checks a stage with a validation profile (docs/done/VALIDATION.md §9).
int runValidate(const QCommandLineParser& parser, const usdcc::scripting::PluginManager& plugins,
                usdcc::scripting::PythonRuntime& python);
// usdcc_node diff <a> <b> [...]: what is different between two stages
// (docs/in-progress/STAGE_DIFF.md §5).
int runDiff(const QCommandLineParser& parser);

// The options of every command, added to `parser` (main.cpp), so each command reads its own.
struct Options {
    static void add(QCommandLineParser& parser);
};

// The Qt application a start has.
enum class QtStart {
    Core,     // a QCoreApplication: no plugin is loaded, so nothing makes a widget
    Widgets,  // a QApplication that needs no window system (platformForWidgets())
    OpenGl,   // a QApplication on the machine's window system, for Storm's OpenGL
};

// What these arguments (the program's name first) want: OpenGl for a command that renders
// (render, renderers, serve, queue), and Widgets for one with --no-gpu, for validate and for
// diff, as a plugin may make a widget. --help, --version and arguments that are wrong want Core,
// so they answer on a machine where nothing more can start. Read before there's any
// QCoreApplication.
QtStart qtStart(const QStringList& arguments);

// Qt's platform for QtStart::Widgets, whatever QT_QPA_PLATFORM names: one that starts without a
// display. That's "windows" on Windows, where a package has no other, and "offscreen" elsewhere.
QByteArray platformForWidgets();

// Qt's platform for QtStart::OpenGl on Linux, from QT_QPA_PLATFORM, DISPLAY and
// WAYLAND_DISPLAY: "offscreen" when none is named and there's no display, where Qt's own
// choice (xcb) would abort the program; empty to leave the choice to Qt.
QByteArray platformWithoutDisplay(const QByteArray& qtQpaPlatform, const QByteArray& display, const QByteArray& waylandDisplay);

}  // namespace usdcc::node
