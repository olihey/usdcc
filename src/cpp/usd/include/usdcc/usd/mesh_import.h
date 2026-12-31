#pragma once

#include "usdcc/usd/time_range.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>

#include <QString>
#include <QStringList>

#include <optional>
#include <string>
#include <vector>

// Bringing glTF, OBJ, PLY, STL and other files the OpenUSD file format plugins
// read into a stage (docs/done/MESH_IMPORT.md). This part has no UI and no undo:
// mesh_import_actions.h makes it one undo step, and the dialog asks for it.
namespace usdcc::usd::mesh_import {

// --- File formats (§1): what the registry reads ----------------------------------------------

// Every extension an SdfFileFormat is registered for, lower case and sorted
// ("abc", "glb", "gltf", "obj", ..., "usd", "usda", "usdc", "usdz").
std::vector<std::string> readableExtensions();
// The ones that aren't USD's own, which an import converts.
std::vector<std::string> importExtensions();
// True for usd, usda, usdc and usdz (by extension, ignoring case).
bool isUsdFile(const std::string& path);
// True if a file format plugin reads it and it isn't a USD file.
bool canImport(const std::string& path);
// File dialog filters: everything readable first, then USD files, then one per other
// format, by the plugin's description ("glTF (*.gltf *.glb)"). With `usdOnly`, only the
// USD filter, for places that need a USD layer (a sublayer).
QStringList fileFilters(bool usdOnly = false);

// --- Options (§9) ----------------------------------------------------------------------------

enum class Mode {
    Convert,    // write .usdc and textures into the project, reference that (the default)
    Reference,  // reference the source itself, through its plugin
    Copy,       // build its prims in the stage's edit target, with no .usdc: only textures are written
};
enum class Materials {
    Both,            // UsdPreviewSurface and OpenPBR MaterialX, as the plugins write them
    PreviewSurface,  // only the UsdPreviewSurface network
    MaterialX,       // only the MaterialX one
};
// OpenPBR's emission (§6): Adobe's glTF and OBJ readers set emission_luminance to a fixed
// 1000 nits, for a physical camera, which shows an emissive texture white in Storm.
enum class Emission {
    AsFile,    // 1000 divided back to 1: as the preview surface and glTF viewers show it (the default)
    Physical,  // left at Adobe's 1000 nits
};
// When the files a conversion would write are there already.
enum class Existing {
    KeepBoth,  // write next to them, as Helmet1 (the default)
    Replace,   // overwrite them
    Fail,      // refuse, with nothing written
};

struct Options {
    Mode mode = Mode::Convert;
    Materials materials = Materials::Both;
    Emission emission = Emission::AsFile;
    // Put a correction on the new prim when the file's upAxis or metersPerUnit differs
    // from the stage's (§5).
    bool fixUnits = true;
    // Add a payload rather than a reference. Mode::Copy has neither.
    bool payload = false;
    // Where the converted files go. Empty: defaultFolder().
    std::string folder;
    Existing existing = Existing::KeepBoth;
};

const char* modeKey(Mode mode);            // "convert", "reference", "copy"
const char* materialsKey(Materials m);     // "both", "preview", "materialx"
const char* emissionKey(Emission e);       // "file", "physical"
bool parseMode(const std::string& key, Mode* mode);
bool parseMaterials(const std::string& key, Materials* materials);
bool parseEmission(const std::string& key, Emission* emission);

// The mode an import of `path` starts with, given the one Settings > Import prefers: an
// Alembic file is referenced, as it's often big and animated (§8); the rest as preferred.
Mode suggestedMode(const std::string& path, Mode preferred);

// True for the formats whose reader writes the fixed 1000 nits (glTF, GLB, OBJ), where
// Options::emission applies. FBX's reader can carry a file's own luminance, so it isn't one.
bool hasAdobeEmission(const std::string& path);
// Divides each emissionLuminance / emission_luminance of exactly 1000 in `layer` by 1000,
// leaving any other value as it is. Returns how many it changed.
int scaleAdobeEmission(const PXR_NS::SdfLayerHandle& layer);
// For a copy of `source` in memory that is only looked at: Emission::AsFile, and the up axis and
// units it doesn't say (§5) as its format has them. Nothing for a USD file.
void correctCopy(const PXR_NS::SdfLayerHandle& layer, const std::string& source);

// --- Converting (§4) -------------------------------------------------------------------------

// The folder a conversion of `source` writes into by default: <folder of `layer`>/<folderName>/<stem>,
// with folderName from the Import/folderName setting ("imported"). Empty when `layer` is
// anonymous or not a local file, as there's no folder to put it beside.
std::string defaultFolder(const PXR_NS::SdfLayerHandle& layer, const std::string& source);

struct Conversion {
    QString error;              // empty when it worked
    std::string layerPath;      // the written .usdc, absolute; empty for Mode::Copy
    // Mode::Copy: what the plugin read, in memory, its textures' paths "./textures/<name>",
    // for authorCopy().
    PXR_NS::SdfLayerRefPtr layer;
    // The folder the files are in (after Existing::KeepBoth picked one). Empty for a
    // Mode::Copy that wrote no textures.
    std::string folder;
    std::vector<std::string> textures;  // the written texture files, absolute
    std::vector<QString> warnings;      // one line each: a texture it couldn't read, ...
    int emissionScaled = 0;             // luminances Emission::AsFile divided by 1000
    // The source's own up axis and units, as the plugin wrote them or, when it wrote
    // none, the format's convention (§5).
    PXR_NS::TfToken upAxis;
    double metersPerUnit = 1.0;
    // What the source plays, in its own time codes, and how many of those are a second
    // (animatedRange()).
    std::optional<TimeRange> frames;
    double timeCodesPerSecond = kDefaultTimeCodesPerSecond;
    bool ok() const { return error.isEmpty(); }
};

// Reads `source` through its plugin, writes `<folder>/<stem>.usdc` with its textures in
// `<folder>/textures/`, the asset paths rewritten to them, the networks `options` names
// kept, and where it came from in customLayerData["usdcc:import"] (§7). Writes into a
// temporary folder beside it and moves that into place at the end, so a failure leaves
// nothing behind. Safe to call off the UI thread: it touches no open stage.
//
// With Mode::Copy it writes no .usdc: the layer stays in memory, in Conversion::layer, and
// only `<folder>/textures/` is written, which is then all Existing is about. `folder` may be
// empty for a file with no textures; one with textures fails without it. A texture that
// can't be written out is named by its absolute path, as the copy isn't beside the source.
Conversion convert(const std::string& source, const std::string& folder, const Options& options);

// Whether a conversion of `source` has textures to write out, and so needs a folder even
// with Mode::Copy (§3.1). It reads the file through its plugin to find out, which takes as
// long as the file is big. False for a file no plugin reads.
bool hasTexturesToWrite(const std::string& source);

// --- Re-import (§7) --------------------------------------------------------------------------

// Where a converted layer came from: its customLayerData["usdcc:import"].
struct Provenance {
    bool imported = false;  // the layer has it: it's a conversion
    std::string source;     // absolute
    int64_t size = 0;
    std::string modified;   // ISO 8601, UTC
    std::string sha256;
    Options options;        // the materials and emission it was converted with
};
Provenance provenance(const PXR_NS::SdfLayerHandle& layer);
// The layer at `layerPath` (an open one if there is, else read for it); none for a file
// that isn't a conversion.
Provenance provenanceOf(const std::string& layerPath);

enum class SourceState {
    Unchanged,  // the same size and modification time
    Changed,    // either differs: a re-import would bring something new
    Missing,    // not where it was
};
SourceState sourceState(const Provenance& provenance);

// Converts the source of the layer at `layerPath` again, with the options it was
// converted with, over the same folder. The stage's own edits stay: they're in the
// stage, not in that folder. Touches no open stage, so it can run off the UI thread;
// reloadConverted() then shows it.
Conversion reimport(const std::string& layerPath);
// Reloads the layer at `layerPath`, if it's open, so the stages using it show what a
// re-import wrote. On the UI thread.
void reloadConverted(const std::string& layerPath);

// --- Placing it on a stage (§5) --------------------------------------------------------------

// The file's up axis and units, as convert() decides them, without converting: from the
// layer's metadata, else the format's convention.
void sourceUnits(const PXR_NS::SdfLayerHandle& layer, const std::string& source, PXR_NS::TfToken* upAxis,
                 double* metersPerUnit);

// The time codes a file plays: its start to its end time code, else its first to its last time
// sample. None for a file with neither, or with a range of no length.
std::optional<TimeRange> animatedRange(const PXR_NS::SdfLayerHandle& layer);

// The matrix that turns a file with `fromUp`/`fromMetersPerUnit` into the stage's
// `toUp`/`toMetersPerUnit`: a scale, then +-90 degrees about X between Y-up and Z-up.
// Identity when they agree.
PXR_NS::GfMatrix4d correction(const PXR_NS::TfToken& fromUp, double fromMetersPerUnit, const PXR_NS::TfToken& toUp,
                              double toMetersPerUnit);
// "Z-up, 1 cm".
QString unitsText(const PXR_NS::TfToken& upAxis, double metersPerUnit);
// "Y-up, 1 m → Z-up, 1 cm", or empty when nothing changes.
QString correctionText(const PXR_NS::TfToken& fromUp, double fromMetersPerUnit, const PXR_NS::TfToken& toUp,
                       double toMetersPerUnit);

// The name of the folder a conversion of `source` gets: its stem as an identifier ("Helmet").
std::string folderNameFor(const std::string& source);

// The new prim's name: the file's stem as a valid identifier, unique among `parent`'s children.
PXR_NS::TfToken primName(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfPath& parent, const std::string& source);

// How a layer should name `file`: relative to `layer` ("./imported/Helmet/Helmet.usdc")
// when the layer is a saved local file on the same volume, else absolute.
std::string assetPathFor(const PXR_NS::SdfLayerHandle& layer, const std::string& file);

// The edit itself, in the stage's edit target, with no undo: an Xform `name` under `parent`
// with kind = component, a reference (or payload) to `assetPath`, and, unless `matrix` is
// the identity, xformOp:transform:importCorrection. Returns the new prim's path, or empty.
PXR_NS::SdfPath author(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfPath& parent, const PXR_NS::TfToken& name,
                       const std::string& assetPath, bool payload, const PXR_NS::GfMatrix4d& matrix);

// The same prim built in the edit target rather than referenced (§3), with no undo: the
// default prim of `source`, a layer convert() read for Mode::Copy, is copied onto an Xform
// `name` under `parent` with its children, and made a component. Paths inside the copy
// follow it; its "./textures/<name>" asset paths name the files in `folder` as the edit
// target's layer names them. Its animation keeps its speed: the times are scaled when the
// two frame rates differ. The correction goes first, before the file's own ops. Returns the
// new prim's path, or empty.
PXR_NS::SdfPath authorCopy(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfPath& parent,
                           const PXR_NS::TfToken& name, const PXR_NS::SdfLayerHandle& source, const std::string& folder,
                           const PXR_NS::GfMatrix4d& matrix);

// The name of the correction op's suffix, and its full attribute name.
inline constexpr const char* kCorrectionSuffix = "importCorrection";
inline constexpr const char* kCorrectionOp = "xformOp:transform:importCorrection";
// customLayerData's key for where a converted layer came from (§7).
inline constexpr const char* kProvenanceKey = "usdcc:import";

}  // namespace usdcc::usd::mesh_import
