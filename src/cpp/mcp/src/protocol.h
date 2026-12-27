#pragma once

// What the MCP server says to a request (docs/in-progress/MCP.md §2), apart from running a tool:
// the checks, JSON-RPC, and both forms of the protocol. The one of 2026-07-28 names its version in
// every request; the older one opens with `initialize`, and is served without a session, so each
// of its requests stands alone too. No thread and no state of its own.

#include "http_server.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

#include <optional>

namespace usdcc::mcp::protocol {

inline constexpr auto kModernVersion = "2026-07-28";
inline constexpr auto kPath = "/mcp";

// JSON-RPC's codes, and MCP's own.
enum ErrorCode {
    ParseError = -32700,
    InvalidRequest = -32600,
    MethodNotFound = -32601,
    InvalidParams = -32602,
    HeaderMismatch = -32020,
    UnsupportedVersion = -32022,
};

// A tools/call that passed every check: run the tool, then answer with resultOf().
struct Call {
    QJsonValue id;
    bool modern = true;
    QString tool;
    QJsonObject arguments;
};

// What a client may use.
struct Offer {
    QJsonArray tools;       // as tools/list gives them
    QStringList withheld;   // tools there are, but not for clients that only read
    bool full = false;      // Full access: the ones that edit are among `tools`
};

struct Answer {
    HttpReply reply;           // to send now, unless there is a call
    std::optional<Call> call;
    QString client;            // who asks, for the log: "Claude Code"; may be empty
    bool opening = false;      // a client that connects: server/discover or initialize
};

// Whether a request with this Origin comes from no web page, or one of this machine's own.
bool originAllowed(const QByteArray& origin);
// Whether a Host header names this machine by a loopback name or address. A page whose own
// domain was pointed at 127.0.0.1 has another one here.
bool hostAllowed(const QByteArray& host);

Answer answer(const HttpRequest& request, const Offer& offer);
// What a client that asks for a withheld tool is told.
QString withheldText(const QString& tool);

// A call's result, {"content": [...], "isError": ...}, as its reply.
HttpReply resultOf(const Call& call, const QJsonObject& result);
// The result of a call that couldn't run, for the model to read.
QJsonObject failure(const QString& message);

}  // namespace usdcc::mcp::protocol
