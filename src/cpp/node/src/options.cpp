// usdcc_node's options (docs/in-progress/RENDER_NODE.md §4), every command's, in one parser.

#include "usdcc/node/node.h"

namespace usdcc::node {

QtStart qtStart(const QStringList& arguments) {
    QCommandLineParser parser;
    Options::add(parser);
    // Wrong arguments are reported by main(), which needs no window for it.
    if (!parser.parse(arguments)) return QtStart::Core;
    if (parser.isSet(QStringLiteral("help")) || parser.isSet(QStringLiteral("version"))) return QtStart::Core;
    const QString command = parser.positionalArguments().value(0);
    if (command == u"validate" || command == u"diff") return QtStart::Widgets;
    if (command != u"render" && command != u"renderers" && command != u"serve" && command != u"queue") return QtStart::Core;
    return parser.isSet(QStringLiteral("no-gpu")) ? QtStart::Widgets : QtStart::OpenGl;
}

QByteArray platformForWidgets() {
#ifdef Q_OS_WIN
    return QByteArrayLiteral("windows");
#else
    return QByteArrayLiteral("offscreen");
#endif
}

QByteArray platformWithoutDisplay(const QByteArray& qtQpaPlatform, const QByteArray& display, const QByteArray& waylandDisplay) {
    if (!qtQpaPlatform.isEmpty() || !display.isEmpty() || !waylandDisplay.isEmpty()) return {};
    return QByteArrayLiteral("offscreen");
}

void Options::add(QCommandLineParser& parser) {
    parser.setApplicationDescription(QStringLiteral(
        "usdcc_node renders usdcc's stages on a machine with nobody at it (docs/in-progress/RENDER_NODE.md).\n\n"
        "Commands:\n"
        "  render <stage>   render a stage's frames, then exit (0 done, 1 failed, 2 bad arguments, 130 cancelled)\n"
        "  renderers        list the renderers, and why one can't render here\n"
        "  validate <stage> check a stage with a validation profile (0 nothing found, 1 findings, 2 couldn't run)\n"
        "  diff <a> <b>     what is different between two stages (0 the same, 1 different, 2 couldn't run)\n"
        "  serve            render for peers in render queue rooms, until stopped\n"
        "  queue            a render queue server: takes artists' jobs and hands them to nodes, until stopped"));
    parser.addHelpOption();
    // Not addVersionOption(): it prints only the version, and this says what the build has too.
    parser.addOption({QStringLiteral("version"), QStringLiteral("Print the version and the features this build has, then exit.")});
    parser.addPositionalArgument(QStringLiteral("command"), QStringLiteral("render, renderers, validate, diff, serve or queue"));
    parser.addPositionalArgument(QStringLiteral("stage"), QStringLiteral("render, validate: the USD file; diff: the two"), QStringLiteral("[stage]"));
    // Every command.
    parser.addOption({QStringLiteral("profile"), QStringLiteral("The profile: its settings, logs and key (default usdcc-node)."),
                      QStringLiteral("name")});
    parser.addOption({QStringLiteral("no-plugins"), QStringLiteral("Don't load any plugins.")});
    parser.addOption({QStringLiteral("plugin-path"), QStringLiteral("Also look for plugins in the folders inside <folder>. Repeatable."),
                      QStringLiteral("folder")});
    parser.addOption({QStringLiteral("studio-config"),
                      QStringLiteral("Also use the studio config at <file>, a path or an https:// URL. Repeatable."),
                      QStringLiteral("file")});
    parser.addOption({QStringLiteral("no-gpu"),
                      QStringLiteral("No OpenGL and no display, and Storm isn't offered. For a machine with no GPU.")});
    parser.addOption({QStringLiteral("json"), QStringLiteral("render, renderers, validate, diff: JSON lines on stdout.")});
    parser.addOption({QStringLiteral("asset-env"),
                      QStringLiteral("render, validate, diff: the asset environment (default: USDCC_ASSET_ENV, or the configuration's)."),
                      QStringLiteral("name")});
    // render.
    parser.addOption({QStringLiteral("settings"), QStringLiteral("render: the RenderSettings prim (default: the stage's)."),
                      QStringLiteral("path")});
    parser.addOption({QStringLiteral("pass"), QStringLiteral("render: the RenderPass prim (default: none, the full scene)."),
                      QStringLiteral("path")});
    parser.addOption({QStringLiteral("all-passes"),
                      QStringLiteral("render: each of the stage's RenderPass prims, one after the other.")});
    parser.addOption({QStringLiteral("frames"), QStringLiteral("render: 12, 1-24 or 1-24x2 (default: the settings' range)."),
                      QStringLiteral("range")});
    parser.addOption({QStringLiteral("renderer"), QStringLiteral("render: a renderer id (usdcc_node renderers)."),
                      QStringLiteral("id")});
    parser.addOption({QStringLiteral("camera"), QStringLiteral("render: the camera prim."), QStringLiteral("path")});
    parser.addOption({QStringLiteral("resolution"), QStringLiteral("render: 1920x1080."), QStringLiteral("WxH")});
    parser.addOption({QStringLiteral("output"),
                      QStringLiteral("render: the files' pattern, relative to the working folder (renders/<stage>.####.exr)."),
                      QStringLiteral("pattern")});
    parser.addOption({QStringLiteral("format"), QStringLiteral("render: exr or png."), QStringLiteral("format")});
    parser.addOption({QStringLiteral("tiles"), QStringLiteral("render: 2x2."), QStringLiteral("XxY")});
    parser.addOption({QStringLiteral("time-limit"), QStringLiteral("render: seconds per task; 0 until done."),
                      QStringLiteral("seconds")});
    parser.addOption({QStringLiteral("set"),
                      QStringLiteral("render: a renderer's setting, as on the RenderSettings prim (embree:convergedSamplesPerPixel=64). "
                                     "Repeatable."),
                      QStringLiteral("attribute=value")});
    // validate. (--profile is the program's own.)
    parser.addOption({QStringLiteral("validation-profile"), QStringLiteral("validate: a profile's name or file (default General)."),
                      QStringLiteral("profile")});
    parser.addOption({QStringLiteral("rules"), QStringLiteral("validate: also look for rules and profiles in <folder>. Repeatable."),
                      QStringLiteral("folder")});
    parser.addOption({QStringLiteral("fail-on"), QStringLiteral("validate: exit 1 for error (default), warning or info, or never."),
                      QStringLiteral("severity")});
    // diff.
    parser.addOption({QStringLiteral("brief"), QStringLiteral("diff: only say whether the stages differ.")});
    parser.addOption({QStringLiteral("layers"), QStringLiteral("diff: compare the root layers' specs, not the composed stages.")});
    parser.addOption({QStringLiteral("tolerance"),
                      QStringLiteral("diff: floating-point values closer than this are equal (default 0: exactly)."),
                      QStringLiteral("t")});
    parser.addOption({QStringLiteral("instances"), QStringLiteral("diff: also compare what's inside instances.")});
    parser.addOption({QStringLiteral("no-payloads"), QStringLiteral("diff: open both stages with no payloads loaded.")});
    // serve.
    parser.addOption({QStringLiteral("join"), QStringLiteral("serve: a room's invite link, joined at start and after a lost "
                                                             "connection. Repeatable."),
                      QStringLiteral("link")});
    parser.addOption({QStringLiteral("public"), QStringLiteral("serve: join every public render queue room found here.")});
    parser.addOption({QStringLiteral("trust"), QStringLiteral("serve: a fingerprint (or its first eight, abcd-efgh) to render "
                                                              "for. Repeatable."),
                      QStringLiteral("fingerprint")});
    parser.addOption({QStringLiteral("trust-file"), QStringLiteral("serve: a file of fingerprints, one a line; read again when it "
                                                                   "changes."),
                      QStringLiteral("file")});
    parser.addOption({QStringLiteral("key-file"), QStringLiteral("serve: the node's key pair, made there if it isn't."),
                      QStringLiteral("file")});
    parser.addOption({QStringLiteral("name"), QStringLiteral("serve: the name peers see (default: this machine's)."),
                      QStringLiteral("name")});
    parser.addOption({QStringLiteral("renderers"), QStringLiteral("serve: only these renderers, by id, comma separated."),
                      QStringLiteral("ids")});
    parser.addOption({QStringLiteral("inbox"), QStringLiteral("serve: where the scenes peers send are kept."),
                      QStringLiteral("folder")});
    // queue.
    parser.addOption({QStringLiteral("host-room"), QStringLiteral("queue: host a render queue room of this name."),
                      QStringLiteral("name")});
    parser.addOption({QStringLiteral("port"), QStringLiteral("queue: the hosted room's port (default: any free one)."),
                      QStringLiteral("port")});
    parser.addOption({QStringLiteral("local"), QStringLiteral("queue: the hosted room on this machine only (127.0.0.1).")});
    parser.addOption({QStringLiteral("relay"),
                      QStringLiteral("queue: host the room through this relay (wss://relay.example), for nodes and artists on "
                                     "other networks."),
                      QStringLiteral("url")});
    parser.addOption({QStringLiteral("relay-token-file"), QStringLiteral("queue: a file holding the token the relay asks of a host."),
                      QStringLiteral("file")});
    parser.addOption({QStringLiteral("accept"), QStringLiteral("queue: an artist's fingerprint (or abcd-efgh) to take jobs from. "
                                                               "Repeatable."),
                      QStringLiteral("fingerprint")});
    parser.addOption({QStringLiteral("accept-file"), QStringLiteral("queue: a file of artists' fingerprints, one a line."),
                      QStringLiteral("file")});
    parser.addOption({QStringLiteral("admin"), QStringLiteral("queue: a fingerprint that may cancel, retry and remove anyone's "
                                                              "jobs. Repeatable."),
                      QStringLiteral("fingerprint")});
    parser.addOption({QStringLiteral("state"), QStringLiteral("queue: where jobs, scenes and finished tiles are kept, to go on "
                                                              "after a restart."),
                      QStringLiteral("folder")});
    parser.addOption({QStringLiteral("output-root"), QStringLiteral("queue: where the frames are written (a shared path); "
                                                                    "without it the artists fetch them."),
                      QStringLiteral("folder")});
    parser.addOption({QStringLiteral("render"), QStringLiteral("queue: render on this machine too.")});
    parser.addOption({QStringLiteral("web"), QStringLiteral("queue: serve the queue's web page on this port."),
                      QStringLiteral("port")});
    parser.addOption({QStringLiteral("web-token-file"), QStringLiteral("queue: the web page's token for Cancel, Retry and "
                                                                       "Remove, made there if it isn't."),
                      QStringLiteral("file")});
}

}  // namespace usdcc::node
