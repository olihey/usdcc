#include "usdcc/usd/prim_drop.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/composition_arcs.h"
#include "usdcc/usd/layer_actions.h"
#include "usdcc/usd/mesh_import.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/save_stage_as.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/usd_prim_tree_model.h"
#include "usdcc/usd/xform_stack.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/layerUtils.h>
#include <pxr/usd/sdf/payload.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/usd/payloads.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/references.h>
#include <pxr/usd/usd/stageCache.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/xformCache.h>
#include <pxr/usd/usdGeom/xformable.h>
#include <pxr/usd/usdUtils/stageCache.h>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPushButton>
#include <QSettings>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace usdcc::usd::prim_drop {

namespace {
USDCC_DECLARE_TR_FUNCTION("usdcc::usd::prim_drop")
using usdcc::core::qs;
PXR_NAMESPACE_USING_DIRECTIVE
using prim_copy::Place;

constexpr auto kPlaceKey = "Outliner/placeFromOtherStage";
constexpr auto kStaysOpen = "usdccStaysOpen";

QString stageName(const UsdStageRefPtr& stage) { return stage ? qs(stage->GetRootLayer()->GetDisplayName()) : QString(); }

QString parentText(const SdfPath& parent) { return parent.IsAbsoluteRootPath() ? tr("the root") : qs(parent.GetString()); }

QString coordinate(double value) {
    if (std::abs(value) < 1e-9) return QStringLiteral("0");
    return QString::number(value, 'g', 3);
}

// ", where it stood", or the point for a viewport.
QString placeText(const Target& target, Place place) {
    if (target.point) {
        const GfVec3d& at = *target.point;
        return tr("  at (%1, %2, %3)").arg(coordinate(at[0]), coordinate(at[1]), coordinate(at[2]));
    }
    switch (place) {
        case Place::World:
            return tr(", where it stood");
        case Place::Local:
            return tr(", with its own transform");
        case Place::Origin:
            return tr(", at the origin");
    }
    return {};
}

bool makesPrim(Kind kind) { return kind != Kind::ReferenceOnto && kind != Kind::PayloadOnto; }
bool references(Kind kind) {
    return kind == Kind::Reference || kind == Kind::Payload || kind == Kind::ReferenceOnto || kind == Kind::PayloadOnto;
}
bool payloads(Kind kind) { return kind == Kind::Payload || kind == Kind::PayloadOnto; }

// The file a reference to the source names: its root layer's, as it is on disk.
std::string sourceFile(const SdfLayerHandle& root) {
    if (!root || root->IsAnonymous()) return {};
    return root->GetRealPath().empty() ? root->GetIdentifier() : root->GetRealPath();
}

// What the source must do before it can be referenced (§5.2).
Save saveNeeded(const UsdStageRefPtr& source) {
    if (source->GetRootLayer()->IsAnonymous()) return Save::SaveAs;
    for (const SdfLayerHandle& layer : source->GetLayerStack(/*includeSessionLayers=*/false)) {
        if (layer && layer->IsDirty() && !layer->IsAnonymous()) return Save::Save;
    }
    return Save::None;
}

// §5.3: a prim that is itself a reference makes one file need the other.
QString alreadyReference(const Source& source) {
    if (source.paths.size() != 1 || !source.usd) return {};
    const UsdPrim prim = source.usd->GetPrimAtPath(source.paths.front());
    if (!prim) return {};
    for (const ArcInfo& arc : compositionArcs(prim)) {
        if ((arc.type != ArcInfo::Type::Reference && arc.type != ArcInfo::Type::Payload) || arc.assetPath.empty()) continue;
        return tr("%1 is a reference to %2 in %3. A copy keeps that reference.")
            .arg(qs(prim.GetName().GetString()), qs(SdfLayer::GetDisplayNameFromIdentifier(arc.assetPath)), stageName(source.usd));
    }
    return {};
}

std::string freeName(const UsdStageRefPtr& stage, const SdfPath& parent, const std::string& wanted) {
    std::string name = wanted;
    for (int n = 1; stage->GetPrimAtPath(parent.AppendChild(TfToken(name))); ++n) name = wanted + std::to_string(n);
    return name;
}

bool animatedAbove(const UsdPrim& prim) {
    for (UsdPrim each = prim.GetParent(); each && !each.IsPseudoRoot(); each = each.GetParent()) {
        const UsdGeomXformable xformable(each);
        if (xformable && xformable.TransformMightBeTimeVarying()) return true;
    }
    return false;
}

// One reference to make: the file, the prim in it (empty for its default prim), and the
// matrix that goes ahead of the file's own ops on the new prim.
struct Arc {
    std::string name;
    SdfPath prim;
    GfMatrix4d placement{1.0};
    bool placeable = true;
    QString note;
};

// The arcs for the source's prims under `parent`, with §8.1's placement for each.
std::vector<Arc> arcsFor(const Source& source, const StageRefPtr& stage, const Target& target, Place place) {
    std::vector<Arc> arcs;
    const UsdStageRefPtr& usd = stage->usdStage();
    const SdfPath defaultPrim = source.usd ? source.usd->GetRootLayer()->GetDefaultPrimAsPath() : SdfPath();
    const UsdTimeCode sourceTime = source.stage ? source.stage->timeCode() : UsdTimeCode::Default();
    GfMatrix4d units(1.0);
    GfMatrix4d toParent(1.0);
    if (source.usd) {
        units = mesh_import::correction(UsdGeomGetStageUpAxis(source.usd), UsdGeomGetStageMetersPerUnit(source.usd),
                                        UsdGeomGetStageUpAxis(usd), UsdGeomGetStageMetersPerUnit(usd));
        UsdGeomXformCache transforms(stage->timeCode());
        const UsdPrim parent = usd->GetPrimAtPath(target.parent);
        if (parent && !parent.IsPseudoRoot()) toParent = transforms.GetLocalToWorldTransform(parent).GetInverse();
    }
    bool haveOrigin = false;
    GfVec3d origin(0.0);
    for (const SdfPath& path : source.paths) {
        Arc arc;
        arc.name = path.GetName();
        arc.prim = path == defaultPrim ? SdfPath() : path;
        const UsdPrim prim = source.usd ? source.usd->GetPrimAtPath(path) : UsdPrim();
        const UsdGeomXformable xformable(prim);
        arc.placeable = static_cast<bool>(xformable);
        if (prim) {
            GfMatrix4d local(1.0);
            bool resets = false;
            if (xformable) xformable.GetLocalTransformation(&local, &resets, sourceTime);
            const bool atPoint = static_cast<bool>(target.point);
            const Place how = atPoint ? Place::Origin : place;
            if (resets) {
                // Its parents don't reach it: it stands where the file puts it.
            } else if (how == Place::World) {
                const GfMatrix4d parentToWorld = xformable ? xformable.ComputeParentToWorldTransform(sourceTime) : GfMatrix4d(1.0);
                arc.placement = parentToWorld * units * toParent;
                if (xformable && (xformable.TransformMightBeTimeVarying() || animatedAbove(prim))) {
                    arc.note = tr("%1 is animated, or a parent is: it is placed for the frame shown").arg(qs(arc.name));
                }
            } else if (how == Place::Origin) {
                // The first one's place is the origin; the others keep their places from it.
                if (!haveOrigin && xformable) {
                    origin = local.ExtractTranslation();
                    haveOrigin = true;
                }
                GfMatrix4d back(1.0);
                back.SetTranslate(-origin);
                arc.placement = back * units;
                if (atPoint) {
                    GfMatrix4d there(1.0);
                    there.SetTranslate(toParent.Transform(*target.point));
                    arc.placement = arc.placement * there;
                }
            } else {
                arc.placement = units;
            }
        }
        arcs.push_back(arc);
    }
    return arcs;
}

// Makes a prim for each arc under the target's parent, inside an open edit. Returns the
// new prims.
std::vector<SdfPath> makeReferences(const StageRefPtr& stage, const Target& target, const std::string& file,
                                    const std::vector<Arc>& arcs, bool payload, QStringList* notes) {
    const UsdStageRefPtr& usd = stage->usdStage();
    const std::string asset = mesh_import::assetPathFor(usd->GetEditTarget().GetLayer(), file);
    std::vector<SdfPath> made;
    std::vector<TfToken> names;
    for (const Arc& arc : arcs) {
        const SdfPath path = target.parent.AppendChild(TfToken(freeName(usd, target.parent, arc.name)));
        // No type of its own, so the source's comes through.
        const UsdPrim prim = usd->DefinePrim(path);
        if (!prim) continue;
        const bool added = payload ? prim.GetPayloads().AddPayload(SdfPayload(asset, arc.prim))
                                   : prim.GetReferences().AddReference(SdfReference(asset, arc.prim));
        if (!added) continue;
        if (payload) usd->Load(path);
        made.push_back(path);
        names.push_back(path.GetNameToken());
        if (!arc.note.isEmpty()) *notes << arc.note;
        if (GfIsClose(arc.placement, GfMatrix4d(1.0), 1e-9)) continue;
        const UsdGeomXformable xformable(usd->GetPrimAtPath(path));
        if (!arc.placeable || !xformable) {
            *notes << tr("%1 has no transform of its own, so it couldn't be placed").arg(qs(path.GetString()));
            continue;
        }
        // One op ahead of the file's own, which stay the file's (§8.1).
        bool resets = false;
        std::vector<UsdGeomXformOp> ops = xformable.GetOrderedXformOps(&resets);
        const TfToken suffix = XformStack(xformable.GetPrim()).uniqueSuffix(UsdGeomXformOp::TypeTransform, TfToken("placement"));
        const UsdGeomXformOp op = xformable.AddTransformOp(UsdGeomXformOp::PrecisionDouble, suffix);
        if (!op || !op.Set(arc.placement)) {
            *notes << tr("%1 couldn't be placed").arg(qs(path.GetString()));
            continue;
        }
        ops.insert(ops.begin(), op);
        xformable.SetXformOpOrder(ops, resets);
    }
    prim_actions::orderChildren(usd, target.parent, names, target.row);
    return made;
}

// Why nothing can be added to `onto`, empty when an arc can be.
QString whyNotOnto(const UsdStageRefPtr& usd, const SdfPath& onto) {
    const UsdPrim prim = usd->GetPrimAtPath(onto);
    if (!prim || prim.IsPseudoRoot()) return tr("There's no prim to add to");
    if (!prim_actions::isEditable(prim)) {
        return tr("%1 can't be edited: it's part of an instance, or outside the variant being edited").arg(qs(prim.GetName().GetString()));
    }
    return {};
}

void toast(core::ToastKind kind, const QString& title, const QStringList& lines) {
    const core::ToastRequest request{.kind = kind, .title = title.toStdString()};
    const core::LogLevel level = kind == core::ToastKind::Success ? core::LogLevel::Info : core::LogLevel::Warning;
    USDCC_LOG_TOAST_AS(level, "usdcc.stage", request, "{}", lines.join(QLatin1Char('\n')).toStdString());
}

QString stepName(const Source& source, Kind kind, const SdfPath& onto) {
    const QString what = source.paths.size() == 1 ? qs(source.paths.front().GetName()) : tr("%1 Prims").arg(source.paths.size());
    const QString from = stageName(source.usd);
    switch (kind) {
        case Kind::Copy:
            return tr("Copy %1 from %2").arg(what, from);
        case Kind::CopyFlattened:
            return tr("Copy %1 Flattened from %2").arg(what, from);
        case Kind::Reference:
            return tr("Reference %1 from %2").arg(what, from);
        case Kind::Payload:
            return tr("Payload %1 from %2").arg(what, from);
        case Kind::ReferenceOnto:
            return tr("Add Reference to %1").arg(qs(onto.GetName()));
        case Kind::PayloadOnto:
            return tr("Add Payload to %1").arg(qs(onto.GetName()));
        case Kind::Move:
            return tr("Move %1 from %2").arg(what, from);
    }
    return {};
}

// A menu whose placement entries don't close it.
class DropMenu : public QMenu {
public:
    using QMenu::QMenu;

protected:
    void mouseReleaseEvent(QMouseEvent* event) override {
        QAction* action = actionAt(event->position().toPoint());
        if (action && action->isEnabled() && action->property(kStaysOpen).toBool()) {
            action->trigger();
            return;
        }
        QMenu::mouseReleaseEvent(event);
    }
};

void addPlaces(QMenu* menu, const std::shared_ptr<Place>& chosen, bool staysOpen) {
    auto* group = new QActionGroup(menu);
    const std::pair<Place, QString> places[] = {
        {Place::World, tr("Where It Stood")}, {Place::Local, tr("With Its Own Transform")}, {Place::Origin, tr("At the Parent's Origin")}};
    for (const auto& [place, label] : places) {
        QAction* action = menu->addAction(label);
        action->setCheckable(true);
        action->setChecked(*chosen == place);
        action->setProperty(kStaysOpen, staysOpen);
        group->addAction(action);
        QObject::connect(action, &QAction::triggered, menu, [chosen, each = place]() { *chosen = each; });
    }
}

// The clipboard's prims as a source, when they say where they are from.
Source clipboardSource(const StageManager& stageManager) {
    const QClipboard* clipboard = QGuiApplication::clipboard();
    return clipboard ? sourceOf(clipboard->mimeData(), &stageManager) : Source();
}

Kind kindOf(Special special) {
    switch (special) {
        case Special::Flattened:
            return Kind::CopyFlattened;
        case Special::Reference:
            return Kind::Reference;
        case Special::Payload:
            return Kind::Payload;
    }
    return Kind::Copy;
}

Target pasteTarget(const StageManager& stageManager, const StageRefPtr& stage, QString* problem) {
    const prim_actions::CreateTarget where = prim_clipboard::pasteTarget(stage, stageManager.selectedPaths(stage));
    *problem = where.problem;
    Target target;
    target.parent = where.parent;
    return target;
}

}  // namespace

QString Source::named() const { return paths.size() == 1 ? qs(paths.front().GetName()) : tr("%1 prims").arg(paths.size()); }

Source sourceOf(const QMimeData* mime, const StageManager* stageManager) {
    Source source;
    if (!mime) return source;
    source.origin = prim_clipboard::originFromData(mime->data(QString::fromLatin1(prim_clipboard::kOriginMimeType)));
    if (!source.origin.known()) return source;
    for (const SdfPath& path : source.origin.paths) {
        const bool under = std::any_of(source.origin.paths.begin(), source.origin.paths.end(),
                                       [&path](const SdfPath& other) { return other != path && path.HasPrefix(other); });
        if (!under && !path.IsAbsoluteRootPath() && std::find(source.paths.begin(), source.paths.end(), path) == source.paths.end()) {
            source.paths.push_back(path);
        }
    }
    if (!source.origin.fromThisProcess()) return source;
    source.usd = UsdUtilsStageCache::Get().Find(UsdStageCache::Id::FromLongInt(source.origin.stage));
    if (stageManager) source.stage = stageManager->findByCacheId(source.origin.stage);
    if (source.stage && !source.usd) source.usd = source.stage->usdStage();
    return source;
}

Keys keysFor(Qt::KeyboardModifiers modifiers) {
    const Qt::KeyboardModifiers held = modifiers & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    if (held == Qt::KeyboardModifiers(Qt::AltModifier)) return Keys::Menu;
    if (held == (Qt::ControlModifier | Qt::ShiftModifier)) return Keys::Reference;
#ifdef Q_OS_MACOS
    // Qt calls the Command key Control there.
    if (held == (Qt::AltModifier | Qt::ControlModifier)) return Keys::Reference;
#endif
    return Keys::Copy;
}

Place defaultPlace() {
    const QString value = usdcc::ui::appSettings().value(kPlaceKey, QStringLiteral("world")).toString();
    if (value == QStringLiteral("local")) return Place::Local;
    if (value == QStringLiteral("origin")) return Place::Origin;
    return Place::World;
}

Plan plan(const Source& source, const StageRefPtr& stage, const Target& target, Kind kind, Place place, const SdfPath& onto) {
    Plan result;
    if (!stage) {
        result.refusal = tr("Can't drop here: there's no stage");
        return result;
    }
    if (!source.known() || source.paths.empty()) {
        result.refusal = tr("Can't drop here: the drag doesn't say which prims it holds");
        return result;
    }
    if (!source.origin.fromThisProcess()) {
        result.refusal = tr("Copy and paste to bring prims from another usdcc");
        return result;
    }
    if (!source.usd) {
        result.refusal = tr("Can't drop here: the stage the prims are from is closed");
        return result;
    }
    const UsdStageRefPtr& usd = stage->usdStage();
    if (source.usd == usd) {
        result.refusal = tr("Can't drop here: they are prims of this stage");
        return result;
    }
    for (const SdfPath& path : source.paths) {
        if (!source.usd->GetPrimAtPath(path)) {
            result.refusal = tr("Can't drop here: %1 is gone from %2").arg(qs(path.GetString()), stageName(source.usd));
            return result;
        }
    }
    const SdfLayerHandle editLayer = usd->GetEditTarget().GetLayer();
    if (editLayer && !editLayer->PermissionToEdit()) {
        result.refusal = tr("Can't drop here: the layer %1 can't be edited").arg(qs(editLayer->GetDisplayName()));
        return result;
    }
    const QString why =
        makesPrim(kind) ? prim_actions::whyNotCreateUnder(usd->GetPrimAtPath(target.parent)) : whyNotOnto(usd, onto);
    if (!why.isEmpty()) {
        result.refusal = why;
        return result;
    }
    const QString name = stageName(source.usd);
    const QString what = source.paths.size() == 1 ? tr("\"%1\"").arg(source.named()) : source.named();
    const QString where = parentText(target.parent);

    if (references(kind)) {
        // The source already depends on what the arc would be written in (§5.4).
        if (editLayer) {
            for (const SdfLayerHandle& used : source.usd->GetUsedLayers(/*includeClipLayers=*/false)) {
                if (used == editLayer) {
                    result.refusal = tr("Can't drop here: %1 already uses %2").arg(name, qs(editLayer->GetDisplayName()));
                    return result;
                }
            }
        }
        result.save = saveNeeded(source.usd);
        if (result.save == Save::None) {
            // Found from here, in this stage's own asset environment.
            const std::string asset = mesh_import::assetPathFor(editLayer, sourceFile(source.usd->GetRootLayer()));
            const ArResolverContextBinder binder(usd->GetPathResolverContext());
            const std::string anchored = editLayer ? SdfComputeAssetPathRelativeToLayer(editLayer, asset) : asset;
            if (ArGetResolver().Resolve(anchored).empty()) {
                result.refusal = tr("Can't drop here: %1 isn't found from %2").arg(name, stageName(usd));
                return result;
            }
        }
        const QString saved = result.save == Save::None ? tr("as saved in %1").arg(name) : tr("from %1 (save it first)").arg(name);
        const QString verb = payloads(kind) ? tr("Payload") : tr("Reference");
        if (makesPrim(kind)) {
            result.note = tr("%1 %2 %3 → %4").arg(verb, what, saved, where) + placeText(target, place);
        } else {
            result.note = (payloads(kind) ? tr("Add payload to %1: %2 %3") : tr("Add reference to %1: %2 %3")).arg(qs(onto.GetName()), what, saved);
        }
        if (const QString already = alreadyReference(source); !already.isEmpty()) result.note += QStringLiteral("  (") + already + QLatin1Char(')');
        return result;
    }
    if (kind == Kind::Move) {
        for (const SdfPath& path : source.paths) {
            if (!prim_actions::isEditable(source.usd->GetPrimAtPath(path))) {
                result.refusal = tr("Can't move %1: it can't be edited in %2").arg(qs(path.GetName()), name);
                return result;
            }
        }
        if (!source.stage) {
            result.refusal = tr("Can't move from %1: it isn't a stage of this window").arg(name);
            return result;
        }
        result.note = tr("Move %1 from %2 → %3").arg(what, name, where) + placeText(target, place);
        return result;
    }
    if (!source.stage) {
        result.refusal = tr("Can't copy from %1: it isn't a stage of this window").arg(name);
        return result;
    }
    result.note = (kind == Kind::CopyFlattened ? tr("Copy %1 flattened from %2 → %3") : tr("Copy %1 from %2 → %3")).arg(what, name, where) +
                  placeText(target, place);
    return result;
}

Plan planFor(const Source& source, const StageRefPtr& stage, const Target& target, Qt::KeyboardModifiers modifiers, const SdfPath& onto) {
    const Keys keys = keysFor(modifiers);
    if (keys != Keys::Menu) return plan(source, stage, target, keys == Keys::Reference ? Kind::Reference : Kind::Copy, defaultPlace());
    // The menu comes after the drop, and each of its entries says why it can't apply: only
    // a drag that nothing can be made of is refused.
    Plan menu = plan(source, stage, target, Kind::Copy, defaultPlace());
    if (!menu.ok() && !onto.IsEmpty()) menu = plan(source, stage, target, Kind::ReferenceOnto, defaultPlace(), onto);
    if (!menu.ok()) return menu;
    const QString what = source.paths.size() == 1 ? tr("\"%1\"").arg(source.named()) : source.named();
    menu.note = tr("Choose what to do with %1 from %2 → %3").arg(what, stageName(source.usd), parentText(target.parent));
    menu.save = Save::None;
    return menu;
}

void dropWithKeys(StageManager& stageManager, UndoManager& undo, const Source& source, const StageRefPtr& stage, const Target& target,
                  Qt::KeyboardModifiers modifiers, const SdfPath& onto, const QPoint& globalPos, QWidget* parent) {
    const Keys keys = keysFor(modifiers);
    if (keys == Keys::Menu) {
        showMenu(stageManager, undo, source, stage, target, onto, globalPos, parent);
        return;
    }
    dropInteractively(stageManager, undo, source, stage, target, keys == Keys::Reference ? Kind::Reference : Kind::Copy, defaultPlace(), {},
                      parent);
}

Dropped drop(StageManager& stageManager, UndoManager& undo, const Source& source, const StageRefPtr& stage, const Target& target,
             Kind kind, Place place, const SdfPath& onto) {
    Dropped dropped;
    const Plan planned = plan(source, stage, target, kind, place, onto);
    if (!planned.ok()) {
        dropped.error = planned.refusal;
        return dropped;
    }
    if (planned.save != Save::None) {
        dropped.error = planned.save == Save::SaveAs ? tr("Save %1 before referencing it.").arg(stageName(source.usd))
                                                     : tr("%1 has unsaved changes. Save it before referencing it.").arg(stageName(source.usd));
        return dropped;
    }
    const UsdStageRefPtr& usd = stage->usdStage();
    const QString step = stepName(source, kind, onto);

    if (!makesPrim(kind)) {
        const std::string asset = mesh_import::assetPathFor(usd->GetEditTarget().GetLayer(), sourceFile(source.usd->GetRootLayer()));
        const SdfPath defaultPrim = source.usd->GetRootLayer()->GetDefaultPrimAsPath();
        int added = 0;
        undo.beginEdit(stage, step);
        for (const SdfPath& path : source.paths) {
            if (prim_actions::addArc(undo, stage, onto, payloads(kind) ? ArcInfo::Type::Payload : ArcInfo::Type::Reference, asset,
                                     path == defaultPrim ? SdfPath() : path)) {
                ++added;
            }
        }
        undo.endEdit(stage);
        if (added == 0) {
            dropped.error = tr("Nothing could be added to %1").arg(qs(onto.GetString()));
            return dropped;
        }
        dropped.prims = {onto};
        stageManager.setCurrentStage(stage);
        return dropped;
    }

    {
        const UndoManager::SelectionScope selection(undo, stage);
        if (references(kind)) {
            const std::vector<Arc> arcs = arcsFor(source, stage, target, place);
            undo.beginEdit(stage, step);
            dropped.prims = makeReferences(stage, target, sourceFile(source.usd->GetRootLayer()), arcs, payloads(kind), &dropped.notes);
            undo.endEdit(stage);
            if (dropped.prims.empty()) dropped.error = tr("No prim could be made under %1").arg(parentText(target.parent));
        } else {
            const prim_copy::Snapshot snapshot = prim_copy::copySnapshot(
                source.stage, source.paths, kind == Kind::CopyFlattened ? prim_copy::Form::Flattened : prim_copy::Form::Authored);
            if (!snapshot.ok()) {
                dropped.error = snapshot.error.isEmpty() ? tr("The prims couldn't be read from %1").arg(stageName(source.usd)) : snapshot.error;
                return dropped;
            }
            prim_copy::Options options;
            // At a point: the origin's placement, moved there (§8.1).
            options.place = target.point ? Place::Origin : place;
            options.description = step;
            undo.beginEdit(stage, step);
            const prim_copy::Copied copied = prim_copy::copyPrims(undo, stage, snapshot, target.parent, options);
            if (copied.ok()) {
                dropped.prims = copied.prims;
                for (const QString& note : copied.notes) dropped.notes << note;
                std::vector<TfToken> names;
                for (const SdfPath& path : copied.prims) {
                    names.push_back(path.GetNameToken());
                    // The first one stands at its parent's origin and goes to the point; the
                    // others are moved as far, so they keep their places from it.
                    if (target.point && !file_drop::moveTo(usd->GetPrimAtPath(path), *target.point, stage->timeCode())) {
                        dropped.notes << tr("%1 couldn't be placed at the drop point").arg(qs(path.GetString()));
                    }
                }
                prim_actions::orderChildren(usd, target.parent, names, target.row);
            } else {
                dropped.error = copied.error;
            }
            undo.endEdit(stage);
        }
        if (!dropped.ok()) return dropped;
        // Inside the scope: the new selection is part of the step (§9).
        stageManager.setCurrentStage(stage);
        stageManager.setSelectedPaths(stage, dropped.prims);
    }

    if (kind == Kind::Move) {
        // The source's own step, on its own stack (§9).
        const QString cut = source.paths.size() == 1 ? tr("Cut %1").arg(qs(source.paths.front().GetName()))
                                                     : tr("Cut %1 Prims").arg(source.paths.size());
        const QString why = prim_actions::deletePrims(undo, source.stage, source.paths, prim_actions::DeleteMode::Deactivate, cut);
        if (why.isEmpty()) {
            dropped.moved = tr("Moved %1 to %2").arg(source.named(), stageName(usd));
        } else {
            dropped.notes << tr("They were copied, and stay in %1: %2").arg(stageName(source.usd), why);
        }
    }
    return dropped;
}

bool saveSource(StageManager& stageManager, Source* source, Save save, const QString& file, QString* error) {
    if (save == Save::None) return true;
    if (!source->stage) {
        if (error) *error = tr("%1 isn't a stage of this window").arg(stageName(source->usd));
        return false;
    }
    if (save == Save::Save) return layer_actions::saveAll(source->stage, error);
    const StageRefPtr saved = saveStageAsAndSwitch(stageManager, source->stage, file.toStdString(), error);
    if (!saved) return false;
    // Another stage stands in its place: the first one has closed.
    source->stage = saved;
    source->usd = saved->usdStage();
    source->origin = prim_clipboard::originFor(source->usd, source->paths);
    return true;
}

void dropInteractively(StageManager& stageManager, UndoManager& undo, Source source, const StageRefPtr& stage, const Target& target,
                       Kind kind, Place place, const SdfPath& onto, QWidget* parent) {
    const Plan planned = plan(source, stage, target, kind, place, onto);
    if (!planned.ok()) {
        USDCC_LOG_WARNING("usdcc.stage", "{}", planned.refusal.toStdString());
        return;
    }
    if (planned.save != Save::None) {
        // The one question a drop can raise (§5.2).
        const QString name = stageName(source.usd);
        QMessageBox box(parent);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(tr("Reference"));
        box.setText(planned.save == Save::SaveAs ? tr("Save %1 before referencing it.").arg(name)
                                                 : tr("%1 has unsaved changes. Save it before referencing it.").arg(name));
        QPushButton* save =
            box.addButton(planned.save == Save::SaveAs ? tr("Save As...") : tr("Save and Reference"), QMessageBox::AcceptRole);
        box.addButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() != save) return;
        if (planned.save == Save::SaveAs) {
            const StageRefPtr saved = source.stage ? saveStageAsInteractively(stageManager, source.stage, parent) : StageRefPtr();
            if (!saved) return;
            source.stage = saved;
            source.usd = saved->usdStage();
            source.origin = prim_clipboard::originFor(source.usd, source.paths);
        } else {
            QString error;
            if (!saveSource(stageManager, &source, Save::Save, QString(), &error)) {
                toast(core::ToastKind::Warning, tr("%1 wasn't saved").arg(name), {error});
                return;
            }
        }
    }
    const Dropped dropped = drop(stageManager, undo, source, stage, target, kind, place, onto);
    if (!dropped.ok()) {
        toast(core::ToastKind::Warning, tr("Nothing was dropped"), QStringList{dropped.error} + dropped.notes);
        return;
    }
    if (!dropped.moved.isEmpty()) {
        toast(core::ToastKind::Success, dropped.moved,
              QStringList{tr("Undo in each stage: the paste here, the cut in %1.").arg(stageName(source.usd))} + dropped.notes);
    } else if (!dropped.notes.isEmpty()) {
        toast(core::ToastKind::Warning, stepName(source, kind, onto), dropped.notes);
    }
}

Choices choices(const Source& source, const StageRefPtr& stage, const Target& target, const SdfPath& onto, Place place) {
    Choices result;
    if (!stage || !source.known()) return result;
    const QString what = source.paths.size() == 1 ? tr("\"%1\"").arg(source.named()) : source.named();
    const QString from = stageName(source.usd);
    result.title = onto.IsEmpty() ? tr("Drop %1 from %2 in %3").arg(what, from, parentText(target.parent))
                                  : tr("Drop %1 from %2 on %3").arg(what, from, qs(onto.GetString()));
    result.places = !target.point;
    const QString child = target.parent.IsAbsoluteRootPath()          ? tr("at the root")
                          : (onto.IsEmpty() || onto == target.parent) ? tr("as child")
                                                                      : tr("under %1").arg(qs(target.parent.GetName()));
    const QString already = alreadyReference(source);
    auto add = [&](Kind kind, const QString& label) {
        const Plan planned = plan(source, stage, target, kind, place, onto);
        Choice choice;
        choice.kind = kind;
        choice.label = label;
        choice.enabled = planned.ok();
        choice.tip = planned.refusal;
        if (planned.ok() && references(kind)) {
            if (planned.save != Save::None) choice.label += tr(" (save %1 first)").arg(from);
            choice.tip = already;
        }
        result.entries.push_back(choice);
        return &result.entries.back();
    };
    add(Kind::Copy, tr("Copy %1").arg(child))->plain = true;
    add(Kind::CopyFlattened, tr("Copy flattened %1").arg(child));
    add(Kind::Reference, tr("Reference %1").arg(child))->separated = true;
    add(Kind::Payload, tr("Payload %1").arg(child));
    if (!onto.IsEmpty()) {
        add(Kind::ReferenceOnto, tr("Add reference to %1").arg(qs(onto.GetName())));
        add(Kind::PayloadOnto, tr("Add payload to %1").arg(qs(onto.GetName())));
    }
    add(Kind::Move, tr("Move here"))->separated = true;
    return result;
}

void showMenu(StageManager& stageManager, UndoManager& undo, const Source& source, const StageRefPtr& stage, const Target& target,
              const SdfPath& onto, const QPoint& globalPos, QWidget* parent) {
    auto* menu = new DropMenu(parent);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setToolTipsVisible(true);
    const auto chosen = std::make_shared<Place>(defaultPlace());
    const Choices all = choices(source, stage, target, onto, *chosen);
    menu->addAction(all.title)->setEnabled(false);
    for (const Choice& choice : all.entries) {
        if (choice.separated) menu->addSeparator();
        const Kind kind = choice.kind;
        QAction* action = menu->addAction(choice.label, menu, [&stageManager, &undo, source, stage, target, onto, kind, chosen, parent]() {
            dropInteractively(stageManager, undo, source, stage, target, kind, *chosen, onto, parent);
        });
        action->setEnabled(choice.enabled);
        action->setToolTip(choice.tip);
        if (choice.plain) {
            QFont bold = action->font();
            bold.setBold(true);
            action->setFont(bold);
        }
    }
    if (all.places) {
        menu->addSeparator();
        addPlaces(menu, chosen, /*staysOpen=*/true);
    }
    menu->popup(globalPos);
}

QString whyNotPasteSpecial(Special special, const StageManager& stageManager, const StageRefPtr& stage) {
    if (!stage) return tr("There's no stage");
    if (!prim_clipboard::canPaste()) return tr("The clipboard holds no prims");
    const Source source = clipboardSource(stageManager);
    if (!source.known() || source.paths.empty()) return tr("The clipboard doesn't say which stage its prims are from");
    if (source.origin.cut) return tr("They were cut: their stage no longer has them");
    QString problem;
    const Target target = pasteTarget(stageManager, stage, &problem);
    if (!problem.isEmpty()) return problem;
    if (!source.usd) {
        if (special == Special::Flattened) return tr("The stage they were copied from isn't open here");
        return source.origin.savedFile ? QString() : tr("They were copied from a stage that was never saved");
    }
    if (source.usd == stage->usdStage() && special != Special::Flattened) {
        return tr("They are prims of this stage: a reference to its own file would need itself");
    }
    if (source.usd == stage->usdStage()) return {};
    return plan(source, stage, target, kindOf(special), Place::World).refusal;
}

Dropped pasteSpecial(Special special, StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage, Place place) {
    Dropped dropped;
    dropped.error = whyNotPasteSpecial(special, stageManager, stage);
    if (!dropped.ok()) return dropped;
    const Source source = clipboardSource(stageManager);
    QString problem;
    const Target target = pasteTarget(stageManager, stage, &problem);
    if (source.usd && source.usd != stage->usdStage()) return drop(stageManager, undo, source, stage, target, kindOf(special), place);

    if (special == Special::Flattened) {
        // Back into the stage they were copied from: a flattened copy beside them.
        const prim_copy::Snapshot snapshot = prim_copy::copySnapshot(source.stage ? source.stage : stage, source.paths, prim_copy::Form::Flattened);
        if (!snapshot.ok()) {
            dropped.error = snapshot.error;
            return dropped;
        }
        prim_copy::Options options;
        options.place = place;
        const prim_copy::Copied copied = prim_copy::copyPrims(undo, stage, snapshot, target.parent, options);
        dropped.error = copied.error;
        dropped.prims = copied.prims;
        for (const QString& note : copied.notes) dropped.notes << note;
        return dropped;
    }
    // Copied in another usdcc, or from a stage that has closed: the file is all there is, so
    // the prims keep their own transforms.
    const SdfLayerRefPtr layer = SdfLayer::FindOrOpen(source.origin.rootLayer);
    if (!layer) {
        dropped.error = tr("%1 can't be opened").arg(source.origin.stageName());
        return dropped;
    }
    std::vector<Arc> arcs;
    for (const SdfPath& path : source.paths) {
        Arc arc;
        arc.name = path.GetName();
        arc.prim = path == layer->GetDefaultPrimAsPath() ? SdfPath() : path;
        arcs.push_back(arc);
    }
    const bool payload = special == Special::Payload;
    const QString what = source.paths.size() == 1 ? qs(source.paths.front().GetName()) : tr("%1 Prims").arg(source.paths.size());
    {
        const UndoManager::SelectionScope selection(undo, stage);
        undo.beginEdit(stage, (payload ? tr("Payload %1 from %2") : tr("Reference %1 from %2")).arg(what, source.origin.stageName()));
        dropped.prims = makeReferences(stage, target, sourceFile(layer), arcs, payload, &dropped.notes);
        undo.endEdit(stage);
        if (!dropped.prims.empty()) stageManager.setSelectedPaths(stage, dropped.prims);
    }
    if (dropped.prims.empty()) dropped.error = tr("No prim could be made under %1").arg(parentText(target.parent));
    return dropped;
}

void addPasteSpecialMenu(QMenu* menu, UndoManager* undo, StageManager* stageManager, std::function<StageRefPtr()> stage,
                         QWidget* dialogParent) {
    if (!undo || !stageManager) return;
    QMenu* special = menu->addMenu(tr("Paste Special"));
    special->setToolTipsVisible(true);
    // What Place has checked is how the next entry pastes; then it's the setting's again.
    const auto chosen = std::make_shared<Place>(defaultPlace());
    struct Entry {
        Special special;
        QString label;
    };
    const Entry entries[] = {{Special::Flattened, tr("Paste Flattened")},
                             {Special::Reference, tr("Paste as Reference")},
                             {Special::Payload, tr("Paste as Payload")}};
    std::vector<std::pair<Special, QAction*>> actions;
    for (const Entry& entry : entries) {
        const Special which = entry.special;
        QAction* action = special->addAction(entry.label, special, [undo, stageManager, stage, dialogParent, chosen, which]() {
            const StageRefPtr current = stage();
            const Place place = std::exchange(*chosen, defaultPlace());
            const Source source = clipboardSource(*stageManager);
            if (current && source.usd && source.usd != current->usdStage()) {
                // The source is open here: as a drop, with its question to save first.
                QString problem;
                const Target target = pasteTarget(*stageManager, current, &problem);
                dropInteractively(*stageManager, *undo, source, current, target, kindOf(which), place, {}, dialogParent);
                return;
            }
            const Dropped dropped = pasteSpecial(which, *stageManager, *undo, current, place);
            if (!dropped.ok()) {
                toast(core::ToastKind::Warning, tr("Nothing was pasted"), QStringList{dropped.error} + dropped.notes);
            } else if (!dropped.notes.isEmpty()) {
                toast(core::ToastKind::Warning, tr("Pasted"), dropped.notes);
            }
        });
        actions.push_back({which, action});
    }
    special->addSeparator();
    QMenu* places = special->addMenu(tr("Place"));
    QObject::connect(special, &QMenu::aboutToShow, special, [actions, stageManager, stage, places, chosen]() {
        const StageRefPtr current = stage();
        for (const auto& [which, action] : actions) {
            const QString why = whyNotPasteSpecial(which, *stageManager, current);
            action->setEnabled(why.isEmpty());
            action->setToolTip(why);
        }
        places->clear();
        addPlaces(places, chosen, /*staysOpen=*/false);
    });
}

}  // namespace usdcc::usd::prim_drop
