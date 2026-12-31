#include "usdcc/usd/mesh_import_actions.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/core/worker.h"
#include "usdcc/usd/asset_picker.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/import_options_panel.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/pcp/mapFunction.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/layerOffset.h>
#include <pxr/usd/usd/editTarget.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>

namespace usdcc::usd::mesh_import {

namespace {
USDCC_DECLARE_TR_FUNCTION("usdcc::usd::mesh_import")
using usdcc::core::qs;

constexpr const char* kCategory = "Import";
constexpr const char* kModeKey = "Import/mode";
constexpr const char* kMaterialsKey = "Import/materials";
constexpr const char* kFixUnitsKey = "Import/fixUnits";
constexpr const char* kEmissionKey = "Import/emission";
constexpr const char* kFolderNameKey = "Import/folderName";

// The settings' choices, as the dialog shows them.
constexpr const char* kModeConvert = "Import (convert)";
constexpr const char* kModeReference = "Reference the file";
constexpr const char* kModeCopy = "Copy into the stage";
constexpr const char* kMaterialsBoth = "Both";
constexpr const char* kMaterialsPreview = "Preview surface";
constexpr const char* kMaterialsMaterialX = "MaterialX";
constexpr const char* kEmissionFile = "As the file shows it";
constexpr const char* kEmissionPhysical = "Physical (1000 nits)";

std::string fileName(const std::string& path) { return std::filesystem::path(path).filename().string(); }

// One import at a time, as Open Stage does.
bool s_busy = false;

// A conversion on a worker thread, where an exception ends the app: one a file-format plugin
// or a converter throws fails the import instead.
template <typename Convert>
Conversion caught(Convert&& run) {
    try {
        return run();
    } catch (const std::exception& error) {
        Conversion failed;
        failed.error = tr("The conversion failed: %1").arg(QString::fromUtf8(error.what()));
        return failed;
    } catch (...) {
        Conversion failed;
        failed.error = tr("The conversion failed");
        return failed;
    }
}
}  // namespace

void defineImportSettings(core::Settings& settings) {
    using core::SettingType;
    settings.define({.key = kModeKey,
                     .category = kCategory,
                     .group = "Files",
                     .label = "Mode",
                     .description = "Import (convert) writes the file as .usdc beside the stage, with its textures as "
                                    "files, and references that: every reader can open it. Reference the file "
                                    "references the source itself, which needs its plugin wherever the stage is "
                                    "opened. Copy into the stage builds its meshes and materials in the layer "
                                    "being edited, with no .usdc: only its textures are written as files. A USD "
                                    "file is always just referenced.",
                     .type = SettingType::Choice,
                     .defaultValue = std::string(kModeConvert),
                     .choices = {kModeConvert, kModeReference, kModeCopy}});
    settings.define({.key = kFolderNameKey,
                     .category = kCategory,
                     .group = "Files",
                     .label = "Folder",
                     .description = "Where a conversion goes, beside the layer being edited: <folder>/<file's name>/.",
                     .type = SettingType::String,
                     .defaultValue = std::string("imported"),
                     .refuses = [](const core::SettingValue& value) -> std::string {
                         const std::string* text = std::get_if<std::string>(&value);
                         if (!text || text->empty()) return "A folder name is needed";
                         if (text->find_first_of("/\\:") != std::string::npos) return "Just a name, without / or \\";
                         return {};
                     }});
    settings.define({.key = kMaterialsKey,
                     .category = kCategory,
                     .group = "Materials",
                     .label = "Keep",
                     .description = "The plugins write each material twice: as a UsdPreviewSurface, which Storm, usdz "
                                    "and most applications read, and as OpenPBR MaterialX, for renderers with "
                                    "MaterialX. A conversion can keep one of them.",
                     .type = SettingType::Choice,
                     .defaultValue = std::string(kMaterialsBoth),
                     .choices = {kMaterialsBoth, kMaterialsPreview, kMaterialsMaterialX}});
    settings.define({.key = kEmissionKey,
                     .category = kCategory,
                     .group = "Materials",
                     .label = "Emission",
                     .description = "glTF and OBJ have no physical unit for emission, and their readers write "
                                    "OpenPBR's emission_luminance as 1000 nits, for a physical camera: Storm and "
                                    "renderers without exposure show an emissive texture white. As the file shows it "
                                    "divides that by 1000, as glTF viewers and the preview surface show it. Physical "
                                    "keeps 1000, for physically lit scenes.",
                     .type = SettingType::Choice,
                     .defaultValue = std::string(kEmissionFile),
                     .choices = {kEmissionFile, kEmissionPhysical}});
    settings.define({.key = kFixUnitsKey,
                     .category = kCategory,
                     .group = "Placing",
                     .label = "Fix units and axis",
                     .description = "When a file's up axis or units differ from the stage's (glTF is Y-up, in metres), "
                                    "the new prim gets xformOp:transform:importCorrection, so it stands up and is "
                                    "the right size.",
                     .type = SettingType::Bool,
                     .defaultValue = true});
}

Options optionsFromSettings() {
    const core::Settings& settings = core::Settings::instance();
    Options options;
    const std::string mode = settings.get<std::string>(kModeKey, kModeConvert);
    options.mode = mode == kModeReference ? Mode::Reference : mode == kModeCopy ? Mode::Copy
                                                                                : Mode::Convert;
    const std::string materials = settings.get<std::string>(kMaterialsKey, kMaterialsBoth);
    options.materials = materials == kMaterialsPreview     ? Materials::PreviewSurface
                        : materials == kMaterialsMaterialX ? Materials::MaterialX
                                                           : Materials::Both;
    options.fixUnits = settings.get<bool>(kFixUnitsKey, true);
    options.emission =
        settings.get<std::string>(kEmissionKey, kEmissionFile) == kEmissionPhysical ? Emission::Physical : Emission::AsFile;
    return options;
}

Target importTarget(const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& selection) {
    if (!stage) return {{}, tr("There's no stage to import into")};
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    if (selection.size() != 1 && !stage->variantEdit()) {
        const PXR_NS::UsdPrim defaultPrim = usdStage->GetDefaultPrim();
        if (defaultPrim && prim_actions::whyNotCreateUnder(defaultPrim).isEmpty()) return {defaultPrim.GetPath(), {}};
    }
    const prim_actions::CreateTarget target = prim_actions::createTarget(stage, selection);
    return {target.parent, target.problem};
}

namespace {

// The layer an import gives the stage's range to. The root layer, one of the two USD reads it
// from, or the session layer for an import into that, which leaves the files alone.
PXR_NS::SdfLayerHandle rangeLayer(const PXR_NS::UsdStageRefPtr& stage) {
    const PXR_NS::SdfLayerHandle session = stage->GetSessionLayer();
    return session && stage->GetEditTarget().GetLayer() == session ? session : stage->GetRootLayer();
}

// Whether the stage has no start and no end time code, so that an import gives it some.
bool wantsRange(const PXR_NS::UsdStageRefPtr& stage) {
    for (const PXR_NS::SdfLayerHandle& layer : {stage->GetRootLayer(), stage->GetSessionLayer()}) {
        if (layer && (layer->HasStartTimeCode() || layer->HasEndTimeCode())) return false;
    }
    return rangeLayer(stage)->PermissionToEdit();
}

// `frames` of a file at `rate` time codes per second, as the stage plays them, in whole frames.
// `offset` is the edit target's, which a reference in it goes through.
TimeRange onStage(const TimeRange& frames, double rate, const PXR_NS::UsdStageRefPtr& stage,
                  const PXR_NS::SdfLayerOffset& offset) {
    const double scale = rate > 0 ? timeCodesPerSecond(stage) / rate : 1.0;
    const TimeRange range = ordered({offset * (frames.start * scale), offset * (frames.end * scale)});
    // A file's times can be floats: 3.0333333 seconds is frame 72.8, and 10 seconds may be
    // 240.00001.
    constexpr double kRounding = 1e-3;
    return {std::floor(range.start + kRounding), std::ceil(range.end - kRounding)};
}

// place(), with `givesRange` saying whether the stage's range is the import's to set. An earlier
// file of the same import may have set it, and it's then widened.
Imported placeOne(UndoManager& undo, const StageRefPtr& stage, const std::string& source, const PXR_NS::SdfPath& parent,
                  const Options& options, const Conversion* conversion, bool givesRange) {
    Imported result;
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    if (const QString why = prim_actions::whyNotCreateUnder(usdStage->GetPrimAtPath(parent)); !why.isEmpty()) {
        result.error = why;
        return result;
    }
    const PXR_NS::SdfLayerHandle editLayer = usdStage->GetEditTarget().GetLayer();

    PXR_NS::TfToken upAxis;
    double metersPerUnit = 1.0;
    std::optional<TimeRange> frames;
    double rate = kDefaultTimeCodesPerSecond;
    // A Mode::Copy conversion: its layer is copied in, and there's no file to reference.
    const PXR_NS::SdfLayerRefPtr copied = conversion ? conversion->layer : nullptr;
    if (conversion) {
        result.conversion = *conversion;
        upAxis = conversion->upAxis;
        metersPerUnit = conversion->metersPerUnit;
        frames = conversion->frames;
        rate = conversion->timeCodesPerSecond;
        if (copied) {
            // What a reference would have done for it, and a copy doesn't.
            if (copied->GetRootPrims().size() > 1) {
                result.conversion.warnings.push_back(
                    tr("Only %1 was copied: the file's other root prims weren't").arg(qs(copied->GetDefaultPrim().GetString())));
            }
        } else {
            result.assetPath = assetPathFor(editLayer, conversion->layerPath);
        }
    } else {
        // Referenced as it is: its units are what its plugin reads, which the stage reads too.
        const PXR_NS::SdfLayerRefPtr layer = PXR_NS::SdfLayer::FindOrOpen(source);
        if (!layer) {
            result.error = tr("Couldn't read %1: see the log").arg(qs(source));
            return result;
        }
        sourceUnits(layer, source, &upAxis, &metersPerUnit);
        frames = animatedRange(layer);
        rate = layer->GetTimeCodesPerSecond();
        result.assetPath = assetPathFor(editLayer, source);
    }
    const PXR_NS::TfToken stageUp = PXR_NS::UsdGeomGetStageUpAxis(usdStage);
    const double stageUnits = PXR_NS::UsdGeomGetStageMetersPerUnit(usdStage);
    PXR_NS::GfMatrix4d matrix(1.0);
    if (options.fixUnits) {
        matrix = correction(upAxis, metersPerUnit, stageUp, stageUnits);
        result.correction = correctionText(upAxis, metersPerUnit, stageUp, stageUnits);
    }

    const PXR_NS::TfToken name = primName(usdStage, parent, source);
    PXR_NS::SdfPath made;
    const PXR_NS::SdfLayerHandle ranged = rangeLayer(usdStage);
    if (!undo.applyAcrossLayers(stage, layersOfImport(stage), tr("Import %1").arg(qs(name.GetString())), [&]() {
            made = copied ? authorCopy(usdStage, parent, name, copied, result.conversion.folder, matrix)
                          : author(usdStage, parent, name, result.assetPath, options.payload, matrix);
            if (made.IsEmpty()) return false;
            if (givesRange && frames) {
                // A copy is made at the stage's own time, whatever the edit target's offset.
                const PXR_NS::SdfLayerOffset offset =
                    copied ? PXR_NS::SdfLayerOffset() : usdStage->GetEditTarget().GetMapFunction().GetTimeOffset();
                TimeRange range = onStage(*frames, rate, usdStage, offset);
                if (hasAuthoredTimeRange(usdStage)) range = united(stageTimeRange(usdStage), range);
                ranged->SetStartTimeCode(range.start);
                ranged->SetEndTimeCode(range.end);
                result.stageRange = range;
            }
            return true;
        })) {
        result.error = tr("Couldn't make %1 under %2").arg(qs(name.GetString()), qs(parent.GetString()));
        return result;
    }
    result.prim = made;
    stage->primCreated(made);
    return result;
}

}  // namespace

std::vector<PXR_NS::SdfLayerHandle> layersOfImport(const StageRefPtr& stage) {
    return {stage->usdStage()->GetEditTarget().GetLayer(), rangeLayer(stage->usdStage())};
}

Imported place(UndoManager& undo, const StageRefPtr& stage, const std::string& source, const PXR_NS::SdfPath& parent,
               const Options& options, const Conversion* conversion) {
    return placeOne(undo, stage, source, parent, options, conversion, wantsRange(stage->usdStage()));
}

Imported importAsset(UndoManager& undo, const StageRefPtr& stage, const std::string& source,
                     const PXR_NS::SdfPath& parent, const Options& options) {
    Imported result;
    if (!stage) {
        result.error = tr("There's no stage to import into");
        return result;
    }
    if (options.mode == Mode::Reference || isUsdFile(source)) return place(undo, stage, source, parent, options, nullptr);
    if (!canImport(source)) {
        result.error = tr("No plugin reads %1").arg(qs(fileName(source)));
        return result;
    }
    const std::string folder =
        options.folder.empty() ? defaultFolder(stage->usdStage()->GetEditTarget().GetLayer(), source) : options.folder;
    const Conversion conversion = convert(source, folder, options);
    if (!conversion.ok()) {
        result.error = conversion.error;
        result.conversion = conversion;
        return result;
    }
    return place(undo, stage, source, parent, options, &conversion);
}

QString summary(const std::string& source, const Imported& imported) {
    if (!imported.became.isEmpty()) return tr("%1 → %2: %3").arg(qs(fileName(source)), qs(imported.prim.GetString()), imported.became);
    QStringList parts;
    const size_t textures = imported.conversion.textures.size();
    const bool copied = bool(imported.conversion.layer);
    if (copied) parts << tr("copied into the stage");
    if (!imported.conversion.layerPath.empty() || (copied && textures > 0)) {
        parts << (textures == 1 ? tr("1 texture") : tr("%1 textures").arg(textures));
    } else if (!copied) {
        parts << tr("referenced as it is");
    }
    if (!imported.correction.isEmpty()) parts << imported.correction;
    if (const int scaled = imported.conversion.emissionScaled; scaled > 0) {
        parts << (scaled == 1 ? tr("1 emission shown as in the file") : tr("%1 emissions shown as in the file").arg(scaled));
    }
    if (imported.stageRange) parts << tr("the stage plays frames %1 to %2").arg(imported.stageRange->start).arg(imported.stageRange->end);
    QString text = tr("%1 → %2: %3").arg(qs(fileName(source)), qs(imported.prim.GetString()), parts.join(QStringLiteral(", ")));
    for (const QString& warning : imported.conversion.warnings) text += QLatin1Char('\n') + warning;
    return text;
}

// --- File > Import... --------------------------------------------------------------------------

void report(StageManager& stageManager, const StageRefPtr& stage, const std::vector<std::string>& sources,
            const std::vector<Imported>& results, const std::string& title) {
    std::vector<PXR_NS::SdfPath> made;
    QStringList lines;
    QStringList failures;
    bool warned = false;
    for (size_t i = 0; i < results.size(); ++i) {
        if (results[i].ok()) {
            made.push_back(results[i].prim);
            lines << summary(sources[i], results[i]);
            warned |= !results[i].conversion.warnings.empty();
        } else {
            failures << tr("%1: %2").arg(qs(fileName(sources[i])), results[i].error);
        }
    }
    if (!made.empty()) stageManager.setSelectedPaths(stage, made);
    if (!failures.isEmpty()) {
        core::ToastRequest failed = core::ToastRequest::sticky();
        failed.kind = core::ToastKind::Error;
        failed.title = made.empty() ? "Import failed" : "Some files weren't imported";
        USDCC_LOG_TOAST_AS(core::LogLevel::Error, "usdcc.import", failed, "{}",
                           (failures + lines).join(QLatin1Char('\n')).toStdString());
        return;
    }
    core::ToastRequest done{.kind = warned ? core::ToastKind::Warning : core::ToastKind::Success, .title = title};
    USDCC_LOG_TOAST_AS(warned ? core::LogLevel::Warning : core::LogLevel::Info, "usdcc.import", done, "{}",
                       lines.join(QLatin1Char('\n')).toStdString());
}

namespace {

bool stillOpen(const StageManager& stageManager, const StageRefPtr& stage) {
    const std::vector<StageRefPtr>& stages = stageManager.stages();
    return std::find(stages.begin(), stages.end(), stage) != stages.end();
}

// What happens to each file.
struct Planned {
    std::string source;
    bool converted = false;  // false: referenced as it is
    std::string folder;      // where its files go; empty for a copy into a stage with no folder
    std::string taken;       // what would be written over there: the folder, or a copy's textures/
};

}  // namespace

std::vector<Imported> placeAll(UndoManager& undo, const StageRefPtr& stage, const std::vector<std::string>& sources,
                               const PXR_NS::SdfPath& parent, const Options& options,
                               const std::vector<const Conversion*>& conversions) {
    std::vector<Imported> results;
    // One undo step for all of them: a layer recorded here isn't recorded again by placeOne().
    const QString name = sources.size() == 1 ? tr("Import %1").arg(qs(folderNameFor(sources.front())))
                                             : tr("Import %1 Files").arg(sources.size());
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    const bool givesRange = wantsRange(usdStage);
    undo.applyAcrossLayers(stage, layersOfImport(stage), name, [&]() {
        for (size_t i = 0; i < sources.size(); ++i) {
            const Conversion* conversion = i < conversions.size() ? conversions[i] : nullptr;
            if (conversion && !conversion->ok()) {
                Imported failed;
                failed.error = conversion->error;
                failed.conversion = *conversion;
                results.push_back(failed);
                continue;
            }
            results.push_back(placeOne(undo, stage, sources[i], parent, options, conversion, givesRange));
        }
        return true;
    });
    // Each says the range all of them made.
    for (Imported& result : results) {
        if (result.stageRange) result.stageRange = stageTimeRange(usdStage);
    }
    return results;
}

void importInteractively(StageManager& stageManager, UndoManager& undo, QWidget* parent) {
    if (s_busy) return;
    const StageRefPtr stage = stageManager.currentStage();
    if (!stage) {
        QMessageBox::information(parent, tr("Import"), tr("Open or create a stage to import into first."));
        return;
    }
    const Target target = importTarget(stage, stageManager.selectedPaths(stage));
    if (!target.problem.isEmpty()) {
        QMessageBox::warning(parent, tr("Import"), target.problem);
        return;
    }

    // The files and how they come in, in one dialog: the options are the picker's Options
    // section, and follow the files chosen (§9).
    ImportOptionsPanel panel(stage, optionsFromSettings());
    AssetPickerOptions pick;
    pick.title = tr("Import into %1").arg(qs(target.parent.GetString()));
    pick.filters = fileFilters();
    pick.context = stage->usdStage()->GetPathResolverContext();
    pick.optionsPanel = &panel;
    pick.acceptLabel = tr("Import");
    std::vector<std::string> sources;
    QStringList readable;
    QStringList unreadable;
    for (const QString& picked : pickAssets(parent, pick)) {
        const std::string source = picked.toStdString();
        if (isUsdFile(source) || canImport(source)) {
            sources.push_back(source);
            readable << picked;
        } else {
            unreadable << QFileInfo(picked).fileName();
        }
    }
    if (!unreadable.isEmpty()) {
        QMessageBox::warning(parent, tr("Import"), tr("No plugin reads %1.").arg(unreadable.join(QStringLiteral(", "))));
    }
    if (sources.empty()) return;
    // The options are for the files that come in: with one left of several, its own folder.
    panel.setFiles(readable);
    if (const QString problem = panel.problem(); !problem.isEmpty()) {
        QMessageBox::warning(parent, tr("Import"), problem);
        return;
    }
    Options options = panel.options();

    // Which are converted, and where to.
    std::vector<Planned> plan;
    bool existing = false;
    std::error_code error;
    for (const std::string& source : sources) {
        Planned planned{source, false, {}, {}};
        if (options.mode != Mode::Reference && !isUsdFile(source)) {
            planned.converted = true;
            planned.folder = sources.size() == 1 || options.folder.empty()
                                 ? options.folder
                                 : (std::filesystem::path(options.folder) / folderNameFor(source)).generic_string();
            if (!planned.folder.empty()) {
                planned.taken = options.mode == Mode::Copy
                                    ? (std::filesystem::path(planned.folder) / "textures").generic_string()
                                    : planned.folder;
                existing |= std::filesystem::exists(planned.taken, error) && !std::filesystem::is_empty(planned.taken, error);
            }
        }
        plan.push_back(planned);
    }
    if (existing) {
        QMessageBox ask(QMessageBox::Question, tr("Import"),
                        sources.size() == 1 ? tr("%1 is there already.").arg(QDir::toNativeSeparators(qs(plan.front().taken)))
                                            : tr("Some of the folders are there already."),
                        QMessageBox::NoButton, parent);
        QPushButton* keep = ask.addButton(tr("Keep Both"), QMessageBox::AcceptRole);
        QPushButton* replace = ask.addButton(tr("Replace"), QMessageBox::DestructiveRole);
        ask.addButton(QMessageBox::Cancel);
        ask.setDefaultButton(keep);
        ask.exec();
        if (ask.clickedButton() == keep)
            options.existing = Existing::KeepBoth;
        else if (ask.clickedButton() == replace)
            options.existing = Existing::Replace;
        else
            return;
    }

    std::vector<ConvertJob> jobs;
    for (const Planned& planned : plan) {
        ConvertJob job;
        job.source = planned.source;
        job.converted = planned.converted;
        job.folder = planned.folder;
        job.options = options;
        jobs.push_back(job);
    }
    const PXR_NS::SdfPath into = target.parent;
    convertInBackground(jobs, parent,
                        [&stageManager, &undo, stage, sources, into, options](const std::optional<Conversions>& conversions) {
                            if (!conversions || !stillOpen(stageManager, stage)) {
                                std::vector<Imported> failed(sources.size());
                                for (Imported& each : failed) {
                                    each.error = conversions ? tr("The stage was closed while it converted") : tr("The import failed (the log says why)");
                                }
                                report(stageManager, stage, sources, failed);
                                return;
                            }
                            std::vector<const Conversion*> raw;
                            for (const auto& conversion : *conversions) raw.push_back(conversion.get());
                            report(stageManager, stage, sources, placeAll(undo, stage, sources, into, options, raw));
                        });
}

Conversions convertAll(const std::vector<ConvertJob>& jobs) {
    Conversions conversions;
    for (const ConvertJob& job : jobs) {
        conversions.push_back(job.converted ? std::make_shared<Conversion>(caught([&] {
            return convert(job.source, job.folder, job.options);
        }))
                                            : nullptr);
    }
    return conversions;
}

bool convertInBackground(const std::vector<ConvertJob>& jobs, QWidget* parent,
                         std::function<void(const std::optional<Conversions>&)> done) {
    if (s_busy) return false;
    // Off the UI thread: reading a big file takes a while. The dialog shows only if it does.
    s_busy = true;
    auto* progress = new QProgressDialog(
        jobs.size() == 1 ? tr("Importing %1...").arg(qs(fileName(jobs.front().source)))
                         : tr("Importing %1 files...").arg(jobs.size()),
        QString(), 0, 0, parent);
    progress->setWindowTitle(tr("Import"));
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(400);
    progress->setAttribute(Qt::WA_DeleteOnClose);
    QPointer<QProgressDialog> shown(progress);
    core::runOnWorker(
        QCoreApplication::instance(), {.category = "usdcc.import", .what = "Importing", .ownThread = true},
        [jobs]() { return convertAll(jobs); },
        [shown, finished = std::move(done)](const std::optional<Conversions>& conversions) {
            s_busy = false;
            if (shown) shown->close();
            finished(conversions);
        });
    return true;
}

QString reimportTip(const Provenance& provenance) {
    if (!provenance.imported) return {};
    switch (sourceState(provenance)) {
        case SourceState::Missing: return tr("The source isn't there any more: %1").arg(qs(provenance.source));
        case SourceState::Changed: return tr("%1 has changed since it was imported").arg(qs(fileName(provenance.source)));
        case SourceState::Unchanged: break;
    }
    return tr("Convert %1 again, over the files it was imported to").arg(qs(fileName(provenance.source)));
}

void reimportInteractively(const std::string& layerPath, QWidget* parent) {
    if (s_busy) return;
    s_busy = true;
    auto* progress = new QProgressDialog(tr("Importing %1 again...").arg(qs(fileName(layerPath))), QString(), 0, 0, parent);
    progress->setWindowTitle(tr("Re-import"));
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(400);
    progress->setAttribute(Qt::WA_DeleteOnClose);
    QPointer<QProgressDialog> shown(progress);
    core::runOnWorker(
        QCoreApplication::instance(), {.category = "usdcc.import", .what = "Importing again", .ownThread = true},
        [layerPath]() { return std::make_shared<Conversion>(caught([&] { return reimport(layerPath); })); },
        [layerPath, shown](const std::optional<std::shared_ptr<Conversion>>& result) {
            s_busy = false;
            std::shared_ptr<Conversion> conversion = result ? *result : nullptr;
            if (!conversion) {
                conversion = std::make_shared<Conversion>();
                conversion->error = tr("the import failed (the log says why)");
            }
            if (shown) shown->close();
            if (!conversion->ok()) {
                core::ToastRequest failed = core::ToastRequest::sticky();
                failed.kind = core::ToastKind::Error;
                failed.title = "Re-import failed";
                USDCC_LOG_TOAST_AS(core::LogLevel::Error, "usdcc.import", failed, "Couldn't import {} again: {}",
                                   fileName(layerPath), conversion->error.toStdString());
                return;
            }
            reloadConverted(layerPath);
            QString text = tr("%1: %2").arg(qs(fileName(layerPath)),
                                            conversion->textures.size() == 1
                                                ? tr("1 texture")
                                                : tr("%1 textures").arg(conversion->textures.size()));
            for (const QString& warning : conversion->warnings) text += QLatin1Char('\n') + warning;
            const bool warned = !conversion->warnings.empty();
            core::ToastRequest done{.kind = warned ? core::ToastKind::Warning : core::ToastKind::Success,
                                    .title = "Imported again"};
            USDCC_LOG_TOAST_AS(warned ? core::LogLevel::Warning : core::LogLevel::Info, "usdcc.import", done, "{}",
                               text.toStdString());
        });
}

}  // namespace usdcc::usd::mesh_import
