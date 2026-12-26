#include "usdcc/usd/flatten_actions.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/asset_picker.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/variant_flatten.h"

#include <pxr/base/tf/errorMark.h>
#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/copyUtils.h>
#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/layerUtils.h>
#include <pxr/usd/sdf/listOp.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/property.h>
#include <pxr/usd/usd/variantSets.h>

#include <QAction>
#include <QCoreApplication>
#include <QFileInfo>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QStringList>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd::flatten_actions {

const char* const kLocalScope = "__Flattened";

namespace {

using usdcc::core::qs;

QString tr(const char* text, const char* disambiguation = nullptr, int n = -1) {
    return QCoreApplication::translate("usdcc::usd::flatten_actions", text, disambiguation, n);
}

// Above this much text, Make Local suggests a .usdc edit target
// (docs/in-progress/COPY_AND_FLATTEN.md §5.1). A setting, in megabytes.
const char* const kLargeKey = "flatten/largeMegabytes";
constexpr int kLargeMegabytes = 20;

QString bytesText(qint64 bytes) { return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat); }

bool isFileArc(const ArcInfo& arc) {
    return (arc.type == ArcInfo::Type::Reference || arc.type == ArcInfo::Type::Payload) && !arc.assetPath.empty();
}

QString fileName(const ArcInfo& arc) {
    const QString path = qs(arc.assetPath);
    return path.section(QLatin1Char('/'), -1);
}

bool hasVariants(const UsdPrim& prim) {
    for (const std::string& name : prim.GetVariantSets().GetNames()) {
        if (!prim.GetVariantSet(name).GetVariantNames().empty()) return true;
    }
    return false;
}

// The prim an arc is composed at, alone on a stage.
const SdfPath& alonePath() {
    static const SdfPath path("/Local");
    return path;
}

// A stage that holds nothing but `arc`, on a prim of its own, with the variants the prim
// at `path` and the prims below it select in `stage`. Its root layer has the edit target
// layer's frame rate, so that the file's time is scaled as it is there.
UsdStageRefPtr arcAlone(const UsdStageRefPtr& stage, const SdfPath& path, const ArcInfo& arc) {
    const SdfLayerHandle target = stage->GetEditTarget().GetLayer();
    const SdfLayerRefPtr root = SdfLayer::CreateAnonymous("make-local.usda");
    for (const TfToken& field : {SdfFieldKeys->TimeCodesPerSecond, SdfFieldKeys->FramesPerSecond}) {
        if (target->HasField(SdfPath::AbsoluteRootPath(), field)) {
            root->SetField(SdfPath::AbsoluteRootPath(), field, target->GetField(SdfPath::AbsoluteRootPath(), field));
        }
    }
    const SdfPrimSpecHandle spec = SdfCreatePrimInLayer(root, alonePath());
    if (!spec) return nullptr;
    spec->GetReferenceList().Prepend(SdfReference(SdfComputeAssetPathRelativeToLayer(target, arc.assetPath), arc.primPath));
    const UsdStageRefPtr alone = UsdStage::Open(root, SdfLayerHandle(), stage->GetPathResolverContext(), UsdStage::LoadAll);
    if (!alone) return nullptr;

    // Top down: a selection can bring the prims the next ones are made on.
    const UsdPrim real = stage->GetPrimAtPath(path);
    if (!real) return alone;
    for (const UsdPrim& each : UsdPrimRange(real, UsdPrimAllPrimsPredicate)) {
        const SdfPath there = each.GetPath().ReplacePrefix(path, alonePath());
        const UsdPrim brought = alone->GetPrimAtPath(there);
        if (!brought) continue;
        const UsdVariantSets sets = brought.GetVariantSets();
        for (const auto& [set, variant] : each.GetVariantSets().GetAllVariantSelections()) {
            if (!sets.HasVariantSet(set) || sets.GetVariantSelection(set) == variant) continue;
            if (const SdfPrimSpecHandle over = SdfCreatePrimInLayer(root, there)) over->SetVariantSelection(set, variant);
        }
    }
    return alone;
}

int primSpecs(const SdfLayerRefPtr& layer, const SdfPath& root) {
    int count = 0;
    layer->Traverse(root, [&](const SdfPath& path) {
        if (path.IsPrimPath() && !path.ContainsPrimVariantSelection()) ++count;
    });
    return count;
}

// A name under the scope for what the prim at `path` gets: "World_Chair", the next free
// one when it's taken.
SdfPath freeLocalPath(const SdfLayerHandle& layer, const SdfPath& path) {
    std::string name = path.GetString().substr(1);
    std::replace(name.begin(), name.end(), '/', '_');
    const SdfPath scope = SdfPath::AbsoluteRootPath().AppendChild(TfToken(kLocalScope));
    SdfPath free = scope.AppendChild(TfToken(name));
    for (int i = 1; layer->HasSpec(free); ++i) free = scope.AppendChild(TfToken(name + "_" + std::to_string(i)));
    return free;
}

// --- Flatten Variant Set ------------------------------------------------------------------

bool isChildrenField(const TfToken& field) {
    return field == SdfChildrenKeys->PrimChildren || field == SdfChildrenKeys->PropertyChildren ||
           field == SdfChildrenKeys->VariantSetChildren || field == SdfChildrenKeys->VariantChildren ||
           field == SdfChildrenKeys->ConnectionChildren || field == SdfChildrenKeys->RelationshipTargetChildren ||
           field == SdfChildrenKeys->MapperChildren || field == SdfChildrenKeys->MapperArgChildren ||
           field == SdfChildrenKeys->ExpressionChildren;
}

bool isValueField(const TfToken& field) {
    return field == SdfFieldKeys->Default || field == SdfFieldKeys->TimeSamples || field == SdfFieldKeys->Spline;
}

bool isPropertyKind(const TfToken& field) {
    return field == SdfFieldKeys->TypeName || field == SdfFieldKeys->Variability || field == SdfFieldKeys->Custom;
}

// Moves what a variant says into the prim it belongs to, in one layer.
struct Baker {
    UsdStageRefPtr stage;
    SdfLayerHandle layer;

    // Whether `field` of the spec at `source` is what the stage shows: no stronger spec
    // has it. An attribute's default and samples count as one. True for a spec that isn't
    // composed (inside a variant that isn't selected), which nothing can be said about.
    bool shows(const SdfPath& source, const TfToken& field) const {
        const SdfPath scene = source.StripAllVariantSelections();
        const auto has = [&field](const SdfSpecHandle& spec) {
            if (!isValueField(field)) return spec->GetLayer()->HasField(spec->GetPath(), field);
            return spec->GetLayer()->HasField(spec->GetPath(), SdfFieldKeys->Default) ||
                   spec->GetLayer()->HasField(spec->GetPath(), SdfFieldKeys->TimeSamples) ||
                   spec->GetLayer()->HasField(spec->GetPath(), SdfFieldKeys->Spline);
        };
        std::vector<SdfSpecHandle> stack;
        if (scene.IsPropertyPath()) {
            const UsdProperty property = stage->GetPropertyAtPath(scene);
            if (!property) return true;
            for (const SdfPropertySpecHandle& spec : property.GetPropertyStack()) stack.push_back(spec);
        } else {
            const UsdPrim prim = stage->GetPrimAtPath(scene);
            if (!prim) return true;
            for (const SdfPrimSpecHandle& spec : prim.GetPrimStack()) stack.push_back(spec);
        }
        const auto same = [this, &source](const SdfSpecHandle& spec) { return spec->GetLayer() == layer && spec->GetPath() == source; };
        if (std::none_of(stack.begin(), stack.end(), same)) return true;
        for (const SdfSpecHandle& spec : stack) {
            if (has(spec)) return same(spec);
        }
        return true;
    }

    // The fields of the spec at `source` to write into the one at `target`, which is new
    // when `created`. Decided for all of them before any is written.
    std::vector<TfToken> fieldsToWrite(const SdfPath& source, const SdfPath& target, bool created) const {
        std::vector<TfToken> fields;
        const bool property = source.IsPropertyPath();
        const bool hasValue = !created && (layer->HasField(target, SdfFieldKeys->Default) || layer->HasField(target, SdfFieldKeys->TimeSamples) ||
                                           layer->HasField(target, SdfFieldKeys->Spline));
        for (const TfToken& field : layer->ListFields(source)) {
            if (isChildrenField(field) || field == SdfFieldKeys->VariantSetNames || field == SdfFieldKeys->VariantSelection) continue;
            if (!property && field == SdfFieldKeys->Specifier) {
                // A definition in the variant makes the prim one.
                const SdfSpecifier mine = layer->GetFieldAs<SdfSpecifier>(source, field, SdfSpecifierOver);
                const SdfSpecifier theirs = layer->GetFieldAs<SdfSpecifier>(target, field, SdfSpecifierOver);
                if (created || (theirs == SdfSpecifierOver && mine != SdfSpecifierOver)) fields.push_back(field);
                continue;
            }
            if (property && isPropertyKind(field)) {
                if (created) fields.push_back(field);
                continue;
            }
            if (isValueField(field) ? hasValue : (!created && layer->HasField(target, field))) continue;
            if (shows(source, field)) fields.push_back(field);
        }
        return fields;
    }

    void writeFields(const SdfPath& source, const SdfPath& target, const std::vector<TfToken>& fields) const {
        for (const TfToken& field : fields) layer->SetField(target, field, layer->GetField(source, field));
    }

    bool merge(const SdfPath& source, const SdfPath& target, bool created) const {
        writeFields(source, target, fieldsToWrite(source, target, created));

        // The selections and set names a variant holds are for the sets nested in it.
        SdfVariantSelectionMap selections;
        if (layer->HasField(source, SdfFieldKeys->VariantSelection, &selections)) {
            SdfVariantSelectionMap have;
            layer->HasField(target, SdfFieldKeys->VariantSelection, &have);
            bool added = false;
            for (const auto& [set, variant] : selections) added = have.emplace(set, variant).second || added;
            if (added) layer->SetField(target, SdfFieldKeys->VariantSelection, VtValue(have));
        }

        for (const TfToken& name : layer->GetFieldAs<std::vector<TfToken>>(source, SdfChildrenKeys->PropertyChildren)) {
            const SdfPath from = source.AppendProperty(name);
            const SdfPath to = target.AppendProperty(name);
            if (layer->HasSpec(to)) {
                writeFields(from, to, fieldsToWrite(from, to, false));
                continue;
            }
            const std::vector<TfToken> fields = fieldsToWrite(from, to, true);
            const auto wanted = [&fields](const TfToken& field) { return std::find(fields.begin(), fields.end(), field) != fields.end(); };
            // Nothing of it shows: something stronger says all of it.
            if (std::all_of(fields.begin(), fields.end(), isPropertyKind) && layer->ListFields(from).size() > fields.size()) continue;
            const auto value = [&wanted](SdfSpecType, const TfToken& field, const SdfLayerHandle&, const SdfPath&, bool inSource,
                                         const SdfLayerHandle&, const SdfPath&, bool, std::optional<VtValue>*) {
                return inSource && wanted(field);
            };
            const auto children = [&wanted](const TfToken& field, const SdfLayerHandle&, const SdfPath&, bool inSource, const SdfLayerHandle&,
                                            const SdfPath&, bool, std::optional<VtValue>*, std::optional<VtValue>*) {
                if (!inSource) return false;
                if (field == SdfChildrenKeys->RelationshipTargetChildren) return wanted(SdfFieldKeys->TargetPaths);
                if (field == SdfChildrenKeys->ConnectionChildren) return wanted(SdfFieldKeys->ConnectionPaths);
                return true;
            };
            if (!SdfCopySpec(layer, from, layer, to, value, children)) return false;
        }

        std::vector<TfToken> made;
        for (const TfToken& name : layer->GetFieldAs<std::vector<TfToken>>(source, SdfChildrenKeys->PrimChildren)) {
            const SdfPath from = source.AppendChild(name);
            const SdfPath to = target.AppendChild(name);
            const bool isNew = !layer->HasSpec(to);
            if (isNew && !SdfCreatePrimInLayer(layer, to)) return false;
            if (isNew) made.push_back(name);
            if (!merge(from, to, isNew)) return false;
        }
        if (!made.empty() && !target.ContainsPrimVariantSelection()) orderAsShown(target);

        // A set nested in the variant becomes a set of the prim.
        std::vector<std::string> nested;
        for (const TfToken& set : layer->GetFieldAs<std::vector<TfToken>>(source, SdfChildrenKeys->VariantSetChildren)) {
            nested.push_back(set.GetString());
            const SdfPath sets = source.AppendVariantSelection(set.GetString(), std::string());
            for (const TfToken& variant : layer->GetFieldAs<std::vector<TfToken>>(sets, SdfChildrenKeys->VariantChildren)) {
                const SdfPath from = source.AppendVariantSelection(set.GetString(), variant.GetString());
                const SdfPath to = target.AppendVariantSelection(set.GetString(), variant.GetString());
                const bool isNew = !layer->HasSpec(to);
                if (isNew && !SdfCreatePrimInLayer(layer, to)) return false;
                if (!merge(from, to, isNew)) return false;
            }
        }
        SdfStringListOp fromNames;
        if (layer->HasField(source, SdfFieldKeys->VariantSetNames, &fromNames)) {
            std::vector<std::string> listed;
            fromNames.ApplyOperations(&listed);
            for (const std::string& name : listed) {
                if (std::find(nested.begin(), nested.end(), name) == nested.end()) nested.push_back(name);
            }
        }
        if (!nested.empty()) {
            SdfStringListOp names;
            layer->HasField(target, SdfFieldKeys->VariantSetNames, &names);
            std::vector<std::string> have;
            names.ApplyOperations(&have);
            std::vector<std::string> items = names.IsExplicit() ? names.GetExplicitItems() : names.GetAppendedItems();
            bool added = false;
            for (const std::string& name : nested) {
                if (std::find(have.begin(), have.end(), name) != have.end()) continue;
                items.push_back(name);
                added = true;
            }
            if (added) {
                if (names.IsExplicit()) {
                    names.SetExplicitItems(items);
                } else {
                    names.SetAppendedItems(items);
                }
                layer->SetField(target, SdfFieldKeys->VariantSetNames, VtValue(names));
            }
        }
        return true;
    }

    // The prim's children in this layer in the order the stage shows them: a child the
    // variant held came before the prim's own, and comes behind them once it is the prim's.
    void orderAsShown(const SdfPath& target) const {
        const UsdPrim prim = stage->GetPrimAtPath(target);
        if (!prim) return;
        const TfTokenVector shown = prim.GetAllChildrenNames();
        std::vector<TfToken> names = layer->GetFieldAs<std::vector<TfToken>>(target, SdfChildrenKeys->PrimChildren);
        const auto place = [&shown](const TfToken& name) { return std::find(shown.begin(), shown.end(), name) - shown.begin(); };
        std::stable_sort(names.begin(), names.end(), [&place](const TfToken& a, const TfToken& b) { return place(a) < place(b); });
        layer->SetField(target, SdfChildrenKeys->PrimChildren, VtValue(names));
    }
};

}  // namespace

// --- Make Local ---------------------------------------------------------------------------

QString whyNotMakeLocal(const StageRefPtr& stage, const SdfPath& path, const ArcInfo& arc) {
    if (arc.type != ArcInfo::Type::Reference && arc.type != ArcInfo::Type::Payload) {
        return tr("Only a reference or a payload can be made local");
    }
    if (arc.assetPath.empty()) return tr("It's in this file already");
    if (arc.nested) return tr("It comes from inside another arc");
    if (!arc.editable) return tr("It's written in another layer: %1").arg(qs(arc.layerName));
    if (!stage || !prim_actions::isEditable(stage->usdStage()->GetPrimAtPath(path))) return tr("The prim can't be edited here");
    if (arc.missing) return tr("The file can't be found");
    if (arc.resolving) return tr("The file hasn't arrived yet");
    return {};
}

int variantPrimsBroughtIn(const StageRefPtr& stage, const SdfPath& path, const ArcInfo& arc) {
    if (!stage || !isFileArc(arc)) return 0;
    const UsdStageRefPtr alone = arcAlone(stage->usdStage(), path, arc);
    const UsdPrim prim = alone ? alone->GetPrimAtPath(alonePath()) : UsdPrim();
    if (!prim) return 0;
    int count = 0;
    for (const UsdPrim& each : UsdPrimRange(prim, UsdPrimAllPrimsPredicate)) count += hasVariants(each) ? 1 : 0;
    return count;
}

LocalContent localContent(const StageRefPtr& stage, const SdfPath& path, const ArcInfo& arc, const LocalOptions& options) {
    LocalContent content;
    content.error = whyNotMakeLocal(stage, path, arc);
    if (!content.error.isEmpty()) return content;
    const UsdStageRefPtr usdStage = stage->usdStage();
    const UsdStageRefPtr alone = arcAlone(usdStage, path, arc);
    const UsdPrim prim = alone ? alone->GetPrimAtPath(alonePath()) : UsdPrim();
    if (!prim || !prim.HasAuthoredReferences() || prim.GetPrimStack().size() < 2) {
        content.error = tr("%1 brings nothing in").arg(fileName(arc));
        return content;
    }
    variant_flatten::Options flatten;
    flatten.keepVariants = options.keepVariants;
    flatten.progress = options.progress;
    const variant_flatten::Flattened flat = variant_flatten::flattenPrim(alone, alonePath(), flatten);
    content.cancelled = flat.cancelled;
    content.error = flat.error;
    if (!flat.ok()) return content;

    const SdfLayerHandle target = usdStage->GetEditTarget().GetLayer();
    const QString real = qs(target->GetRealPath());
    if (!real.isEmpty()) variant_flatten::writeAssetPathsFor(flat.layer, QFileInfo(real).absolutePath());
    content.layer = flat.layer;
    content.prim = alonePath();
    content.prims = primSpecs(flat.layer, alonePath());
    content.variantSets = flat.variantSets;
    content.plainInstances = flat.plainInstances;
    std::string text;
    flat.layer->ExportToString(&text);
    content.bytes = qint64(text.size());
    return content;
}

bool makeLocal(UndoManager& undo, const StageRefPtr& stage, const SdfPath& path, const ArcInfo& arc, const LocalContent& content,
               SdfPath* localPrim) {
    if (!whyNotMakeLocal(stage, path, arc).isEmpty() || !content.ok() || !content.layer->HasSpec(content.prim)) return false;
    const UsdStageRefPtr usdStage = stage->usdStage();
    const SdfLayerHandle layer = usdStage->GetEditTarget().GetLayer();
    SdfPath made;
    const QString description = tr("Make %1 Local on %2").arg(tr(arcTypeName(arc.type)), qs(path.GetName()));
    const bool ok = undo.apply(stage, description, [&]() {
        const SdfChangeBlock block;
        const SdfPath scope = SdfPath::AbsoluteRootPath().AppendChild(TfToken(kLocalScope));
        if (!layer->HasSpec(scope) && !SdfPrimSpec::New(SdfLayerHandle(layer), kLocalScope, SdfSpecifierClass)) return false;
        made = freeLocalPath(layer, path);
        if (!SdfCreatePrimInLayer(layer, made) || !SdfCopySpec(content.layer, content.prim, layer, made)) return false;
        // It keeps the file's specifier, which defines a prim that is only an over. Under a class
        // it isn't drawn at its own path either way.
        return prim_actions::pointArcInside(usdStage, path, arc, made);
    });
    if (ok && localPrim) *localPrim = made;
    return ok;
}

bool makeLocalAsking(UndoManager& undo, const StageRefPtr& stage, const SdfPath& path, const ArcInfo& arc, QWidget* dialogParent) {
    if (!whyNotMakeLocal(stage, path, arc).isEmpty()) return false;
    const QString kind = tr(arcTypeName(arc.type)).toLower();
    LocalOptions options;
    const int withSets = variantPrimsBroughtIn(stage, path, arc);
    if (withSets > 0) {
        QMessageBox ask(QMessageBox::Question, tr("Make Local"),
                        tr("%1 brings variant sets on %n prim(s). Keep them switchable?", nullptr, withSets).arg(fileName(arc)),
                        QMessageBox::Cancel, dialogParent);
        ask.setInformativeText(tr("Kept, every variant is written. Baked, only what is selected now."));
        QPushButton* keep = ask.addButton(tr("Keep Variants"), QMessageBox::AcceptRole);
        QPushButton* bake = ask.addButton(tr("Bake Selection"), QMessageBox::AcceptRole);
        ask.setDefaultButton(keep);
        ask.exec();
        if (ask.clickedButton() != keep && ask.clickedButton() != bake) return false;
        options.keepVariants = ask.clickedButton() == keep;
    }

    QProgressDialog progress(tr("Composing what %1 brings in...").arg(fileName(arc)), tr("Cancel"), 0, 0, dialogParent);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(500);
    options.progress = [&progress](int done, int total) {
        progress.setMaximum(total);
        progress.setValue(done);
        QCoreApplication::processEvents();
        return !progress.wasCanceled();
    };
    const LocalContent content = localContent(stage, path, arc, options);
    progress.reset();
    if (content.cancelled) return false;
    if (!content.ok()) {
        QMessageBox::warning(dialogParent, tr("Make Local"), content.error);
        return false;
    }

    const SdfLayerHandle layer = stage->usdStage()->GetEditTarget().GetLayer();
    const QString layerName = qs(layer->GetDisplayName());
    QMessageBox confirm(QMessageBox::Question, tr("Make Local"),
                        tr("Make the %1 to %2 local on %3?").arg(kind, fileName(arc), qs(path.GetName())),
                        QMessageBox::Cancel, dialogParent);
    QString details = tr("%n prim(s), about %1, are written into %2. The prim no longer needs the file.", nullptr, content.prims)
                          .arg(bytesText(content.bytes), layerName);
    const qint64 large = qint64(usdcc::ui::appSettings().value(kLargeKey, kLargeMegabytes).toInt()) * 1024 * 1024;
    if (content.bytes > large && layer->GetFileExtension() == "usda") {
        details += QLatin1Char('\n') + tr("That is a lot for a text layer: an edit target that is a .usdc holds it better.");
    }
    if (content.plainInstances > 0) {
        details += QLatin1Char('\n') + tr("%n instance(s) in it become plain prims.", nullptr, content.plainInstances);
    }
    confirm.setInformativeText(details);
    QPushButton* go = confirm.addButton(tr("Make Local"), QMessageBox::AcceptRole);
    confirm.setDefaultButton(go);
    confirm.exec();
    if (confirm.clickedButton() != go) return false;
    return makeLocal(undo, stage, path, arc, content);
}

QAction* addMakeLocalEntry(QMenu* menu, QObject* context, UndoManager* undo, const StageRefPtr& stage, const SdfPath& path,
                           const ArcInfo& arc, QWidget* dialogParent) {
    if (!isFileArc(arc)) return nullptr;
    QAction* action = menu->addAction(tr("Make Local..."), context, [context, undo, stage, path, arc, dialogParent]() {
        // Queued: it rebuilds what shows the arc, this menu's button included.
        QMetaObject::invokeMethod(
            context,
            [undo, stage, path, arc, dialogParent]() {
                if (undo) makeLocalAsking(*undo, stage, path, arc, dialogParent);
            },
            Qt::QueuedConnection);
    });
    action->setObjectName(QStringLiteral("makeLocal"));
    const QString why = undo ? whyNotMakeLocal(stage, path, arc) : tr("There's no undo here");
    action->setEnabled(why.isEmpty());
    if (!why.isEmpty()) {
        action->setToolTip(why);
        menu->setToolTipsVisible(true);
    }
    return action;
}

// --- Flatten Variant Set ------------------------------------------------------------------

QString whyNotFlattenVariantSet(const StageRefPtr& stage, const SdfPath& path, const std::string& set) {
    const UsdPrim prim = stage ? stage->usdStage()->GetPrimAtPath(path) : UsdPrim();
    if (!prim || !prim_actions::isEditable(prim)) return tr("The prim can't be edited here");
    const UsdEditTarget target = stage->usdStage()->GetEditTarget();
    if (!target.GetMapFunction().IsIdentity()) return tr("The edit target is inside a variant");
    const SdfLayerHandle layer = target.GetLayer();
    if (!layer->HasSpec(path.AppendVariantSelection(set, std::string()))) {
        return tr("The set isn't written in %1").arg(qs(layer->GetDisplayName()));
    }
    for (const SdfPrimSpecHandle& spec : prim.GetPrimStack()) {
        if (spec->GetLayer() == layer && spec->GetPath() == path) continue;
        if (spec->GetLayer()->HasSpec(spec->GetPath().AppendVariantSelection(set, std::string()))) {
            return tr("%1 adds to the set too").arg(qs(spec->GetLayer()->GetDisplayName()));
        }
    }
    return {};
}

bool flattenVariantSet(UndoManager& undo, const StageRefPtr& stage, const SdfPath& path, const std::string& set) {
    if (!whyNotFlattenVariantSet(stage, path, set).isEmpty()) return false;
    const UsdStageRefPtr usdStage = stage->usdStage();
    const SdfLayerHandle layer = usdStage->GetEditTarget().GetLayer();
    const std::string selection = usdStage->GetPrimAtPath(path).GetVariantSet(set).GetVariantSelection();
    const QString description = tr("Flatten Variant Set %1 on %2").arg(qs(set), qs(path.GetName()));
    return undo.apply(stage, description, [&]() {
        // One block: the stage is asked what shows while the layer changes under it.
        const SdfChangeBlock block;
        const SdfPath variant = path.AppendVariantSelection(set, selection);
        if (!selection.empty() && layer->HasSpec(variant) && !Baker{usdStage, layer}.merge(variant, path, false)) return false;
        const SdfPrimSpecHandle spec = layer->GetPrimAtPath(path);
        if (!spec) return false;
        spec->RemoveVariantSet(set);

        SdfStringListOp names;
        if (layer->HasField(path, SdfFieldKeys->VariantSetNames, &names)) {
            const auto without = [&set](std::vector<std::string> items) {
                items.erase(std::remove(items.begin(), items.end(), set), items.end());
                return items;
            };
            if (names.IsExplicit()) {
                names.SetExplicitItems(without(names.GetExplicitItems()));
            } else {
                names.SetPrependedItems(without(names.GetPrependedItems()));
                names.SetAppendedItems(without(names.GetAppendedItems()));
                names.SetAddedItems(without(names.GetAddedItems()));
            }
            if (names.HasKeys() && !(names.IsExplicit() && names.GetExplicitItems().empty())) {
                layer->SetField(path, SdfFieldKeys->VariantSetNames, VtValue(names));
            } else {
                layer->EraseField(path, SdfFieldKeys->VariantSetNames);
            }
        }
        SdfVariantSelectionMap selections;
        if (layer->HasField(path, SdfFieldKeys->VariantSelection, &selections) && selections.erase(set) > 0) {
            if (selections.empty()) {
                layer->EraseField(path, SdfFieldKeys->VariantSelection);
            } else {
                layer->SetField(path, SdfFieldKeys->VariantSelection, VtValue(selections));
            }
        }
        return true;
    });
}

QAction* addFlattenVariantSetEntry(QMenu* menu, QObject* context, UndoManager* undo, const StageRefPtr& stage, const SdfPath& path,
                                   const std::string& set) {
    QAction* action = menu->addAction(tr("Flatten Variant Set"), context, [undo, stage, path, set]() {
        if (undo) flattenVariantSet(*undo, stage, path, set);
    });
    action->setObjectName(QStringLiteral("flattenVariantSet"));
    const QString why = undo ? whyNotFlattenVariantSet(stage, path, set) : tr("There's no undo here");
    action->setEnabled(why.isEmpty());
    action->setToolTip(why.isEmpty() ? tr("Keep what is selected now, and drop the set and its other variants") : why);
    menu->setToolTipsVisible(true);
    return action;
}

// --- Export Flattened ---------------------------------------------------------------------

QString Exported::summary() const {
    QStringList lines;
    if (variantSets > 0) lines << tr("%n variant set(s) still switch.", nullptr, variantSets);
    if (bakedSets > 0) lines << tr("%n set(s) are baked at their selection: there were too many combinations.", nullptr, bakedSets);
    if (unselectedSets > 0) {
        lines << tr("%n set(s) have nothing selected: what their variants change shows only with one selected.", nullptr, unselectedSets);
    }
    if (plainInstances > 0) lines << tr("%n instance(s) inside prims with variant sets became plain prims.", nullptr, plainInstances);
    if (bytes > 0) lines << tr("The file is %1.").arg(bytesText(bytes));
    return lines.join(QLatin1Char('\n'));
}

Exported exportFlattened(const StageRefPtr& stage, const QString& file, const ExportOptions& options) {
    Exported out;
    if (!stage) {
        out.error = tr("There is no stage");
        return out;
    }
    const std::string path = file.toStdString();
    const QString name = QFileInfo(file).fileName();
    if (SdfLayer::Find(path)) {
        out.error = tr("%1 is open as a layer; pick another file.").arg(name);
        return out;
    }
    if (!SdfFileFormat::FindByExtension(path)) {
        out.error = tr("%1 isn't a USD file name.").arg(name);
        return out;
    }
    variant_flatten::Options flatten;
    flatten.keepVariants = options.keepVariants;
    flatten.progress = options.progress;
    const variant_flatten::Flattened flat = variant_flatten::flattenStage(stage->usdStage(), flatten);
    out.cancelled = flat.cancelled;
    out.error = flat.error;
    if (!flat.ok()) return out;
    out.variantSets = flat.variantSets;
    out.bakedSets = flat.bakedSets;
    out.unselectedSets = flat.unselectedSets;
    out.plainInstances = flat.plainInstances;

    // A file on a server has no folder on disk: its paths stay full ones.
    const bool onServer = file.contains(QStringLiteral("://"));
    if (!onServer) variant_flatten::writeAssetPathsFor(flat.layer, QFileInfo(file).absolutePath());
    const ArResolverContextBinder binder(stage->usdStage()->GetPathResolverContext());
    TfErrorMark mark;
    if (!flat.layer->Export(path)) {
        QStringList reasons;
        for (const TfError& error : mark) reasons << qs(error.GetCommentary());
        mark.Clear();
        out.error = reasons.isEmpty() ? tr("%1 couldn't be written.").arg(name)
                                      : tr("%1 couldn't be written: %2").arg(name, reasons.join(QStringLiteral("; ")));
        return out;
    }
    if (!onServer) out.bytes = QFileInfo(file).size();
    return out;
}

int variantPrims(const StageRefPtr& stage) {
    if (!stage) return 0;
    int count = 0;
    for (const UsdPrim& prim : UsdPrimRange(stage->usdStage()->GetPseudoRoot(), UsdPrimAllPrimsPredicate)) {
        count += hasVariants(prim) ? 1 : 0;
    }
    return count;
}

bool exportFlattenedInteractively(const StageRefPtr& stage, QWidget* parent) {
    if (!stage) return false;
    const UsdStageRefPtr usdStage = stage->usdStage();
    ExportOptions options;
    const int withSets = variantPrims(stage);
    options.keepVariants = withSets > 0;
    if (withSets > 0) {
        QMessageBox ask(QMessageBox::Question, tr("Export Flattened"),
                        tr("%n prim(s) of the stage have variant sets. Keep them switchable?", nullptr, withSets), QMessageBox::Cancel,
                        parent);
        ask.setInformativeText(tr(
            "Kept, every variant is written and each prim is composed once for every combination of "
            "its sets. Baked, only what is selected now."));
        QPushButton* keep = ask.addButton(tr("Keep Variants"), QMessageBox::AcceptRole);
        QPushButton* bake = ask.addButton(tr("Bake Selection"), QMessageBox::AcceptRole);
        ask.setDefaultButton(keep);
        ask.exec();
        if (ask.clickedButton() != keep && ask.clickedButton() != bake) return false;
        options.keepVariants = ask.clickedButton() == keep;
    }

    const SdfLayerHandle root = usdStage->GetRootLayer();
    const QString real = qs(root->GetRealPath());
    AssetPickerOptions picker;
    picker.title = tr("Export Flattened");
    picker.filters = {tr("USD Layers (*.usdc *.usda *.usd)")};
    if (!real.isEmpty()) {
        picker.start = QFileInfo(real).absolutePath() + QLatin1Char('/') + QFileInfo(real).completeBaseName() + QStringLiteral("_flat.usdc");
    }
    picker.context = usdStage->GetPathResolverContext();
    QString file = pickSaveAsset(parent, picker);
    if (file.isEmpty()) return false;
    if (QFileInfo(file).suffix().isEmpty()) file += QStringLiteral(".usdc");

    QProgressDialog progress(tr("Flattening the stage..."), tr("Cancel"), 0, 0, parent);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(500);
    options.progress = [&progress](int done, int total) {
        progress.setMaximum(total);
        progress.setValue(done);
        QCoreApplication::processEvents();
        return !progress.wasCanceled();
    };
    const Exported out = exportFlattened(stage, file, options);
    progress.reset();
    if (out.cancelled) return false;
    if (!out.error.isEmpty()) {
        QMessageBox::warning(parent, tr("Export Flattened"), out.error);
        return false;
    }
    const bool warned = out.bakedSets > 0 || out.unselectedSets > 0 || out.plainInstances > 0;
    const core::ToastRequest toast{.kind = warned ? core::ToastKind::Warning : core::ToastKind::Success,
                                   .title = tr("Exported %1").arg(QFileInfo(file).fileName()).toStdString()};
    USDCC_LOG_TOAST_AS(warned ? core::LogLevel::Warning : core::LogLevel::Info, "usdcc.stage", toast, "{}",
                       out.summary().toStdString());
    return true;
}

}  // namespace usdcc::usd::flatten_actions
