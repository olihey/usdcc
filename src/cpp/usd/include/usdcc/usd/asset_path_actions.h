#pragma once

// Commands on an asset path (docs/done/ASSET_PATH_ACTIONS.md §5): what a resolver's plugin adds to
// the menus of the places usdcc shows a path, such as "Approve This Revision". A registry of
// commands, the context one runs with, and the contexts of those places. No Qt: the menus are
// asset_path_menu.h's, and Python can use the same commands in a plain interpreter.
// Main thread only, as menus are.

#include "usdcc/assets/versioning.h"
#include "usdcc/usd/asset_path_sites.h"
#include "usdcc/usd/composition_arcs.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/timeCode.h>

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace usdcc::usd {

// Thrown by AssetPathContext::can() while the server hasn't said yet. A command's `applies` or
// `disabled` that asks is shown greyed, "Asking the server…", and the open menu updates when the
// answer comes (docs/done/ASSET_PATH_ACTIONS.md §6.2).
struct AskingServer : std::runtime_error {
    AskingServer() : std::runtime_error("Asking the server…") {}
};

// What a command runs with: one path, where it's shown, and where it's written.
struct AssetPathContext {
    // Where the path is shown (§5.4).
    enum class Place {
        AssetField,  // an asset attribute or input, in the Attribute or Material Editor
        Layer,       // a layer of the Layer Editor
        Dependency,  // a file of the Dependencies panel
        Arc,         // a reference or payload of the composition arcs
        Picker,      // an item of the Open dialog: no stage, nothing written
        Text         // a path in the USDA view's text: nothing written here
    };
    Place place = Place::Picker;

    // Whether the file is there, as the place last knew it: no server is asked for it.
    enum class State {
        Unknown,    // not looked up, or not found where it was looked for
        Found,
        Missing,
        Resolving   // a server hasn't answered yet
    };
    State state = State::Unknown;

    std::string assetPath;     // as written: "../Crate/Crate.usd@approved"
    std::string resolvedPath;  // what it resolves to, as shown (logical, without a stack id); empty if unknown
    std::string scheme;        // "webdav", "lib"; empty for a local file (assetPathScheme())
    std::string origin;        // the endpoint that answered; empty for a local file
    std::string environment;   // the stage's asset environment; empty for none
    PXR_NS::UsdStageRefPtr stage;      // none in the Open dialog
    std::vector<AssetPathSite> sites;  // where it's written; several for a Dependencies row

    // Rewrites `sites`, each with what `rewrite` makes of its path, as one step named `what`.
    // Set by the panel so that it's an undo step (asset_path_menu.h); unset, the sites are
    // written directly, as in tests and a plain Python.
    using Rewriter = std::function<AssetPathRewrite(const std::string& what,
                                                    const std::function<std::string(const std::string&)>& rewrite)>;
    Rewriter rewriter;

    // The file's name, for labels and questions: "Crate.usd".
    std::string name() const;
    // Every site rewritten with `rewrite`, keeping each one's own spelling (§5.6).
    AssetPathRewrite rewrite(const std::string& what, const std::function<std::string(const std::string&)>& rewrite) const;
    // Every site's path replaced by `newPath`.
    AssetPathRewrite replacePath(const std::string& what, const std::string& newPath) const;
    // Why nothing here can be rewritten, or nothing when a site can: "Not written in this
    // stage." in the Open dialog, else the first site's reason.
    std::optional<std::string> whyNotRewritable() const;

    // The path a server knows it by: the resolved one where it has a scheme, else as written.
    // Empty for a local file.
    std::string serverPath() const;
    // Whether the server lets the user do `right` ("move_labels"), as it last said (§6.2), on
    // `origin`'s endpoint, else its stack's first. Never waits: throws AskingServer while it
    // hasn't said, and asks it on another thread. True for a local file, and for a server
    // that doesn't say or didn't answer: the call itself is refused then if it must be.
    bool can(const std::string& right) const;
    // What servers answered about this path forgotten, and the panels told: they show the new
    // answer when it comes (§7). After a command changed it on the server. A local file: nothing.
    void forget() const;

    // Revisions (§4). The versioning of the scheme the path resolves to, when the path is offered
    // revisions: written with that scheme, or relative but pinned itself
    // ("../Crate/Crate.usd@approved"). Null for a relative path without a pin of its own, which
    // follows its layer (§4.1), and for a scheme without revisions.
    std::shared_ptr<usdcc::assets::Versioning> versioning() const;
    // Its pin as written: "12", "approved", empty for the newest; nothing without versioning().
    std::optional<std::string> pin() const;
    // The path as written, pinned to `pin` (empty: the newest); as written without versioning().
    std::string withPin(const std::string& pin) const;
    // Its revisions, newest first, as its server last said. Never waits: throws AskingServer
    // while they're being asked, and std::runtime_error when the server couldn't say.
    std::vector<usdcc::assets::Revision> revisions() const;
    // The revision its pin names now, the newest without one; nothing when the server has none
    // by that name. Throws as revisions() does.
    std::optional<usdcc::assets::Revision> revision() const;
    // The labels its server has for revisions, in the order they're shown
    // (docs/done/REVISION_LABELS.md §4.2). Never waits: throws AskingServer while they're asked,
    // and std::runtime_error when the server couldn't say, or its protocol has no list.
    std::vector<usdcc::assets::LabelKind> labelKinds() const;
    // What tells its server from another, for a command on several paths at once: the same for
    // two paths of one library. Empty for a local file.
    std::string serverId() const;

    // Whether its server has the operation `operation` ("publish", "put_label"): no server is
    // asked, it's the protocol's list (§6.1). False for a local file.
    bool offers(const std::string& operation) const;
    // The operation on its server, JSON in and out (§6.1): waits, so a command sends it on a
    // worker. A local file, or a path that names no server, is an Error.
    usdcc::assets::Result<std::string> call(const std::string& operation, const std::string& json,
                                            usdcc::assets::Cancel& cancel) const;
};

struct AssetPathAction {
    std::string id;     // adding one again replaces it: "com.studio.assets.approve"
    std::string label;  // "Review/Request..." makes a submenu; "..." where it asks something
    // The schemes it's for: "webdav", "lib"; "" stands for local files. Empty: every path.
    std::vector<std::string> schemes;
    std::function<void(const AssetPathContext&)> run;
    // Several paths at once (several Dependencies rows), when the command does better with them
    // all than one by one (one request to the server, one line per file on the clipboard).
    // None: `run` for each. Either way their rewrites are one undo step.
    std::function<void(const std::vector<AssetPathContext>&)> runMany;
    // Whether it's in the menu, once a scheme matches; none: always.
    std::function<bool(const AssetPathContext&)> applies;
    // Shown but greyed out, with this as its tooltip, when it returns a reason.
    std::function<std::optional<std::string>(const AssetPathContext&)> disabled;
    // Asked before it runs, when set: a change on a server can't be undone (§5.3). "{name}"
    // and "{path}" stand for the file's name and the path as written.
    std::string confirm;
};

// A command for a menu, and why it's greyed out, if it is.
struct ApplicableAssetPathAction {
    std::string id;
    std::string label;
    std::optional<std::string> disabled;
    bool asking = false;   // greyed until the server says what the user may do (AskingServer)
    bool builtIn = false;  // the app's own: a block before the plugins' commands
};

// The commands: the app's own (Open as Stage, Copy Path, ...; asset_path_menu.h adds them),
// then the plugins', each in the order added.
class AssetPathActions {
public:
    static AssetPathActions& instance();
    // A plugin's command. False for one without an id, a label or `run`, or with the id of a
    // built-in one, which a plugin can't replace.
    bool add(AssetPathAction action);
    // One of the app's own; adding it again replaces it.
    bool addBuiltIn(AssetPathAction action);
    // A plugin's command, or a built-in one.
    bool remove(const std::string& id);
    // The plugins' commands.
    const std::vector<AssetPathAction>& actions() const { return m_actions; }
    const std::vector<AssetPathAction>& builtIns() const { return m_builtIns; }
    const AssetPathAction* find(const std::string& id) const;
    // Those that apply to `context`, in menu order: the built-in ones, then the plugins'. A
    // command whose applies or disabled throws is left out, as one that doesn't apply. The
    // plugins' are for files: none applies to an in-memory layer ("anon:...").
    std::vector<ApplicableAssetPathAction> applicable(const AssetPathContext& context) const;
    // Those that apply to every one of `contexts` (several rows), in menu order; greyed when one
    // of them is, its reason after that file's name: "wood.png: Not a USD layer".
    std::vector<ApplicableAssetPathAction> applicable(const std::vector<AssetPathContext>& contexts) const;
    // The plugins' commands gone (tests); the built-in ones stay.
    void clear() { m_actions.clear(); }

private:
    std::vector<AssetPathAction> m_builtIns;
    std::vector<AssetPathAction> m_actions;
};

// The question `confirm` asks for `context`, its placeholders filled in; empty when it has none.
std::string confirmationText(const AssetPathAction& action, const AssetPathContext& context);
// The same for several: "{name}" and "{path}" list the first three, then "and 2 more".
std::string confirmationText(const AssetPathAction& action, const std::vector<AssetPathContext>& contexts);

// Runs the command `id` (found again: a plugin may have removed it since its menu was built).
// The error it threw, or why it couldn't run; nothing when it ran.
std::optional<std::string> runAssetPathAction(const std::string& id, const AssetPathContext& context);
// Runs it on several paths: `runMany` once, else `run` on each in turn, stopping at the first
// that throws (the rest aren't run). One path is runAssetPathAction() on it.
std::optional<std::string> runAssetPathAction(const std::string& id, const std::vector<AssetPathContext>& contexts);

// The scheme of a URI ("webdav://studio/a.usd" gives "webdav"), lowercased; empty for a plain
// path, a Windows drive ("C:/a.usd") or a file:// URI.
std::string assetPathScheme(const std::string& path);

// The contexts of the places usdcc shows a path, from what that place already has. Each fills
// the sites and the scheme; the resolved path and origin from what's given; the environment is
// the caller's (stageAssetEnvironment()).

// A reference or payload of the composition arcs. An internal arc, or another kind, has no site.
AssetPathContext arcPathContext(const PXR_NS::UsdStageRefPtr& stage, const ArcInfo& arc);

// The asset attribute's value at `time`, written at the strongest spec that has it.
AssetPathContext attributePathContext(const PXR_NS::UsdAttribute& attribute,
                                      PXR_NS::UsdTimeCode time = PXR_NS::UsdTimeCode::Default());

// A layer of the Layer Editor (`identifier`), written as `authoredPath` in the sublayer list of
// the layer `parent` (an identifier): that entry is its site. As the Layer Editor lists it, so a
// missing or muted sublayer, which has no open layer, has its site too. The root layer and the
// session layer have no parent (empty), and so no site.
AssetPathContext layerPathContext(const PXR_NS::UsdStageRefPtr& stage, const std::string& identifier,
                                  const std::string& parent, const std::string& authoredPath);

// One file named in several places (a Dependencies row): the sites in `layers` (identifiers)
// that `names` says write that file. The panel knows how it told the file's spellings apart
// (dependencyPathContext() in dependencies.h).
AssetPathContext filePathContext(const PXR_NS::UsdStageRefPtr& stage, const std::string& assetPath,
                                 const std::string& resolvedPath, const std::vector<std::string>& layers,
                                 const std::function<bool(const PXR_NS::SdfLayerHandle& layer, const AssetPathSite& site)>& names);

// An item of the Open dialog: a path and nothing written.
AssetPathContext pickedPathContext(const std::string& path);

}  // namespace usdcc::usd
