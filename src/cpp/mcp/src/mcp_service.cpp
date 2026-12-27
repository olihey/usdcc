#include "usdcc/mcp/mcp_service.h"

#include "usdcc/core/log.h"
#include "usdcc/core/settings.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QObject>

#include <functional>
#include <utility>

namespace usdcc::mcp {

namespace {
using core::SettingDefinition;
using core::Settings;
using core::SettingType;
constexpr auto kCategory = "AI";
constexpr auto kGroup = "MCP server";

int portSetting() { return Settings::instance().get<int>(kPortKey, kDefaultPort); }
bool enabledSetting() { return Settings::instance().get<bool>(kEnabledKey, false); }
Access accessSetting() { return Settings::instance().get<std::string>(kAccessKey, kReadOnly) == kFull ? Access::Full : Access::Read; }
const char* mayDo(Access access) { return access == Access::Full ? "to read, edit and run Python" : "to read"; }

// The action has to be there with no service behind it too: before the app is up, and after.
void defineClientSetupAction(std::function<void()> action, std::function<SettingDefinition::Status()> status) {
    Settings::instance().define({.key = kClientSetupKey,
                                 .category = kCategory,
                                 .group = kGroup,
                                 .label = "Client setup",
                                 .description = "Copies the line that connects Claude Code: run it in a terminal, once. Another client "
                                                "needs the address in it, with the transport \"http\".",
                                 .type = SettingType::Action,
                                 .defaultValue = std::string("Copy Client Setup"),
                                 .action = std::move(action),
                                 .status = std::move(status)});
}
}  // namespace

CommandLineAccess accessFromText(const QString& text) {
    if (text.isNull()) return CommandLineAccess::None;
    if (text == QLatin1String("read")) return CommandLineAccess::Read;
    return text == QLatin1String("full") ? CommandLineAccess::Full : CommandLineAccess::Unknown;
}

void McpService::defineSettings() {
    Settings& settings = Settings::instance();
    settings.define({.key = kEnabledKey,
                     .category = kCategory,
                     .group = kGroup,
                     .label = "Let AI clients connect",
                     .description = "AI clients on this machine, such as Claude Code, can look at usdcc through the Model Context "
                                    "Protocol: the open stages, the log, and pictures of the window and its viewports. Any program "
                                    "running on this machine can connect, other users' too.",
                     .type = SettingType::Bool,
                     .defaultValue = false});
    settings.define({.key = kAccessKey,
                     .category = kCategory,
                     .group = kGroup,
                     .label = "Access",
                     .description = "Read only: clients can look, and change nothing. Full: they can also edit the open stages, each "
                                    "call one undo step, and run Python with all your rights: your files, the network, other programs. "
                                    "There is no password, so with Full every program on this machine can do that, other users' too. "
                                    "Only for a machine you alone use.",
                     .type = SettingType::Choice,
                     .defaultValue = std::string(kReadOnly),
                     .choices = {kReadOnly, kFull}});
    settings.define({.key = kPortKey,
                     .category = kCategory,
                     .group = kGroup,
                     .label = "Port",
                     .description = "Where clients find it, on this machine only. The next free one is used when this one is taken.",
                     .type = SettingType::Int,
                     .defaultValue = kDefaultPort,
                     .minimum = 1024,
                     .maximum = 65535});
    defineClientSetupAction([]() {}, {});
}

McpService::McpService(scripting::PythonRuntime& python, scripting::ScriptRunner& runner) : m_server(python, runner) {}

McpService::~McpService() { stop(); }

QString McpService::clientSetup() const {
    const QString url = m_server.isListening() ? m_server.url() : QStringLiteral("http://127.0.0.1:%1/mcp").arg(portSetting());
    return QStringLiteral("claude mcp add --transport http usdcc %1").arg(url);
}

void McpService::defineClientSetup() {
    defineClientSetupAction([this]() { QGuiApplication::clipboard()->setText(clientSetup()); },
                            [this]() -> SettingDefinition::Status {
                                using Kind = SettingDefinition::Status::Kind;
                                if (!m_problem.isEmpty()) return {m_problem.toStdString(), Kind::Problem, {}};
                                if (!m_server.isListening()) return {QObject::tr("Off: no client can connect").toStdString(), Kind::Note, {}};
                                QString text = (m_server.access() == Access::Full ? QObject::tr("Listening at %1, Full access")
                                                                                  : QObject::tr("Listening at %1, Read only"))
                                                   .arg(m_server.url());
                                if (m_forced != CommandLineAccess::None) text += QObject::tr(", for this run (--mcp)");
                                if (m_server.port() != portSetting()) text += QObject::tr(". Port %1 is taken").arg(portSetting());
                                return {text.toStdString(), Kind::Good, {}};
                            });
}

Access McpService::wantedAccess() const {
    if (m_forced == CommandLineAccess::None) return accessSetting();
    return m_forced == CommandLineAccess::Full ? Access::Full : Access::Read;
}

void McpService::start(CommandLineAccess forced) {
    if (m_started) return;
    m_started = true;
    m_forced = forced == CommandLineAccess::Unknown ? CommandLineAccess::None : forced;
    if (m_forced != CommandLineAccess::None && !enabledSetting() && Settings::instance().isLocked(kEnabledKey)) {
        m_forced = CommandLineAccess::None;
        USDCC_LOG_WARNING("usdcc.mcp", "--mcp does nothing: {} has turned AI clients off", Settings::instance().lockedBy(kEnabledKey));
    }
    if (m_forced == CommandLineAccess::Full && accessSetting() == Access::Read && Settings::instance().isLocked(kAccessKey)) {
        m_forced = CommandLineAccess::Read;
        USDCC_LOG_WARNING("usdcc.mcp", "--mcp=full is --mcp=read here: {} lets AI clients only read", Settings::instance().lockedBy(kAccessKey));
    }
    m_settingChanged = Settings::instance().changed.connect([this](const std::string& key) { changed(key); });
    defineClientSetup();
    apply();
}

void McpService::stop() {
    if (!m_started) return;
    m_started = false;
    m_settingChanged.disconnect();
    m_server.close();
    defineClientSetupAction([]() {}, {});
}

void McpService::changed(const std::string& key) {
    if (key == kEnabledKey) {
        // The user's own word, from here on.
        m_forced = CommandLineAccess::None;
        apply();
    } else if (key == kAccessKey) {
        // Likewise, but one that --mcp turned on stays on, with what the user chose.
        if (m_forced != CommandLineAccess::None) m_forced = accessSetting() == Access::Full ? CommandLineAccess::Full : CommandLineAccess::Read;
        apply();
    } else if (key == kPortKey) {
        m_server.close();
        apply();
    }
}

void McpService::apply() {
    m_problem.clear();
    const bool wanted = m_forced != CommandLineAccess::None || enabledSetting();
    if (const Access access = wantedAccess(); access != m_server.access()) {
        m_server.setAccess(access);
        if (wanted && m_server.isListening()) USDCC_LOG_INFO("usdcc.mcp", "AI clients can connect {} from now on", mayDo(access));
    }
    if (!wanted && m_server.isListening()) {
        m_server.close();
        USDCC_LOG_INFO("usdcc.mcp", "AI clients can't connect any more");
    } else if (wanted && !m_server.isListening()) {
        QString error;
        if (m_server.listen(quint16(portSetting()), &error)) {
            USDCC_LOG_INFO("usdcc.mcp", "AI clients can connect at {}, {}", m_server.url().toStdString(), mayDo(m_server.access()));
        } else {
            m_problem = QObject::tr("AI clients can't connect: %1").arg(error);
            USDCC_LOG_WARNING("usdcc.mcp", "{}", m_problem.toStdString());
        }
    }
    Settings::instance().statusChanged(kClientSetupKey);
}

}  // namespace usdcc::mcp
