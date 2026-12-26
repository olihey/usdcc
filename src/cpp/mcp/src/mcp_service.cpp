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
    return text == QLatin1String("read") ? CommandLineAccess::Read : CommandLineAccess::Unknown;
}

void McpService::defineSettings() {
    Settings& settings = Settings::instance();
    settings.define({.key = kEnabledKey,
                     .category = kCategory,
                     .group = kGroup,
                     .label = "Let AI clients connect",
                     .description = "AI clients on this machine, such as Claude Code, can look at usdcc through the Model Context "
                                    "Protocol: the open stages, the log, and pictures of the window and its viewports. They can't "
                                    "change anything. Any program running on this machine can connect, other users' too.",
                     .type = SettingType::Bool,
                     .defaultValue = false});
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

McpService::McpService(scripting::PythonRuntime& python) : m_server(python) {}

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
                                QString text = QObject::tr("Listening at %1").arg(m_server.url());
                                if (m_forced) text += QObject::tr(", for this run (--mcp)");
                                if (m_server.port() != portSetting()) text += QObject::tr(". Port %1 is taken").arg(portSetting());
                                return {text.toStdString(), Kind::Good, {}};
                            });
}

void McpService::start(bool forced) {
    if (m_started) return;
    m_started = true;
    m_forced = forced;
    if (forced && !enabledSetting() && Settings::instance().isLocked(kEnabledKey)) {
        m_forced = false;
        USDCC_LOG_WARNING("usdcc.mcp", "--mcp does nothing: {} has turned AI clients off", Settings::instance().lockedBy(kEnabledKey));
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
        m_forced = false;
        apply();
    } else if (key == kPortKey) {
        m_server.close();
        apply();
    }
}

void McpService::apply() {
    m_problem.clear();
    const bool wanted = m_forced || enabledSetting();
    if (!wanted && m_server.isListening()) {
        m_server.close();
        USDCC_LOG_INFO("usdcc.mcp", "AI clients can't connect any more");
    } else if (wanted && !m_server.isListening()) {
        QString error;
        if (m_server.listen(quint16(portSetting()), &error)) {
            USDCC_LOG_INFO("usdcc.mcp", "AI clients can connect at {}, to read", m_server.url().toStdString());
        } else {
            m_problem = QObject::tr("AI clients can't connect: %1").arg(error);
            USDCC_LOG_WARNING("usdcc.mcp", "{}", m_problem.toStdString());
        }
    }
    Settings::instance().statusChanged(kClientSetupKey);
}

}  // namespace usdcc::mcp
