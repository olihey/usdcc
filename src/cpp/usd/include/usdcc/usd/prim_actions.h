#pragma once

#include "usdcc/usd/anim_edit.h"
#include "usdcc/usd/composition_arcs.h"
#include "usdcc/usd/stage.h"

#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/prim.h>

#include <QString>

#include <optional>
#include <utility>
#include <vector>

namespace usdcc::usd {

class UndoManager;

// The Outliner's prim edits (docs/done/OUTLINER_CONTEXT_MENU.md §3), each one undo
// step on `undo` for all of `paths`, named for what it did ("Deactivate 3
// Prims"). They return whether they changed anything. Instance proxies are
// skipped: they can't be edited (isEditable()).
namespace prim_actions {

// False for an instance proxy, and for a prim a variant edit target doesn't reach:
// USD would write its edits to the plain layer, silently (docs/done/VARIANT_EDITOR.md §2).
bool isEditable(const PXR_NS::UsdPrim& prim);
// UsdNamespaceEditor refuses an edit target that maps paths, so rename doesn't work
// inside a variant.
bool canRename(const PXR_NS::UsdPrim& prim);

bool setActive(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
               bool active);
// UsdGeomImageable::MakeVisible()/MakeInvisible(): making a prim visible also
// authors on its ancestors and their other children when an ancestor is
// invisible, so it really shows.
bool setVisible(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                bool visible);
// Makes `paths` visible and every other imageable prim beside them, or
// beside one of their ancestors, invisible.
bool showOnly(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths);
// Clears the visibility authored in the edit target: back to inherited.
bool resetVisibility(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths);

// Under a variant edit target a selection goes in the plain layer: inside the variant
// it couldn't change what composes. For the set being edited, it switches to editing
// that variant instead, and clearing is refused.
bool setVariant(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                const std::string& variantSet, const std::string& variant);
bool clearVariant(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                  const std::string& variantSet);

// With UsdNamespaceEditor. False for an invalid or unchanged name. `openStages`: other
// stages open now, whose overrides on this prim follow it. All the layers it changes are
// recorded, and the step announces Stage::primsMoved when undone or redone.
bool rename(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const std::string& name,
            const std::vector<StageRefPtr>& openStages = {});

// Moving prims (docs/done/OUTLINER_REPARENT.md). Empty if `path` can be moved under
// `newParent`, else why not. Quick enough to ask during a drag's hover.
QString whyNotMove(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfPath& path, const PXR_NS::SdfPath& newParent);
// The same for several dragged together: under their own parent it's a reorder, and a
// prim whose ancestor is among them goes along with it.
QString whyNotDrop(const PXR_NS::UsdStageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                   const PXR_NS::SdfPath& newParent);
// What a move would do beyond the edit target, to say so first.
struct MoveNotes {
    std::vector<std::string> otherLayers;     // their display names
    std::vector<PXR_NS::SdfPath> relocated;   // prims from a reference, moved by a relocates entry
    bool isEmpty() const { return otherLayers.empty() && relocated.empty(); }
};
MoveNotes moveNotes(const PXR_NS::UsdStageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                    const PXR_NS::SdfPath& newParent);
struct MoveOptions {
    // Before this row of the new parent's children, as they are before the move; -1 is
    // wherever the move leaves them.
    int row = -1;
    // Changes the local transform so a prim stays where it is in the world. An animated one
    // (or under an animated parent) keeps its ops and gets a transform op ahead of them,
    // "xformOp:transform:reparent", so it stays where it is at the frame shown
    // (docs/done/ANIMATION.md phase 2); that is logged.
    bool keepWorldPosition = false;
    std::vector<StageRefPtr> openStages;  // as for rename()
};
// Moves them under `newParent`, keeping their order in the tree, as one undo step.
// Empty if done, else why not, with nothing changed.
QString movePrims(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                  const PXR_NS::SdfPath& newParent, const MoveOptions& options = {});

// Inside an undo step: puts `names`, children of `parent` already, before `row` of its other
// children, in the order given, by writing the whole child order in the edit target. For
// prims a drop made (docs/done/FILE_DROP.md §2). A `row` of -1 leaves them where they are.
bool orderChildren(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfPath& parent,
                   const std::vector<PXR_NS::TfToken>& names, int row);

// Deleting prims (docs/done/PRIM_DELETE.md). What the edit target can do with each
// prim, from its prim stack, changing nothing.
struct DeletePlan {
    struct Prim {
        PXR_NS::SdfPath path;
        // The edit target holds all of it: RemovePrim deletes it, with its subtree.
        bool removable = false;
        // Every opinion is a plain spec in an editable local layer: removing each deletes it.
        bool removableEverywhere = false;
        // Else, why deactivating it from the edit target won't work (a stronger `active`).
        QString whyNotDeactivate;
        std::vector<std::string> otherLayers;  // local layers also holding it, by display name
        bool fromArc = false;                  // opinions from a reference, payload, class or variant
    };
    std::vector<Prim> prims;  // the topmost of those asked, in tree order
    // Asked for but left alone: instance proxies, prims a variant edit target doesn't
    // reach, ones that don't exist. With why.
    std::vector<std::pair<PXR_NS::SdfPath, QString>> skipped;
    bool allRemovable() const;
    bool canRemoveEverywhere() const;  // every prim not removable is removable everywhere
};
DeletePlan planDelete(const PXR_NS::UsdStageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths);

// For the prims the edit target can't remove: deactivate them, keeping their
// overrides, or remove their specs from every local layer (only for those
// removableEverywhere; the others are deactivated).
enum class DeleteMode {
    Deactivate,
    RemoveEverywhere
};
// One undo step for all of them. Removed prims take with them, in the edit target,
// relationship targets and connections pointing into them, the root layer's
// defaultPrim when it's one of them, and their names in child order lists.
// Empty if done (or nothing to do), else why not, with nothing changed. `description` is
// the undo step's text, for a caller whose step isn't a delete to its user (Cut); empty
// means "Delete Chair" or "Deactivate Chair".
QString deletePrims(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                    DeleteMode mode = DeleteMode::Deactivate, const QString& description = {});

// Inside an undo step: removes the prim when the edit target holds all of it, else
// deactivates it, leaving the edit target's overrides as they are. Returns whether
// it's gone or inactive.
bool deleteInEditTarget(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfPath& path);

// Creating a prim (docs/done/CREATE_MENU.md §3). The target is where a new prim goes for
// this selection: under the one selected prim, else at the root. During variant edit
// mode, a selection the variant doesn't reach means the prim whose variant it is.
// `problem` says why not, when it can't go there; then createPrim() refuses it too.
struct CreateTarget {
    PXR_NS::SdfPath parent;
    QString problem;
};
CreateTarget createTarget(const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& selection);
// Empty if a prim can be created under `parent`, else why not.
QString whyNotCreateUnder(const PXR_NS::UsdPrim& parent);
// `type` is a concrete schema type name, or empty for a prim with no type. One undo
// step. It's named after its type, made unique among the parent's children, as
// DefinePrim on a name in use would change that prim's type. Returns its path, empty
// if refused, and announces it on Stage::primCreated.
PXR_NS::SdfPath createPrim(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& parent, const std::string& type);

// Payloads: whether anything at or under `path` is loadable, and whether some
// of it is unloaded / loaded.
bool hasPayloads(const StageRefPtr& stage, const PXR_NS::SdfPath& path);
bool canLoad(const StageRefPtr& stage, const PXR_NS::SdfPath& path);
bool canUnload(const StageRefPtr& stage, const PXR_NS::SdfPath& path);
// Load with descendants, or unload. Not a layer edit: the step pushed on the
// stage's undo stack puts the stage's load rules back.
bool load(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths);
bool unload(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths);

// Applied API schemas (docs/done/APPLIED_SCHEMAS.md), in the stage's edit target.
// `schema` is a name like "PhysicsMassAPI" or "CollectionAPI:ferns". Removing
// refuses a built-in one, where USD would report success and change nothing.
// With `cleanUp` it also removes, in the same undo step, the properties
// orphanedProperties() says the edit target has. Applying with `addAttributes`
// also authors, in the same undo step, what schemaAttributesToAdd() lists, each
// with its fallback value (declared only, if it has none).
bool applySchema(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const std::string& schema,
                 bool addAttributes = false);
// To several prims in one undo step ("Apply MotionAPI to 3 prims"); each gets its
// own attributes. Refuses all if any can't be edited.
bool applySchema(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                 const std::string& schema, bool addAttributes = false);
bool removeSchema(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const std::string& schema,
                  bool cleanUp);

// Applies `schema` and sets a relationship's target, in one undo step (adding
// MaterialBindingAPI with its material).
bool applySchemaWithTarget(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                           const std::string& schema, const PXR_NS::TfToken& relationship, const PXR_NS::SdfPath& target);
bool applySchemaWithTarget(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                           const std::string& schema, const PXR_NS::TfToken& relationship, const PXR_NS::SdfPath& target);

// Relationship targets (docs/done/RELATIONSHIPS.md), in the stage's edit target. Adding
// creates the relationship if needed; with `replace` the target becomes its only
// one. Removing the last one removes the relationship's spec too, when the edit
// target holds its only opinion, rather than leaving an empty delete list behind.
bool addRelationshipTarget(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                           const PXR_NS::TfToken& relationship, const PXR_NS::SdfPath& target, bool replace);
bool removeRelationshipTarget(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                              const PXR_NS::TfToken& relationship, const PXR_NS::SdfPath& target);

// Makes `targets` the relationship's targets, or with `add` appends those of them it
// doesn't have (docs/done/VALUE_CLIPBOARD.md §7.2). One undo step; the relationship is created
// if needed. False when that changes nothing.
bool setRelationshipTargets(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                            const PXR_NS::TfToken& relationship, const PXR_NS::SdfPathVector& targets, bool add);

// anim::pasteAnimation() onto the attribute at `attribute`, at the stage's time, as one undo
// step named after the way ("Replace Animation of %1"). Keys that land outside the stage's
// range widen it (docs/done/VALUE_CLIPBOARD.md decision 9): its authored range in the root layer,
// in the same step, and a playback range set in the app. Nothing, with `why`, when the paste
// is refused; nothing is changed then.
std::optional<anim::PastedAnimation> pasteAnimation(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& attribute,
                                                    const anim::CopiedAnimation& copied, anim::PasteWay way, std::size_t choice = 0,
                                                    const ValueLimits& limits = {}, QString* why = nullptr);

// UsdShade connections (shade_connections.h), in the stage's edit target, one undo
// step each. `receiver` and `source` are attribute paths. Connecting replaces the
// receiver's source. Disconnecting clears the edit target's connection; if a weaker
// layer still connects it, it authors an empty connection list, so the receiver
// ends up unconnected either way.
bool connectSource(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& receiver,
                   const PXR_NS::SdfPath& source);
bool disconnectSource(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& receiver);

// Composition arcs (docs/done/COMPOSITION_ARCS.md §4), in the stage's edit target.
// Add puts a reference or payload (`assetPath`, `target` empty = the default
// prim; an empty `assetPath` with a `target` is an internal one), an inherit
// or a specialize (`target`) at the front of the prepend list, as USD does.
// Change and remove act on the entry `arc` describes (one of
// compositionArcs()' editable ones): change keeps its place in the list op
// and anything else it carries (custom data); remove takes it out of the
// edit target's lists. Variants have setVariant().
bool addArc(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, ArcInfo::Type type,
            const std::string& assetPath, const PXR_NS::SdfPath& target);
bool changeArc(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc,
               const ArcInfo& changed);
bool removeArc(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc);
// Points the reference or payload `arc` describes at `target`, a prim of the edit target's
// layer, in its place in the list op: an internal one, with the offset and custom data it
// had. No undo step of its own: for an edit that is one already (Make Local,
// docs/in-progress/COPY_AND_FLATTEN.md §5.1).
bool pointArcInside(const PXR_NS::UsdStageRefPtr& usdStage, const PXR_NS::SdfPath& path, const ArcInfo& arc,
                    const PXR_NS::SdfPath& target);

// A reference made a payload, or a payload a reference (docs/done/COMPOSITION_ARCS.md §9): the
// entry leaves its list op and the other kind enters its own in the same part (prepended,
// appended, explicit) at the same index, with the file, the prim and the layer offset. An
// explicit list left empty is cleared, unless a weaker layer has entries it blocks. A new
// payload ends up loaded, whatever the stage's load rules say, and the step puts the rules
// back when undone. One undo step, "Change Reference to Payload on Chair".
//
// Why `arc` of the prim at `path` can't be converted, empty when it can: what greys the
// entry out, as its tooltip.
QString whyNotConvertArc(const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc);
// The keys of the custom data a reference carries and a payload can't, sorted: what the
// conversion would lose, to ask about first. Empty for a payload.
std::vector<std::string> arcCustomDataKeys(const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc);
bool convertArc(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc);

// One prim's arc for a conversion of many.
struct PrimArc {
    PXR_NS::SdfPath prim;
    ArcInfo arc;
};
// What a conversion of many arcs did, and what it left alone.
struct ArcConversion {
    int converted = 0;    // arcs
    int prims = 0;        // the prims they are on
    int customData = 0;   // references kept: a payload can't carry their custom data
    int otherLayers = 0;  // arcs of the kind that another layer or another arc brings
    // "Converted 3 references on 2 prims", and a line for each kind left alone.
    QString summary(ArcInfo::Type from) const;
};
// Every arc of kind `from` (a reference or a payload) of the prims at `paths`, editable or
// not: what convertArcs() is given, and what says whether its entry has anything to do.
std::vector<PrimArc> arcsOfKind(const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths, ArcInfo::Type from);
// Converts those of `arcs` that can be, as one undo step, "Convert References to Payloads".
// References with custom data aren't converted: nothing is asked here.
ArcConversion convertArcs(UndoManager& undo, const StageRefPtr& stage, const std::vector<PrimArc>& arcs);

// Prim Info (§4): label and value rows, and the same as text to copy.
std::vector<std::pair<QString, QString>> info(const PXR_NS::UsdPrim& prim);
QString infoText(const PXR_NS::UsdPrim& prim);

}  // namespace prim_actions
}  // namespace usdcc::usd
