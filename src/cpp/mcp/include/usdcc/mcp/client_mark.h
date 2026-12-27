#pragma once

#include "usdcc/mcp/mcp_server.h"

#include <QToolButton>

class QTimer;

namespace usdcc::mcp {

// The status bar's sign that an AI client is at work here (docs/in-progress/MCP.md §7): "AI: Claude
// Code", there while a client has called within the last minute, with what it did last in the
// tooltip. The server lives as long as the event loop this is in.
class ClientMark : public QToolButton {
public:
    explicit ClientMark(McpServer& server, QWidget* parent = nullptr);

    // How long after a call it stays: a minute.
    void setLinger(int milliseconds);

private:
    void update();

    McpServer& m_server;
    QTimer* m_timer = nullptr;
    int m_lingerMs = 60'000;
    core::Signal<>::Connection m_called;
};

}  // namespace usdcc::mcp
