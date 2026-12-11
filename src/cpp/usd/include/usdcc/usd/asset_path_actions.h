#pragma once

// What a resolver's plugin adds where usdcc shows an asset path (docs/ASSET_PATH_ACTIONS.md §5):
// a registry of commands, shaped like the Primvars panel's (primvar_commands.h), keyed by
// scheme, which the asset field's ⋯ menu, the Layer Editor, Dependencies, the composition arcs
// and the Open dialog list after their own entries. Phase 1: no server is called; a command
// sees the path, where it is written, and can rewrite it there as one undo step.

#include "usdcc/core/export.h"

#include "usdcc/usd/stage.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>

#include <QString>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QMenu;
class QWidget;

namespace usdcc::usd {

class UndoManager;

// Where an asset path is written, which is what AssetPathContext::replace() rewrites.
struct AssetPathSite {
    enum class Kind {
        None,        // shown only: nothing to rewrite (a root layer, a read-only arc)
        Attribute,   // an asset-valued attribute or shading input: `prim`, `property`
        Sublayer,    // an entry of `layer`'s sublayer list
        Reference,   // a reference of `prim`, in `layer`
        Payload,     // a payload of `prim`, in `layer`
        Dependency,  // a file of the Dependencies panel: every place in `layers` that names it
        Item,        // an item of the Open dialog: no stage
    };
    Kind kind = Kind::None;
    // The layer it's written in (an identifier); a dependency's are in `layers`.
    std::string layer;
    std::vector<std::string> layers;
    PXR_NS::SdfPath prim;
    PXR_NS::SdfPath property;
};

// "none", "attribute", "sublayer", "reference", "payload", "dependency", "item".
USDCC_USD_UI_API const char* assetPathSiteName(AssetPathSite::Kind kind);

// The scheme of an asset path, lowercase: "webdav", "s3", "https"; "file" for anything that
// isn't a URI (a path on disk, a relative path, one inside a .usdz).
USDCC_USD_UI_API std::string assetPathScheme(const std::string& assetPath);

struct USDCC_USD_UI_API AssetPathContext {
    std::string assetPath;     // as written: "../Crate/Crate.usd"
    std::string resolvedPath;  // as displayAssetPath() shows it; empty when unknown (yet)
    std::string scheme;        // assetPathScheme() of the resolved path, else of the written one
    std::string environment;   // the stage's (or the Open dialog's) asset environment
    std::string origin;        // the server that answered; empty for a local file
    PXR_NS::UsdStageRefPtr stage;  // none in the Open dialog
    AssetPathSite site;
    QWidget* dialogParent = nullptr;

    // Set by a place where the path can be rewritten: writes `path` there, nothing else. The
    // undo step around it is asOneStep's.
    std::function<bool(const std::string& path)> replacePath;
    // How that place makes `edit` one undo step named `description`. False: undone.
    std::function<bool(const QString& description, const std::function<bool()>& edit)> asOneStep;
    // Questions and reports, as a dialog and a toast unless set (tests set them).
    std::function<bool(const QString& title, const QString& question)> askConfirm;
    std::function<void(const QString& title, const QString& message, bool failed)> report;

    // Whether replace() can write here.
    bool canReplace() const { return bool(replacePath) && bool(asOneStep); }
    // Rewrites the path where it's written. Inside a command's run this joins its undo step;
    // called later (from a callback), it's a step of its own. False when it can't here.
    bool replace(const std::string& path) const;
    // The file's name, the last part of the path: "Crate.usd".
    std::string name() const;

    // Whether a command is running with this context, so that replace() joins its step. Shared
    // by the copies a command holds on to.
    std::shared_ptr<int> running = std::make_shared<int>(0);
};

struct AssetPathAction {
    std::string id;  // adding one again replaces it
    QString label;   // "Review/Request..." makes a submenu; "..." where it asks something
    std::function<void(const AssetPathContext&)> run;
    // Whether it's in the menu; none: on every path of its schemes. Must not wait for a server,
    // or read a file: it runs while the menu is built.
    std::function<bool(const AssetPathContext&)> applies;
    // Shown but greyed out, with this as its tooltip, when it returns a reason.
    std::function<std::optional<QString>(const AssetPathContext&)> disabled;
    // Lowercase; empty: every scheme ("file" is a local path).
    std::vector<std::string> schemes;
    // Asked first when set; {name}, {path}, {resolved}, {scheme} and {environment} are the
    // context's.
    QString confirm;
    // Who added it: a plugin's id and name. More than three of one plugin's commands in one
    // menu go into a submenu named after it. Empty: the app's own.
    std::string owner;
    QString ownerName;
};

// The commands. Main thread.
class USDCC_USD_UI_API AssetPathActions {
public:
    static AssetPathActions& instance();
    void add(AssetPathAction action);
    bool remove(const std::string& id);
    const std::vector<AssetPathAction>& actions() const { return m_actions; }
    const AssetPathAction* find(const std::string& id) const;
    // The ones `context` has: its scheme is one of theirs, and they apply.
    std::vector<const AssetPathAction*> applicable(const AssetPathContext& context) const;
    void clear() { m_actions.clear(); }

private:
    AssetPathActions() = default;
    std::vector<AssetPathAction> m_actions;
};

// The commands that apply to `context` as entries of `menu`, after a separator when the menu
// has entries already. None: nothing is added. Returns how many were.
USDCC_USD_UI_API int addAssetPathActions(QMenu* menu, const AssetPathContext& context);
// The same for several paths at once (Dependencies with several files selected): the commands
// every one of them has, each running once per context, as one undo step.
USDCC_USD_UI_API int addAssetPathActions(QMenu* menu, const std::vector<AssetPathContext>& contexts);

// Runs `action` on `contexts` as its menu entry does: asks its confirm question, then runs it,
// as one undo step where the first context's place has one. An exception is reported (a toast)
// and logged, and what it changed is undone. False when it was cancelled or failed.
USDCC_USD_UI_API bool runAssetPathAction(const AssetPathAction& action, const std::vector<AssetPathContext>& contexts);

// ---- For the places that show a path ----------------------------------------------------

// A context for `assetPath` written in `stage`, with what the place already knows of it (its
// resolved path, the server that answered), without asking a server: the scheme, the stage and
// its environment filled in. The site, replacePath and asOneStep are the place's to set.
USDCC_USD_UI_API AssetPathContext stageAssetPathContext(const StageRefPtr& stage, const std::string& assetPath,
                                                        const std::string& resolvedPath, const std::string& origin);
// An asOneStep for a place in `stage`: one undo step that records `layers` (where the path is
// written) and the edit target. Empty without an undo manager or a stage.
USDCC_USD_UI_API std::function<bool(const QString&, const std::function<bool()>&)> stageAssetPathStep(
    UndoManager* undo, const StageRefPtr& stage, std::vector<PXR_NS::SdfLayerHandle> layers);

// Rewriting, each without an undo step of its own:
//   - rewriteAssetPaths(): the asset paths in `layers` that name the file `from` (as written, or
//     anchored to the layer it's in and compared with `resolvedFrom`, as the Dependencies panel
//     tells files apart) become `to`: sublayers, references, payloads and asset values. Returns
//     0 when none named it.
//   - replaceSublayerPath(): the entry `from` of `parent`'s sublayer list; its offset stays.
//   - replaceArcAssetPath(): the reference (or payload) of the prim spec `spec` in `layer` to
//     `from`, the prim `target` (empty: the default prim) and `offset`, in the list op's `part`
//     (ArcInfo::listPosition: "explicit", "prepended", "appended", "added"); the first such
//     one only, and never a delete. Its prim, offset, custom data and place stay.
// canRewriteIn() says whether a place may rewrite a path in `layers`: each can be edited, is in
// the stage's own layer stack (not inside a referenced file, which is a library's), and, while
// the stage is shared, is its live layer: no other reaches the others (docs/SHARED_STAGE.md §2).
USDCC_USD_UI_API int rewriteAssetPaths(const std::vector<PXR_NS::SdfLayerHandle>& layers, const std::string& from,
                                       const std::string& resolvedFrom, const std::string& to);
USDCC_USD_UI_API bool replaceSublayerPath(const PXR_NS::SdfLayerHandle& parent, const std::string& from, const std::string& to);
USDCC_USD_UI_API bool replaceArcAssetPath(const PXR_NS::SdfLayerHandle& layer, const PXR_NS::SdfPath& spec, AssetPathSite::Kind kind,
                                          const std::string& part, const std::string& from, const PXR_NS::SdfPath& target,
                                          const PXR_NS::SdfLayerOffset& offset, const std::string& to);
USDCC_USD_UI_API bool canRewriteIn(const StageRefPtr& stage, const std::vector<PXR_NS::SdfLayerHandle>& layers);

}  // namespace usdcc::usd
