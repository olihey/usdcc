#include "usdcc/usd/file_drop.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/base/gf/plane.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/bboxCache.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformable.h>

#include <QFileInfo>
#include <QMimeData>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <filesystem>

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
        case File::Kind::Refused:
            break;
    }
    return {};
}

// Puts the prim's origin on `world`, with a translate op ahead of the ops it has: the
// import's correction, and whatever a referenced file's own prim brings.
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

// The second half of a drop, on the UI thread, after the conversions.
Dropped place(StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage, const Plan& plan, const Target& target,
              const mesh_import::Conversions& conversions) {
    Dropped dropped;
    std::vector<std::string> readable;
    std::vector<const mesh_import::Conversion*> raw;
    for (std::size_t i = 0; i < plan.files.size(); ++i) {
        dropped.sources.push_back(plan.files[i].path);
        if (plan.files[i].kind == File::Kind::Refused) continue;
        readable.push_back(plan.files[i].path);
        raw.push_back(i < conversions.size() ? conversions[i].get() : nullptr);
    }

    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    const UndoManager::SelectionScope selection(undo, stage);
    undo.beginEdit(stage, stepName(plan));
    const std::vector<mesh_import::Imported> placed =
        readable.empty() ? std::vector<mesh_import::Imported>()
                         : mesh_import::placeAll(undo, stage, readable, target.parent, plan.options, raw);
    std::vector<PXR_NS::TfToken> names;
    PXR_NS::GfVec3d point = target.point.value_or(PXR_NS::GfVec3d(0.0));
    for (const mesh_import::Imported& imported : placed) {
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

    // One result for each file, the refused ones among them.
    std::size_t next = 0;
    for (const File& file : plan.files) {
        if (file.kind == File::Kind::Refused) {
            mesh_import::Imported refused;
            refused.error = file.why;
            dropped.results.push_back(refused);
        } else {
            dropped.results.push_back(placed[next++]);
        }
    }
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
    return plan.options.payload ? "Payload added" : "Referenced";
}

}  // namespace

std::vector<std::string> droppedFiles(const QMimeData* data) {
    std::vector<std::string> files;
    if (!data || !data->hasUrls()) return files;
    for (const QUrl& url : data->urls()) {
        if (url.isLocalFile()) files.push_back(url.toLocalFile().toStdString());
    }
    return files;
}

Plan plan(const StageRefPtr& stage, const std::vector<std::string>& files, const Target& target,
          Qt::KeyboardModifiers modifiers) {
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
        } else if (mesh_import::canImport(path)) {
            switch (mesh_import::suggestedMode(path, result.options.mode)) {
                case mesh_import::Mode::Reference:
                    file.kind = File::Kind::Live;
                    break;
                case mesh_import::Mode::Copy:
                    file.kind = File::Kind::Copy;
                    file.folder = mesh_import::defaultFolder(editLayer, path);
                    break;
                case mesh_import::Mode::Convert:
                    file.folder = mesh_import::defaultFolder(editLayer, path);
                    // A stage that isn't saved has no folder to convert into, and a drop asks
                    // nothing.
                    file.kind = file.folder.empty() ? File::Kind::Live : File::Kind::Convert;
                    break;
            }
        } else {
            file.why = isImage(path) ? tr("an image goes onto a texture's field, in the Attribute Editor") : tr("no plugin reads it");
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
    if (readable < int(files.size())) {
        const int left = int(files.size()) - readable;
        result.note += left == 1 ? tr("  (1 file can't be read)") : tr("  (%1 files can't be read)").arg(left);
    }
    return result;
}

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
             const Target& target, Qt::KeyboardModifiers modifiers) {
    const Plan planned = plan(stage, files, target, modifiers);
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
                       QWidget* parent) {
    const Plan planned = plan(stage, files, target, modifiers);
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

}  // namespace usdcc::usd::file_drop
