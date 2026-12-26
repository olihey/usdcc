#pragma once

// Calling a server's own operations, what the user may do there, and forgetting what servers
// answered about some paths (docs/done/ASSET_PATH_ACTIONS.md §6, §7). What a resolver's commands
// use: the login stays in the protocol, and a menu never waits.

#include "usdcc/assets/context.h"
#include "usdcc/assets/result.h"
#include "usdcc/assets/transport.h"

#include <optional>
#include <set>
#include <string>
#include <vector>

namespace usdcc::assets {

// The operation `operation` of the server `uri` is on, `json` in and the answer's JSON out.
// The server is the endpoint of the stack that has the path, as findUri() finds it; for a
// path no endpoint has (what the operation makes), the stack's first. A server that didn't
// answer is Unreachable: the call isn't sent to the next. Waits: not on a UI thread.
Result<std::string> callUri(const std::string& uri, const Context& context, const std::string& operation,
                            const std::string& json, Cancel& cancel);

// The operations of `uri`'s protocol (Transport::operations()); no server asked.
std::vector<std::string> operationsOf(const std::string& uri);

// What the user may do on `endpoint`, as its server last said, for a menu: nothing while
// nobody knows yet, and then it's asked on another thread, and the answer listener
// (no_wait.h) told when it comes. A protocol whose servers don't say is NotSupported, and a
// server that didn't answer is Unreachable for half a minute before it's asked again. An
// answer is kept for ten minutes, or until forgetRights().
std::optional<Result<std::set<std::string>>> knownRights(const Endpoint& endpoint);
// The same, asked of the server and waited for, for a script.
Result<std::set<std::string>> askRights(const Endpoint& endpoint, Cancel& cancel);
// The endpoint whose rights count for `uri`: the one named `origin` (the server that answered
// it), else the first of its stack. False when `uri` names no server.
bool rightsEndpoint(const std::string& uri, const Context& context, const std::string& origin, Endpoint* endpoint);
// The same, with the file's path on that server (as Transport::stat() gets it) in `path`.
bool serverOf(const std::string& uri, const Context& context, const std::string& origin, Endpoint* endpoint,
              std::string* path);
// Every answer gone: after a login changed (forgetLookups() calls it).
void forgetRights();

// What servers answered about `uris`, and their folders, forgotten: the next resolve asks
// again, and the panels, told now, show the new answer when it comes. After a command
// changed them on the server (a label moved, a file approved). Their lists of revisions too.
void forgetUris(const std::vector<std::string>& uris, const Context& context);

}  // namespace usdcc::assets
