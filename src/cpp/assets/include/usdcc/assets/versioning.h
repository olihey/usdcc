#pragma once

// Revisions of a protocol's files, which usdcc builds its revision UI from
// (docs/done/ASSET_PATH_ACTIONS.md §4). Optional, beside the transport: a protocol without one has
// no revision UI, and its commands still work.

#include "usdcc/assets/context.h"
#include "usdcc/assets/result.h"
#include "usdcc/assets/transport.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::assets {

// A path split into the file and the revision it's pinned to.
struct Pin {
    std::string base;  // the path without the pin: Props/Crate/Crate.usd
    std::string pin;   // "12", "approved", or empty for the newest
};

struct Revision {
    std::string id;                   // what goes into a pin: "12"
    std::vector<std::string> labels;  // the labels on it: "approved"
    double time = 0;                  // seconds since the epoch; 0 when the server doesn't say
    std::string by, note;
};

// One of the labels a server has for revisions (docs/done/REVISION_LABELS.md §3.1). Only those of
// its list are put on a revision.
struct LabelKind {
    std::string name;         // "approved"
    std::string description;  // what it means, for a tooltip
    bool unique = false;      // on one revision of a file at a time: put on another, it moves
    std::string needs;        // the right to put it on and take it off: "write", "labels", "admin"
    std::string color;        // "green", "amber", "red", "blue" or "grey"; empty for none
    bool retired = false;     // read where it is, and taken off, but not put on any more
};

class Versioning {
public:
    virtual ~Versioning();
    // Text only, on any thread, no network: what a menu and the asset field call.
    virtual Pin parse(const std::string& assetPath) const = 0;
    // `assetPath` pinned to `pin`, or to the newest for an empty one, written as it was:
    // relative stays relative.
    virtual std::string withPin(const std::string& assetPath, const std::string& pin) const = 0;
    // From the server, on a worker, newest first. `path` is the file on `endpoint`, as
    // Transport::stat() gets it, with its pin.
    virtual Result<std::vector<Revision>> revisions(const Endpoint& endpoint, const std::string& path, Cancel& cancel) = 0;
    // The labels `endpoint` has for its revisions, in the order they're shown. From the server,
    // on a worker. NotSupported unless overridden: a protocol whose labels are any name.
    virtual Result<std::vector<LabelKind>> labels(const Endpoint& endpoint, Cancel& cancel);
};

// Null takes the scheme's away.
void registerVersioning(const std::string& scheme, std::shared_ptr<Versioning> versioning);
std::shared_ptr<Versioning> versioningFor(const std::string& scheme);
// The versioning of the scheme `assetPath` is written with. Nothing for a relative path: it
// follows its layer, and has no pin of its own (§4.1).
std::shared_ptr<Versioning> versioningOf(const std::string& assetPath);

using Revisions = Result<std::vector<Revision>>;

// The revisions of the file `uri` names, newest first, as its server last said, for a menu:
// nothing while nobody knows yet, and then they're asked on another thread and the answer
// listener (no_wait.h) told when they come. Kept as the rights are (server_calls.h), by the
// server and the file whatever its pin. `origin` names the server that answered for `uri`, as
// rightsEndpoint() takes it. A scheme without versioning is NotSupported. A scheme usdcc has no
// server for (a resolver of its own) is asked with the whole URI as the path and an endpoint
// that has only the scheme.
std::optional<Revisions> knownRevisions(const std::string& uri, const Context& context, const std::string& origin);
// The same, asked of the server and waited for, for a script.
Revisions askRevisions(const std::string& uri, const Context& context, const std::string& origin, Cancel& cancel);
// Every list gone (forgetLookups() calls it), or those of `uri`'s file.
void forgetRevisions();
void forgetRevisionsOf(const std::string& uri, const Context& context);

using LabelKinds = Result<std::vector<LabelKind>>;

// The labels of the server `uri` is on, as it last said, for a menu: found, kept and asked as
// knownRevisions() does, by the server alone. NotSupported for a protocol without a list.
std::optional<LabelKinds> knownLabels(const std::string& uri, const Context& context, const std::string& origin);
// The same, asked of the server and waited for, for a script.
LabelKinds askLabels(const std::string& uri, const Context& context, const std::string& origin, Cancel& cancel);
// Every list gone (forgetLookups() calls it): after one was changed.
void forgetLabels();

// Pins written after the file's name, as the asset server's are (docs/done/FILE_REVISIONS.md §1):
// `chars/hero.usda@12` is `chars/hero.usda` pinned to 12, `chars/hero.usda@approved` to the
// label. Only a name with an extension takes one, so `me@studio.txt` and `v@2` are plain
// names, and a folder's `@` is part of its name. Text only, for a Versioning to use.
Pin parseFilePin(const std::string& assetPath);
// `assetPath` pinned to `pin`, or to the newest for an empty one. A name without an extension
// can't be pinned, and comes back as it is.
std::string withFilePin(const std::string& assetPath, const std::string& pin);

// The revision `pin` names in `revisions` (newest first): the one with that id, or the newest
// with that label, the newest for an empty pin, else null.
const Revision* revisionFor(const std::vector<Revision>& revisions, const std::string& pin);

}  // namespace usdcc::assets
