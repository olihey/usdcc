#pragma once

#include "usdcc/core/settings.h"
#include "usdcc/usd/mesh_import.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/sdf/path.h>

#include <QString>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QWidget;

namespace usdcc::usd {

class StageManager;
class UndoManager;

// Importing a file onto a stage as one undo step (docs/done/MESH_IMPORT.md §4–§5), and File
// > Import... (§9). mesh_import.h does the converting.
namespace mesh_import {

// Settings > Import (§9): the default mode, materials, emission, units fix and folder name.
void defineImportSettings(core::Settings& settings = core::Settings::instance());
// The options those settings give, the folder left empty (defaultFolder()).
Options optionsFromSettings();

// Where an import goes for this selection (§5): under the one selected prim, else the
// stage's default prim, else the root. In variant edit mode, as the Create menu's target.
// `problem` says why not, when it can't go there.
struct Target {
    PXR_NS::SdfPath parent;
    QString problem;
};
Target importTarget(const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& selection);

struct Imported {
    QString error;               // empty when it worked
    PXR_NS::SdfPath prim;        // the new prim
    Conversion conversion;       // for Mode::Convert and Mode::Copy
    std::string assetPath;       // as the reference names it; empty for Mode::Copy
    QString correction;          // "Y-up, 1 m → Z-up, 1 cm", empty when none was applied
    // The stage's range after the import, when the import set it: a stage with no range of its
    // own gets the frames the file plays on.
    std::optional<TimeRange> stageRange;
    QString became;              // what the notification says it is, when that's no reference
    bool ok() const { return error.isEmpty(); }
};

// Converts `source` (Mode::Convert) and makes the prim under `parent`, as one undo step
// named "Import <name>". With Mode::Copy the prim holds the file's meshes and materials
// themselves, in the edit target, and only the textures are files. A stage with no start
// and end time code gets the file's, in the same step. A USD file is never
// converted or copied: it gets a reference whatever the mode. Undo takes the prim away,
// not the files the conversion wrote.
Imported importAsset(UndoManager& undo, const StageRefPtr& stage, const std::string& source,
                     const PXR_NS::SdfPath& parent, const Options& options);
// The second half of it, on the UI thread, after convert() has run elsewhere: `conversion`
// is its result for Mode::Convert or Mode::Copy, null to reference `source` itself.
Imported place(UndoManager& undo, const StageRefPtr& stage, const std::string& source, const PXR_NS::SdfPath& parent,
               const Options& options, const Conversion* conversion);

// The layers an import writes: the edit target's, and the one that gets the stage's range. A
// step around several imports records both (UndoManager::applyAcrossLayers()).
std::vector<PXR_NS::SdfLayerHandle> layersOfImport(const StageRefPtr& stage);

// Several files placed under `parent` as one undo step ("Import 3 Files"), each after its
// convert() (`conversions[i]`, null to reference that file as it is). One result per file,
// in order; a failed conversion is a failed result, and the others still go in.
std::vector<Imported> placeAll(UndoManager& undo, const StageRefPtr& stage, const std::vector<std::string>& sources,
                               const PXR_NS::SdfPath& parent, const Options& options,
                               const std::vector<const Conversion*>& conversions);

// What the notification says (§9): "Helmet.glb → /World/Helmet: 3 textures, Y-up, 1 m → Z-up, 1 cm".
QString summary(const std::string& source, const Imported& imported);

// One file of several converted together.
struct ConvertJob {
    std::string source;
    bool converted = false;  // false: it's referenced as it is, and nothing is converted
    std::string folder;      // where its files go
    Options options;         // with its own mode
};
using Conversions = std::vector<std::shared_ptr<Conversion>>;
// The conversions of `jobs`, in order: null for a job that converts nothing. It touches no
// open stage, so it can run off the UI thread. What a plugin throws is that job's failed
// conversion.
Conversions convertAll(const std::vector<ConvertJob>& jobs);
// convertAll() off the UI thread, behind a progress dialog that shows only when it takes a
// while, then `done` on the UI thread: with nothing when it failed. False, with nothing
// started, while another import runs: one at a time, as Open Stage does.
bool convertInBackground(const std::vector<ConvertJob>& jobs, QWidget* parent,
                         std::function<void(const std::optional<Conversions>&)> done);
// One notification for the files placed (`results[i]` is `sources[i]`'s), titled `title`,
// and the new prims selected.
void report(StageManager& stageManager, const StageRefPtr& stage, const std::vector<std::string>& sources,
            const std::vector<Imported>& results, const std::string& title = "Imported");

// File > Import... (§9): one or more files, the options dialog, the conversion off the UI thread, then
// the prim, selected, and a notification. Imports into `stageManager`'s current stage.
void importInteractively(StageManager& stageManager, UndoManager& undo, QWidget* parent);

// Re-import (§7), from an arc's ⋮ menu or the Dependencies panel: converts the source of the
// layer at `layerPath` again off the UI thread, then reloads the layer and says what came
// in. Not an undo step: it changes files, not the stage. Does nothing while one runs.
void reimportInteractively(const std::string& layerPath, QWidget* parent);
// The ⋮ menu's and the Dependencies panel's entry: "Re-import", its tooltip saying why
// it's disabled or that the source has changed. Empty when it isn't a conversion.
QString reimportTip(const Provenance& provenance);

}  // namespace mesh_import
}  // namespace usdcc::usd
