#include "usdcc/mcp/client_mark.h"

#include <QTimer>

#include <algorithm>

namespace usdcc::mcp {

ClientMark::ClientMark(McpServer& server, QWidget* parent) : QToolButton(parent), m_server(server), m_timer(new QTimer(this)) {
    setAutoRaise(true);
    hide();
    connect(m_timer, &QTimer::timeout, this, [this]() { update(); });
    m_called = server.called.connect([this]() { update(); });
}

void ClientMark::setLinger(int milliseconds) {
    m_lingerMs = milliseconds;
    update();
}

void ClientMark::update() {
    const McpServer::LastCall& last = m_server.lastCall();
    const bool shown = last.since.isValid() && last.since.elapsed() < m_lingerMs;
    setVisible(shown);
    if (!shown) {
        m_timer->stop();
        return;
    }
    const QString client = last.client.isEmpty() ? QObject::tr("a client") : last.client;
    setText(QObject::tr("AI: %1").arg(client));
    setToolTip((m_server.access() == Access::Full ? QObject::tr("%1 can change what is open here, and run Python. Last: %2")
                                                  : QObject::tr("%1 can look at what is open here. Last: %2"))
                   .arg(client, last.what));
    // Again when the minute is over.
    m_timer->start(std::max(1, int(m_lingerMs - last.since.elapsed())));
}

}  // namespace usdcc::mcp
