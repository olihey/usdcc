#include "usdcc/usd/file_drop.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/usd/composition_arcs.h"
#include "usdcc/usd/layer_actions.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/time_ruler.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/base/gf/plane.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/bboxCache.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformable.h>
#include <pxr/usd/usdMedia/spatialAudio.h>
#include <pxr/usd/usdMedia/tokens.h>

#include <QAction>
#include <QCursor>
#include <QDropEvent>
#include <QFileInfo>
#include <QFont>
#include <QMenu>
#include <QMimeData>
#include <QToolTip>
#include <QUrl>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <utility>

namespace usdcc::usd::file_drop {

namespace {
USDCC_DECLARE_TR_FUNCTION("usdcc::usd::file_drop")
using usdcc::core::qs;

std::string fileName(const std::string& path) { return std::filesystem::path(path).filename().string(); }

bool isImage(const std::string& path) {
    static const QStringList kImages = {QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
                                        QStringLiteral("exr"), QStringLiteral("hdr"), QStringLiteral("tif"),
                                        QStringLiteral("tiff"), QStringLiteral("tga"), QStringLiteral("bmp"),
                                        QStringLiteral("tx"), QStringLiteral("webp")};
    return kImages.contains(QFileInfo(qs(path)).suffix().toLower());
}

bool isSound(const std::string& path) {
    static const QStringList kSounds = {QStringLiteral("wav"), QStringLiteral("mp3"), QStringLiteral("flac"), QStringLiteral("m4a")};
    return kSounds.contains(QFileInfo(qs(path)).suffix().toLower());
}

// Why a file is neither referenced, imported nor opened.
QString whyNotRead(const std::string& path) {
    if (isImage(path)) return tr("an image goes onto a texture's field, in the Attribute Editor");
    if (isSound(path)) return tr("a sound goes onto the timeline, the Outliner or a viewport with a stage");
    return tr("no plugin reads it");
}

// "/World/Props", and "the root" for the stage's root.
QString parentText(const PXR_NS::SdfPath& parent) {
    return parent.IsAbsoluteRootPath() ? tr("the root") : qs(parent.GetString());
}

// "1.2", "0", "-3.45": short enough for a note.
QString coordinate(double value) {
    if (std::abs(value) < 1e-9) return QStringLiteral("0");
    return QString::number(value, 'g', 3);
}

// "Reference", for the note and the undo step.
QString verb(File::Kind kind, bool payload) {
    switch (kind) {
        case File::Kind::Reference:
            return payload ? tr("Payload") : tr("Reference");
        case File::Kind::Live:
            return payload ? tr("Payload live") : tr("Reference live");
        case File::Kind::Convert:
        case File::Kind::Copy:
            return tr("Import");
        case File::Kind::Sound:
            return tr("Add");
        case File::Kind::Refused:
            break;
    }
    return {};
}

// How far `prim` reaches along `direction`, in the world.
double extentAlong(const PXR_NS::UsdPrim& prim, const PXR_NS::GfVec3d& direction, const PXR_NS::UsdTimeCode& time) {
    PXR_NS::UsdGeomBBoxCache cache(time, {PXR_NS::UsdGeomTokens->default_, PXR_NS::UsdGeomTokens->render, PXR_NS::UsdGeomTokens->proxy},
                                   /*useExtentsHint=*/true);
    const PXR_NS::GfRange3d range = cache.ComputeWorldBound(prim).ComputeAlignedRange();
    if (range.IsEmpty()) return 0.0;
    const PXR_NS::GfVec3d size = range.GetSize();
    return std::abs(direction[0]) * size[0] + std::abs(direction[1]) * size[1] + std::abs(direction[2]) * size[2];
}

std::vector<mesh_import::ConvertJob> jobsFor(const Plan& plan) {
    std::vector<mesh_import::ConvertJob> jobs;
    for (const File& file : plan.files) {
        mesh_import::ConvertJob job;
        job.source = file.path;
        job.converted = file.kind == File::Kind::Convert || file.kind == File::Kind::Copy;
        job.folder = file.folder;
        job.options = plan.options;
        job.options.mode = file.kind == File::Kind::Copy ? mesh_import::Mode::Copy : mesh_import::Mode::Convert;
        jobs.push_back(job);
    }
    return jobs;
}

// The step's name: "Reference chair", "Import Helmet", "Drop 3 Files".
QString stepName(const Plan& plan) {
    const File* only = nullptr;
    int readable = 0;
    for (const File& file : plan.files) {
        if (file.kind == File::Kind::Refused) continue;
        ++readable;
        only = &file;
    }
    if (readable == 1) {
        return tr("%1 %2").arg(verb(only->kind, plan.options.payload), qs(mesh_import::folderNameFor(only->path)));
    }
    return tr("Drop %1 Files").arg(readable);
}

// A `SpatialAudio` for the file, starting at `time`. Inside an undo step.
mesh_import::Imported placeSound(const StageRefPtr& stage, const std::string& path, const Target& target, double time) {
    mesh_import::Imported result;
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    const PXR_NS::SdfPath prim = target.parent.AppendChild(mesh_import::primName(usdStage, target.parent, path));
    const PXR_NS::UsdMediaSpatialAudio sound = PXR_NS::UsdMediaSpatialAudio::Define(usdStage, prim);
    result.assetPath = mesh_import::assetPathFor(usdStage->GetEditTarget().GetLayer(), path);
    const PXR_NS::TfToken mode = target.point ? PXR_NS::UsdMediaTokens->spatial : PXR_NS::UsdMediaTokens->nonSpatial;
    if (!sound || !sound.CreateFilePathAttr().Set(PXR_NS::SdfAssetPath(result.assetPath)) ||
        !sound.CreateAuralModeAttr().Set(mode) || !sound.CreateStartTimeAttr().Set(PXR_NS::SdfTimeCode(time))) {
        result.error = tr("the sound's prim couldn't be made");
        return result;
    }
    result.prim = prim;
    result.became = tr("a sound from frame %1").arg(formatFrame(time));
    return result;
}

// The second half of a drop, on the UI thread, after the conversions.
Dropped place(StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage, const Plan& plan, const Target& target,
              const mesh_import::Conversions& conversions) {
    Dropped dropped;
    std::vector<std::string> readable;
    std::vector<const mesh_import::Conversion*> raw;
    for (std::size_t i = 0; i < plan.files.size(); ++i) {
        dropped.sources.push_back(plan.files[i].path);
        if (plan.files[i].kind == File::Kind::Refused || plan.files[i].kind == File::Kind::Sound) continue;
        readable.push_back(plan.files[i].path);
        raw.push_back(i < conversions.size() ? conversions[i].get() : nullptr);
    }

    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    const UndoManager::SelectionScope selection(undo, stage);
    undo.beginEdit(stage, stepName(plan));
    const std::vector<mesh_import::Imported> imports =
        readable.empty() ? std::vector<mesh_import::Imported>()
                         : mesh_import::placeAll(undo, stage, readable, target.parent, plan.options, raw);
    // One result for each file, the sounds and the refused ones among them.
    std::size_t next = 0;
    for (const File& file : plan.files) {
        if (file.kind == File::Kind::Refused) {
            mesh_import::Imported refused;
            refused.error = file.why;
            dropped.results.push_back(refused);
        } else if (file.kind == File::Kind::Sound) {
            dropped.results.push_back(placeSound(stage, file.path, target, target.time.value_or(stage->time())));
        } else {
            dropped.results.push_back(imports[next++]);
        }
    }
    std::vector<PXR_NS::TfToken> names;
    PXR_NS::GfVec3d point = target.point.value_or(PXR_NS::GfVec3d(0.0));
    for (const mesh_import::Imported& imported : dropped.results) {
        if (!imported.ok()) continue;
        dropped.prims.push_back(imported.prim);
        names.push_back(imported.prim.GetNameToken());
        if (!target.point) continue;
        const PXR_NS::UsdPrim prim = usdStage->GetPrimAtPath(imported.prim);
        if (!moveTo(prim, point, stage->timeCode())) {
            USDCC_LOG_WARNING("usdcc.stage", "Couldn't place {} at the drop point", imported.prim.GetString());
            continue;
        }
        point += target.step * extentAlong(prim, target.step, stage->timeCode());
    }
    prim_actions::orderChildren(usdStage, target.parent, names, target.row);
    undo.endEdit(stage);

    if (!dropped.prims.empty()) {
        stageManager.setCurrentStage(stage);
        stageManager.setSelectedPaths(stage, dropped.prims);
    }
    return dropped;
}

std::string reportTitle(const Plan& plan) {
    const bool imports = std::any_of(plan.files.begin(), plan.files.end(), [](const File& file) {
        return file.kind == File::Kind::Convert || file.kind == File::Kind::Copy;
    });
    if (imports) return "Imported";
    int sounds = 0;
    int others = 0;
    for (const File& file : plan.files) {
        if (file.kind == File::Kind::Refused) continue;
        ++(file.kind == File::Kind::Sound ? sounds : others);
    }
    if (sounds > 0) return others > 0 ? "Added" : sounds == 1 ? "Sound added"
                                                              : "Sounds added";
    return plan.options.payload ? "Payload added" : "Referenced";
}

}  // namespace

bool moveTo(const PXR_NS::UsdPrim& prim, const PXR_NS::GfVec3d& world, const PXR_NS::UsdTimeCode& time) {
    PXR_NS::UsdGeomXformable xformable(prim);
    if (!xformable) return false;
    const PXR_NS::GfVec3d local = xformable.ComputeParentToWorldTransform(time).GetInverse().Transform(world);
    bool resets = false;
    std::vector<PXR_NS::UsdGeomXformOp> ops = xformable.GetOrderedXformOps(&resets);
    // xformOp:translate when the file's prim hasn't one of its own, as the Move tool edits it.
    const bool taken = std::any_of(ops.begin(), ops.end(), [](const PXR_NS::UsdGeomXformOp& op) {
        return op.GetOpName() == PXR_NS::TfToken("xformOp:translate");
    });
    const PXR_NS::UsdGeomXformOp op =
        xformable.AddTranslateOp(PXR_NS::UsdGeomXformOp::PrecisionDouble, taken ? PXR_NS::TfToken("drop") : PXR_NS::TfToken());
    if (!op || !op.Set(local)) return false;
    ops.insert(ops.begin(), op);
    return xformable.SetXformOpOrder(ops, resets);
}

std::vector<std::string> droppedFiles(const QMimeData* data) {
    std::vector<std::string> files;
    if (!data || !data->hasUrls()) return files;
    for (const QUrl& url : data->urls()) {
        if (url.isLocalFile()) files.push_back(url.toLocalFile().toStdString());
    }
    return files;
}

Plan plan(const StageRefPtr& stage, const std::vector<std::string>& files, const Target& target,
          Qt::KeyboardModifiers modifiers, Way way) {
    Plan result;
    if (!stage) {
        result.refusal = tr("Can't drop here: there's no stage");
        return result;
    }
    if (files.empty()) {
        result.refusal = tr("Can't drop here: these aren't files on this computer");
        return result;
    }
    result.options = mesh_import::optionsFromSettings();
    result.options.payload = modifiers.testFlag(Qt::ShiftModifier);
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    const PXR_NS::SdfLayerHandle editLayer = usdStage->GetEditTarget().GetLayer();

    int readable = 0;
    for (const std::string& path : files) {
        File file;
        file.path = path;
        if (mesh_import::isUsdFile(path)) {
            file.kind = File::Kind::Reference;
        } else if (isSound(path)) {
            file.kind = File::Kind::Sound;
        } else if (mesh_import::canImport(path)) {
            // The menu's "Import" converts where the settings would only reference.
            mesh_import::Mode preferred = result.options.mode;
            if (way == Way::Import && preferred == mesh_import::Mode::Reference) preferred = mesh_import::Mode::Convert;
            const mesh_import::Mode mode =
                way == Way::Live ? mesh_import::Mode::Reference : mesh_import::suggestedMode(path, preferred);
            switch (mode) {
                case mesh_import::Mode::Reference:
                    file.kind = File::Kind::Live;
                    break;
                case mesh_import::Mode::Copy:
                    file.kind = File::Kind::Copy;
                    file.folder = mesh_import::defaultFolder(editLayer, path);
                    break;
                case mesh_import::Mode::Convert:
                    file.folder = mesh_import::defaultFolder(editLayer, path);
                    if (!file.folder.empty()) {
                        file.kind = File::Kind::Convert;
                    } else if (way == Way::Import) {
                        file.why = tr("the stage isn't saved, so there's no folder to convert into");
                    } else {
                        // A stage that isn't saved has no folder to convert into, and a drop
                        // asks nothing.
                        file.kind = File::Kind::Live;
                    }
                    break;
            }
        } else {
            file.why = whyNotRead(path);
        }
        if (file.kind != File::Kind::Refused) ++readable;
        result.files.push_back(file);
    }

    const QString where = parentText(target.parent);
    if (readable == 0) {
        const File& first = result.files.front();
        result.refusal = files.size() == 1 ? tr("Can't drop %1: %2").arg(qs(fileName(first.path)), first.why)
                                           : tr("Can't drop these %1 files: %2").arg(files.size()).arg(first.why);
        return result;
    }
    if (modifiers.testFlag(Qt::AltModifier)) {
        // The menu comes after the drop, and each of its entries says why it can't apply.
        result.note = readable == 1 && files.size() == 1 ? tr("Choose what to do with \"%1\" → %2").arg(qs(fileName(files.front())), where)
                                                         : tr("Choose what to do with %1 files → %2").arg(readable).arg(where);
        return result;
    }
    if (editLayer && !editLayer->PermissionToEdit()) {
        result.refusal = tr("Can't drop here: the layer %1 can't be edited").arg(qs(editLayer->GetDisplayName()));
        return result;
    }
    if (const QString why = prim_actions::whyNotCreateUnder(usdStage->GetPrimAtPath(target.parent)); !why.isEmpty()) {
        result.refusal = why;
        return result;
    }

    // What it will do: one file by name, several by their number, and by one verb if they share it.
    const File* shown = nullptr;
    bool sameKind = true;
    for (const File& file : result.files) {
        if (file.kind == File::Kind::Refused) continue;
        if (!shown) shown = &file;
        if (verb(file.kind, result.options.payload) != verb(shown->kind, result.options.payload)) sameKind = false;
    }
    if (readable == 1) {
        result.note = tr("%1 \"%2\" → %3").arg(verb(shown->kind, result.options.payload), qs(fileName(shown->path)), where);
    } else {
        result.note = tr("%1 %2 files → %3").arg(sameKind ? verb(shown->kind, result.options.payload) : tr("Drop")).arg(readable).arg(where);
    }
    if (target.point) {
        const PXR_NS::GfVec3d& at = *target.point;
        result.note += tr("  at (%1, %2, %3)").arg(coordinate(at[0]), coordinate(at[1]), coordinate(at[2]));
    }
    if (hasSound(files)) result.note += tr("  at frame %1").arg(formatFrame(target.time.value_or(stage->time())));
    if (readable < int(files.size())) {
        const int left = int(files.size()) - readable;
        result.note += left == 1 ? tr("  (1 file can't be read)") : tr("  (%1 files can't be read)").arg(left);
    }
    return result;
}

bool hasSound(const std::vector<std::string>& files) { return std::any_of(files.begin(), files.end(), isSound); }

PXR_NS::SdfPath viewportParent(const StageRefPtr& stage, QString* problem) {
    if (problem) problem->clear();
    if (!stage) {
        if (problem) *problem = tr("Can't drop here: there's no stage");
        return {};
    }
    const PXR_NS::UsdPrim defaultPrim = stage->usdStage()->GetDefaultPrim();
    if (defaultPrim && prim_actions::whyNotCreateUnder(defaultPrim).isEmpty()) return defaultPrim.GetPath();
    const prim_actions::CreateTarget target = prim_actions::createTarget(stage, {});
    if (problem) *problem = target.problem;
    return target.parent;
}

PXR_NS::GfVec3d dropPoint(const std::optional<PXR_NS::GfVec3d>& hit, const PXR_NS::GfRay& ray, const PXR_NS::TfToken& upAxis) {
    if (hit) return *hit;
    const PXR_NS::GfVec3d up = upAxis == PXR_NS::UsdGeomTokens->z ? PXR_NS::GfVec3d(0.0, 0.0, 1.0) : PXR_NS::GfVec3d(0.0, 1.0, 0.0);
    double distance = 0.0;
    // Not a ground seen edge-on or from below the horizon: there the point would be far away,
    // or behind.
    if (ray.Intersect(PXR_NS::GfPlane(up, 0.0), &distance) && distance > 0.0 && std::isfinite(distance)) {
        return ray.GetPoint(distance);
    }
    return PXR_NS::GfVec3d(0.0);
}

Target viewportTarget(const StageRefPtr& stage, const std::optional<PXR_NS::GfVec3d>& hit, const PXR_NS::GfRay& ray,
                      const PXR_NS::GfVec3d& right, QString* problem) {
    Target target;
    target.parent = viewportParent(stage, problem);
    if (!stage) return target;
    target.point = dropPoint(hit, ray, PXR_NS::UsdGeomGetStageUpAxis(stage->usdStage()));
    target.step = right;
    return target;
}

Dropped drop(StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage, const std::vector<std::string>& files,
             const Target& target, Qt::KeyboardModifiers modifiers, Way way) {
    // The menu is the caller's: here Alt means nothing.
    const Plan planned = plan(stage, files, target, modifiers & ~Qt::KeyboardModifiers(Qt::AltModifier), way);
    if (!planned.ok()) {
        Dropped refused;
        refused.sources = files;
        refused.results.resize(files.size());
        for (mesh_import::Imported& each : refused.results) each.error = planned.refusal;
        return refused;
    }
    return place(stageManager, undo, stage, planned, target, mesh_import::convertAll(jobsFor(planned)));
}

void dropInteractively(StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage,
                       const std::vector<std::string>& files, const Target& target, Qt::KeyboardModifiers modifiers,
                       QWidget* parent, Way way) {
    const Plan planned = plan(stage, files, target, modifiers & ~Qt::KeyboardModifiers(Qt::AltModifier), way);
    if (!planned.ok()) {
        USDCC_LOG_WARNING("usdcc.stage", "{}", planned.refusal.toStdString());
        return;
    }
    const auto finish = [&stageManager, &undo, stage, planned, target](const std::optional<mesh_import::Conversions>& conversions) {
        const std::vector<StageRefPtr>& open = stageManager.stages();
        if (!conversions || std::find(open.begin(), open.end(), stage) == open.end()) {
            USDCC_LOG_TOAST_AS(core::LogLevel::Error, "usdcc.import", core::ToastRequest::sticky(), "{}",
                               (conversions ? tr("The stage was closed while the dropped files converted")
                                            : tr("The dropped files couldn't be converted (the log says why)"))
                                   .toStdString());
            return;
        }
        const Dropped dropped = place(stageManager, undo, stage, planned, target, *conversions);
        mesh_import::report(stageManager, stage, dropped.sources, dropped.results, reportTitle(planned));
    };
    const std::vector<mesh_import::ConvertJob> jobs = jobsFor(planned);
    const bool converts = std::any_of(jobs.begin(), jobs.end(), [](const mesh_import::ConvertJob& job) { return job.converted; });
    if (!converts) {
        // Nothing to wait for: references only.
        finish(mesh_import::Conversions(jobs.size()));
        return;
    }
    if (!mesh_import::convertInBackground(jobs, parent, finish)) {
        USDCC_LOG_WARNING("usdcc.import", "An import is running: drop the files again when it's done");
    }
}

ArcSource arcSource(const std::string& file) {
    ArcSource source;
    source.file = file;
    if (!mesh_import::isUsdFile(file)) {
        if (isSound(file) || !mesh_import::canImport(file)) source.problem = whyNotRead(file);
        return source;
    }
    const PXR_NS::SdfLayerRefPtr layer = PXR_NS::SdfLayer::FindOrOpen(file);
    if (!layer) {
        source.problem = tr("it can't be opened");
        return source;
    }
    if (layer->HasDefaultPrim()) {
        // Its spec may be in a sublayer: then the type isn't known, and nothing is warned of.
        if (const PXR_NS::SdfPrimSpecHandle spec = layer->GetPrimAtPath(layer->GetDefaultPrimAsPath())) source.type = spec->GetTypeName();
        return source;
    }
    const auto roots = layer->GetRootPrims();
    if (roots.empty()) {
        source.problem = tr("it has no default prim and no root prim to point at");
        return source;
    }
    const PXR_NS::SdfPrimSpecHandle first = *roots.begin();
    source.prim = first->GetPath();
    source.type = first->GetTypeName();
    return source;
}

QString whyNotAddArcs(const StageRefPtr& stage, const PXR_NS::SdfPath& onto, const std::vector<std::string>& files) {
    if (!stage) return tr("There's no stage");
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    const PXR_NS::UsdPrim prim = usdStage->GetPrimAtPath(onto);
    if (!prim || prim.IsPseudoRoot()) return tr("There's no prim to add to");
    if (!prim_actions::isEditable(prim)) {
        return tr("%1 can't be edited: it's part of an instance, or outside the variant being edited").arg(qs(prim.GetName().GetString()));
    }
    const PXR_NS::SdfLayerHandle editLayer = usdStage->GetEditTarget().GetLayer();
    if (editLayer && !editLayer->PermissionToEdit()) {
        return tr("The layer %1 can't be edited").arg(qs(editLayer->GetDisplayName()));
    }
    if (files.empty()) return tr("These aren't files on this computer");
    QString first;
    for (const std::string& file : files) {
        const ArcSource source = arcSource(file);
        if (source.problem.isEmpty()) return {};
        if (first.isEmpty()) first = tr("Can't add %1: %2").arg(qs(fileName(file)), source.problem);
    }
    return first;
}

QString typeClash(const StageRefPtr& stage, const PXR_NS::SdfPath& onto, const ArcSource& source) {
    if (!stage || source.type.IsEmpty()) return {};
    const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(onto);
    if (!prim || prim.GetTypeName().IsEmpty() || prim.GetTypeName() == source.type) return {};
    const QString name = qs(prim.GetName().GetString());
    const QString has = qs(prim.GetTypeName().GetString());
    const QString brings = qs(source.type.GetString());
    // The strongest opinion on the type: one of the stage's own layers beats any arc.
    for (const PXR_NS::SdfPrimSpecHandle& spec : prim.GetPrimStack()) {
        if (spec->GetTypeName().IsEmpty()) continue;
        if (stage->usdStage()->HasLocalLayer(spec->GetLayer())) {
            return tr("%1 stays a %2: the type written here is stronger than the file's %3").arg(name, has, brings);
        }
        break;
    }
    return tr("The types differ: %1 is a %2 from another arc, the file's prim a %3. The stronger arc decides").arg(name, has, brings);
}

int addArcs(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& onto, const std::vector<std::string>& files,
            bool payload, QStringList* notes) {
    if (!whyNotAddArcs(stage, onto, files).isEmpty()) return 0;
    const PXR_NS::SdfLayerHandle editLayer = stage->usdStage()->GetEditTarget().GetLayer();
    std::vector<ArcSource> sources;
    for (const std::string& file : files) {
        ArcSource source = arcSource(file);
        if (!source.problem.isEmpty()) {
            if (notes) *notes << tr("%1: %2").arg(qs(fileName(file)), source.problem);
            continue;
        }
        if (notes && !source.prim.IsEmpty()) *notes << tr("%1: as %2, as it has no default prim").arg(qs(fileName(file)), qs(source.prim.GetString()));
        sources.push_back(std::move(source));
    }
    if (sources.empty()) return 0;
    const QString name = qs(onto.GetName());
    const QString description =
        sources.size() == 1 ? (payload ? tr("Add Payload to %1") : tr("Add Reference to %1")).arg(name)
                            : (payload ? tr("Add %1 Payloads to %2") : tr("Add %1 References to %2")).arg(sources.size()).arg(name);
    int added = 0;
    undo.beginEdit(stage, description);
    // Each goes after the prepended entries there are, so the files keep their order.
    for (const ArcSource& source : sources) {
        const std::string assetPath = mesh_import::assetPathFor(editLayer, source.file);
        if (prim_actions::addArc(undo, stage, onto, payload ? ArcInfo::Type::Payload : ArcInfo::Type::Reference, assetPath, source.prim)) {
            ++added;
        }
    }
    undo.endEdit(stage);
    return added;
}

namespace {
// "as child" under the prim dropped on, "under World" under another, "at the root".
QString childText(const Target& target, const PXR_NS::SdfPath& onto) {
    if (target.parent.IsAbsoluteRootPath()) return tr("at the root");
    if (onto.IsEmpty() || onto == target.parent) return tr("as child");
    return tr("under %1").arg(qs(target.parent.GetName()));
}

void toast(bool warned, const QString& title, const QStringList& lines) {
    const core::ToastRequest request{.kind = warned ? core::ToastKind::Warning : core::ToastKind::Success, .title = title.toStdString()};
    USDCC_LOG_TOAST_AS(warned ? core::LogLevel::Warning : core::LogLevel::Info, "usdcc.stage", request, "{}",
                       lines.join(QLatin1Char('\n')).toStdString());
}

// Why `files` can't be sublayers of the stage's root layer, empty when they can.
QString whyNotSublayers(const StageRefPtr& stage, const std::vector<std::string>& files) {
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    if (!usdStage->GetRootLayer()->PermissionToEdit()) {
        return tr("The root layer %1 can't be edited").arg(qs(usdStage->GetRootLayer()->GetDisplayName()));
    }
    for (const std::string& file : files) {
        const PXR_NS::SdfLayerHandle open = PXR_NS::SdfLayer::Find(file);
        if (open && usdStage->HasLocalLayer(open)) return tr("%1 is in the layer stack already").arg(qs(fileName(file)));
    }
    return {};
}
}  // namespace

Choices choices(const StageRefPtr& stage, const std::vector<std::string>& files, const Target& target, const PXR_NS::SdfPath& onto) {
    Choices result;
    if (!stage || files.empty()) return result;
    int usd = 0;
    int other = 0;
    int sounds = 0;
    for (const std::string& file : files) {
        if (mesh_import::isUsdFile(file)) {
            ++usd;
        } else if (isSound(file)) {
            ++sounds;
        } else if (mesh_import::canImport(file)) {
            ++other;
        }
    }
    const QString what = files.size() == 1 ? tr("\"%1\"").arg(qs(fileName(files.front()))) : tr("%1 files").arg(files.size());
    result.title = onto.IsEmpty() ? tr("Drop %1 in %2").arg(what, parentText(target.parent)) : tr("Drop %1 on %2").arg(what, qs(onto.GetString()));
    if (usd + other + sounds == 0) return result;

    const QString child = childText(target, onto);
    auto add = [&result](Choice::Kind kind, const QString& label, const QString& why) {
        Choice choice;
        choice.kind = kind;
        choice.label = label;
        choice.tip = why;
        choice.enabled = why.isEmpty();
        result.entries.push_back(choice);
        return &result.entries.back();
    };
    auto childEntry = [&](Choice::Kind kind, const QString& label, Qt::KeyboardModifiers modifiers, Way way) {
        return add(kind, label, plan(stage, files, target, modifiers, way).refusal);
    };
    if (usd + other == 0) {
        // A sound is no arc, and opens as nothing.
        childEntry(Choice::Kind::SoundChild, tr("Add %1").arg(child), Qt::NoModifier, Way::Settings)->plain = true;
        return result;
    }
    if (other == 0) {
        childEntry(Choice::Kind::ReferenceChild, tr("Reference %1").arg(child), Qt::NoModifier, Way::Settings)->plain = true;
        childEntry(Choice::Kind::PayloadChild, tr("Payload %1").arg(child), Qt::ShiftModifier, Way::Settings);
    } else if (usd == 0) {
        // Which of the two the plain drop is: what the settings say, for these files.
        const Plan plain = plan(stage, files, target, Qt::NoModifier, Way::Settings);
        const bool live = std::all_of(plain.files.begin(), plain.files.end(), [](const File& file) {
            return file.kind == File::Kind::Live || file.kind == File::Kind::Sound || file.kind == File::Kind::Refused;
        });
        childEntry(Choice::Kind::ImportChild, tr("Import %1").arg(child), Qt::NoModifier, Way::Import)->plain = !live;
        childEntry(Choice::Kind::LiveChild, tr("Reference live %1").arg(child), Qt::NoModifier, Way::Live)->plain = live;
    } else {
        childEntry(Choice::Kind::ReferenceChild, tr("Reference or import %1").arg(child), Qt::NoModifier, Way::Settings)->plain = true;
        childEntry(Choice::Kind::PayloadChild, tr("Payload %1").arg(child), Qt::ShiftModifier, Way::Settings);
    }

    if (!onto.IsEmpty()) {
        const QString name = qs(onto.GetName());
        const QString why = whyNotAddArcs(stage, onto, files);
        // One file says where its arc points and whether the types agree; several say it
        // in the notification.
        const ArcSource source = files.size() == 1 ? arcSource(files.front()) : ArcSource();
        const QString as = source.prim.IsEmpty() ? QString() : tr(" (as %1)").arg(qs(source.prim.GetString()));
        const QString clash = why.isEmpty() ? typeClash(stage, onto, source) : QString();
        const QString warn = clash.isEmpty() ? QString() : QString::fromUtf8("\xE2\x9A\xA0 ");
        for (const bool payload : {false, true}) {
            Choice* entry = add(payload ? Choice::Kind::PayloadOnto : Choice::Kind::ReferenceOnto,
                                warn + (payload ? tr("Add payload to %1%2") : tr("Add reference to %1%2")).arg(name, as), why);
            if (why.isEmpty()) entry->tip = clash;
            entry->separated = !payload;
        }
    }

    if (other == 0) {
        add(Choice::Kind::Sublayer, tr("Add as sublayer"), whyNotSublayers(stage, files))->separated = true;
    }
    Choice* open = add(Choice::Kind::Open, files.size() == 1 ? tr("Open as stage") : tr("Open as stages"), QString());
    open->separated = other != 0;
    return result;
}

void choose(StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage, const std::vector<std::string>& files,
            const Target& target, const PXR_NS::SdfPath& onto, Choice::Kind kind, QWidget* parent) {
    if (!stage) return;
    switch (kind) {
        case Choice::Kind::ReferenceChild:
        case Choice::Kind::SoundChild:
            dropInteractively(stageManager, undo, stage, files, target, Qt::NoModifier, parent, Way::Settings);
            return;
        case Choice::Kind::PayloadChild:
            dropInteractively(stageManager, undo, stage, files, target, Qt::ShiftModifier, parent, Way::Settings);
            return;
        case Choice::Kind::ImportChild:
            dropInteractively(stageManager, undo, stage, files, target, Qt::NoModifier, parent, Way::Import);
            return;
        case Choice::Kind::LiveChild:
            dropInteractively(stageManager, undo, stage, files, target, Qt::NoModifier, parent, Way::Live);
            return;
        case Choice::Kind::ReferenceOnto:
        case Choice::Kind::PayloadOnto: {
            const bool payload = kind == Choice::Kind::PayloadOnto;
            QStringList notes;
            const int added = addArcs(undo, stage, onto, files, payload, &notes);
            if (added > 0) stageManager.setCurrentStage(stage);
            QStringList lines;
            if (added > 0) {
                lines << (added == 1 ? (payload ? tr("1 payload on %1") : tr("1 reference on %1")).arg(qs(onto.GetString()))
                                     : (payload ? tr("%1 payloads on %2") : tr("%1 references on %2")).arg(added).arg(qs(onto.GetString())));
            }
            toast(added < int(files.size()), added > 0 ? (payload ? tr("Payload added") : tr("Reference added")) : tr("Nothing was added"),
                  lines + notes);
            return;
        }
        case Choice::Kind::Sublayer: {
            const std::string root = stage->usdStage()->GetRootLayer()->GetIdentifier();
            QStringList lines;
            int added = 0;
            // Each becomes the strongest: the last first, so the files keep their order.
            for (auto file = files.rbegin(); file != files.rend(); ++file) {
                QString error;
                if (layer_actions::addExistingLayer(undo, stage, root, *file, &error).empty()) {
                    lines << error;
                } else {
                    ++added;
                }
            }
            if (added > 0) lines.prepend(added == 1 ? tr("1 sublayer of the root layer") : tr("%1 sublayers of the root layer").arg(added));
            toast(added < int(files.size()), added > 0 ? tr("Sublayer added") : tr("Nothing was added"), lines);
            return;
        }
        case Choice::Kind::Open:
            openFiles(files);
            return;
    }
}

QString whyNotOpen(const std::vector<std::string>& files) {
    if (files.empty()) return tr("Can't open these: they aren't files on this computer");
    for (const std::string& file : files) {
        if (mesh_import::isUsdFile(file) || mesh_import::canImport(file)) return {};
    }
    const QString why = whyNotRead(files.front());
    return files.size() == 1 ? tr("Can't open %1: %2").arg(qs(fileName(files.front())), why)
                             : tr("Can't open these %1 files: %2").arg(files.size()).arg(why);
}

QString openNote(const std::vector<std::string>& files) {
    int readable = 0;
    const std::string* first = nullptr;
    for (const std::string& file : files) {
        if (!mesh_import::isUsdFile(file) && !mesh_import::canImport(file)) continue;
        if (!first) first = &file;
        ++readable;
    }
    if (readable == 0) return {};
    return readable == 1 ? tr("Open \"%1\" as a stage").arg(qs(fileName(*first))) : tr("Open %1 files as stages").arg(readable);
}

int openFiles(const std::vector<std::string>& files) {
    int opened = 0;
    for (const std::string& file : files) {
        if ((mesh_import::isUsdFile(file) || mesh_import::canImport(file)) && openStageFile(qs(file))) ++opened;
    }
    return opened;
}

void populateMenu(QMenu* menu, StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage,
                  const std::vector<std::string>& files, const Target& target, const PXR_NS::SdfPath& onto, QWidget* parent) {
    const Choices all = choices(stage, files, target, onto);
    menu->setToolTipsVisible(true);
    menu->addAction(all.title)->setEnabled(false);
    for (const Choice& choice : all.entries) {
        if (choice.separated) menu->addSeparator();
        const Choice::Kind kind = choice.kind;
        QAction* action = menu->addAction(choice.label, menu, [&stageManager, &undo, stage, files, target, onto, kind, parent]() {
            choose(stageManager, undo, stage, files, target, onto, kind, parent);
        });
        action->setEnabled(choice.enabled);
        action->setToolTip(choice.tip);
        if (choice.plain) {
            QFont bold = action->font();
            bold.setBold(true);
            action->setFont(bold);
        }
    }
}

void showMenu(StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage, const std::vector<std::string>& files,
              const Target& target, const PXR_NS::SdfPath& onto, const QPoint& globalPos, QWidget* parent) {
    auto* menu = new QMenu(parent);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    populateMenu(menu, stageManager, undo, stage, files, target, onto, parent);
    menu->popup(globalPos);
}

namespace {
// What acceptDrops() installs.
class WidgetDropFilter : public QObject {
public:
    WidgetDropFilter(QWidget* widget, MimeDrop handler) : QObject(widget), m_handler(std::move(handler)) {
        widget->setAcceptDrops(true);
        widget->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        switch (event->type()) {
            case QEvent::DragEnter:
            case QEvent::DragMove: {
                auto* drag = static_cast<QDragMoveEvent*>(event);
                if (!m_handler.takes || !m_handler.takes(drag->mimeData())) return false;
                const QString why = m_handler.whyNot ? m_handler.whyNot(drag->mimeData(), drag->modifiers()) : QString();
                // Accepted either way, so a refusal here isn't offered to the widget's
                // parent, which means something else by the drag: refused by its action.
                if (why.isEmpty()) {
                    take(drag);
                    QToolTip::hideText();
                } else {
                    drag->setDropAction(Qt::IgnoreAction);
                    drag->accept();
                    QToolTip::showText(QCursor::pos(), why, qobject_cast<QWidget*>(watched));
                }
                return true;
            }
            case QEvent::DragLeave:
                QToolTip::hideText();
                return false;
            case QEvent::Drop: {
                auto* drop = static_cast<QDropEvent*>(event);
                if (!m_handler.takes || !m_handler.takes(drop->mimeData())) return false;
                QToolTip::hideText();
                if (m_handler.whyNot && !m_handler.whyNot(drop->mimeData(), drop->modifiers()).isEmpty()) {
                    drop->setDropAction(Qt::IgnoreAction);
                    drop->accept();
                    return true;
                }
                take(drop);
                if (m_handler.dropped) m_handler.dropped(drop->mimeData(), drop->modifiers());
                return true;
            }
            default:
                return false;
        }
    }

private:
    // As a copy, whatever else the drag offers: a move would delete a dragged file. A drag
    // that offers no copy (rows of an Outliner) is taken as what it proposes.
    static void take(QDropEvent* event) {
        if (event->possibleActions().testFlag(Qt::CopyAction)) {
            event->setDropAction(Qt::CopyAction);
            event->accept();
        } else {
            event->acceptProposedAction();
        }
    }

    MimeDrop m_handler;
};
}  // namespace

void acceptDrops(QWidget* widget, MimeDrop handler) {
    if (widget) new WidgetDropFilter(widget, std::move(handler));
}

void acceptFiles(QWidget* widget, WidgetDrop handler) {
    MimeDrop drop;
    drop.takes = [](const QMimeData* mime) { return !droppedFiles(mime).empty(); };
    if (handler.whyNot) {
        drop.whyNot = [whyNot = handler.whyNot](const QMimeData* mime, Qt::KeyboardModifiers modifiers) {
            return whyNot(droppedFiles(mime), modifiers);
        };
    }
    if (handler.dropped) {
        drop.dropped = [dropped = handler.dropped](const QMimeData* mime, Qt::KeyboardModifiers modifiers) {
            dropped(droppedFiles(mime), modifiers);
        };
    }
    acceptDrops(widget, std::move(drop));
}

}  // namespace usdcc::usd::file_drop
