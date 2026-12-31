#include "usdcc/usd/mesh_import.h"

#include "usdcc/core/qt_text.h"
#include "usdcc/core/settings.h"
#include "usdcc/usd/prim_copy.h"

#include <pxr/base/gf/rotation.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/kind/registry.h>
#include <pxr/usd/pcp/mapFunction.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/attributeSpec.h>
#include <pxr/usd/sdf/copyUtils.h>
#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/sdf/valueTypeName.h>
#include <pxr/usd/usd/editTarget.h>
#include <pxr/usd/usd/modelAPI.h>
#include <pxr/usd/usd/payloads.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/references.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformable.h>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QUuid>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <system_error>

namespace fs = std::filesystem;

namespace usdcc::usd::mesh_import {

using PXR_NS::TfStringStartsWith;
using PXR_NS::TfStringToUpper;

namespace {
USDCC_DECLARE_TR_FUNCTION("usdcc::usd::mesh_import")
using usdcc::core::qs;

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return text;
}

std::string extensionOf(const std::string& path) {
    // Not SdfFileFormat::GetFileExtension(): that keeps a package's inner file's.
    const std::string name = fs::path(path).filename().string();
    const size_t dot = name.rfind('.');
    return dot == std::string::npos ? std::string() : lower(name.substr(dot + 1));
}

std::string stemOf(const std::string& path) { return fs::path(path).stem().string(); }

// A file's stem as a prim or file name: "2 chairs" is "_2_chairs", keeping the digit
// TfMakeValidIdentifier() would turn into '_'.
std::string identifierOf(const std::string& path) {
    std::string stem = stemOf(path);
    if (!stem.empty() && std::isdigit(static_cast<unsigned char>(stem.front()))) stem.insert(stem.begin(), '_');
    return PXR_NS::TfMakeValidIdentifier(stem);
}

const std::set<std::string>& usdExtensions() {
    static const std::set<std::string> extensions = {"usd", "usda", "usdc", "usdz"};
    return extensions;
}

// The name a filter shows for a format, by any of its extensions. SdfFileFormat has no
// description of its own, so the formats usdcc knows of are named here; another is
// called by its extension.
std::string formatName(const std::set<std::string>& extensions) {
    static const std::map<std::string, std::string> names = {
        {"gltf", "glTF"},
        {"obj", "OBJ"},
        {"ply", "PLY"},
        {"stl", "STL"},
        {"abc", "Alembic"},
        {"fbx", "FBX"},
        {"spz", "Gaussian splats"},
        {"drc", "Draco"},
        {"mtlx", "MaterialX"},
        {"sbsar", "Substance"},
        {"vdb", "OpenVDB"},
    };
    for (const std::string& extension : extensions) {
        if (auto found = names.find(extension); found != names.end()) return found->second;
    }
    return TfStringToUpper(*extensions.begin());
}

QString patternOf(const std::vector<std::string>& extensions) {
    QStringList patterns;
    for (const std::string& extension : extensions) patterns << QStringLiteral("*.") + qs(extension);
    return patterns.join(QLatin1Char(' '));
}

// The format's convention for what its files don't say (§5): glTF is Y-up in metres by
// its specification; OBJ and PLY are, by habit; STL is millimetres, Z-up, as CAD and 3D
// printing write it.
void conventionFor(const std::string& extension, PXR_NS::TfToken* upAxis, double* metersPerUnit) {
    if (usdExtensions().count(extension)) {
        // USD's own fallbacks, for a USD file that doesn't say.
        *upAxis = PXR_NS::UsdGeomGetFallbackUpAxis();
        *metersPerUnit = PXR_NS::UsdGeomLinearUnits::centimeters;
    } else if (extension == "stl") {
        *upAxis = PXR_NS::UsdGeomTokens->z;
        *metersPerUnit = 0.001;
    } else {
        *upAxis = PXR_NS::UsdGeomTokens->y;
        *metersPerUnit = 1.0;
    }
}

// A file name that's safe to write: no folders, nothing odd.
std::string safeFileName(std::string name) {
    // Adobe's OBJ reader prefixes a texture beside the file with "direct-".
    if (TfStringStartsWith(name, "direct-")) name = name.substr(7);
    for (char& c : name) {
        const bool ok = std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_';
        if (!ok) c = '_';
    }
    while (!name.empty() && name.front() == '.') name.erase(name.begin());
    return name.empty() ? std::string("texture") : name;
}

// The name of the file an asset path means: the inner file of a package path
// ("Helmet.glb[base.png]" is base.png), else its own.
std::string assetFileName(const std::string& path) {
    std::string inner = path;
    while (PXR_NS::ArIsPackageRelativePath(inner)) inner = PXR_NS::ArSplitPackageRelativePathInner(inner).second;
    return safeFileName(fs::path(inner).filename().string());
}

std::string sha256Of(const std::string& file) {
    QFile in(QString::fromStdString(file));
    if (!in.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&in)) return {};
    return hash.result().toHex().toStdString();
}

// Every attribute spec in `layer`, collected first so the caller can change them.
std::vector<PXR_NS::SdfPath> attributePaths(const PXR_NS::SdfLayerHandle& layer) {
    std::vector<PXR_NS::SdfPath> paths;
    layer->Traverse(PXR_NS::SdfPath::AbsoluteRootPath(), [&](const PXR_NS::SdfPath& path) {
        if (path.IsPropertyPath() && layer->GetAttributeAtPath(path)) paths.push_back(path);
    });
    return paths;
}

// Writes the textures `layer`'s asset values name into `textures`, and points the values
// at them ("./textures/base.png"). `source` anchors a relative path.
class TextureWriter {
public:
    // `source`: the file read, absolute, which a relative asset path is relative to.
    // `folder`: where the textures go; empty when there's nowhere, and needsFolder() then
    // says whether one was wanted. `anchorKept`: a value that stays as it is names its file
    // by an absolute path, for a layer that won't be beside `source`.
    TextureWriter(const std::string& source, const fs::path& folder, bool anchorKept, Conversion* result)
        : m_source(source), m_folder(folder), m_anchorKept(anchorKept), m_result(result) {}

    // A rewritten value, or the same one when it isn't an asset path or couldn't be written.
    PXR_NS::VtValue rewrite(const PXR_NS::VtValue& value) {
        if (value.IsHolding<PXR_NS::SdfAssetPath>()) {
            return PXR_NS::VtValue(rewrite(value.UncheckedGet<PXR_NS::SdfAssetPath>()));
        }
        if (value.IsHolding<PXR_NS::VtArray<PXR_NS::SdfAssetPath>>()) {
            PXR_NS::VtArray<PXR_NS::SdfAssetPath> array = value.UncheckedGet<PXR_NS::VtArray<PXR_NS::SdfAssetPath>>();
            for (PXR_NS::SdfAssetPath& item : array) item = rewrite(item);
            return PXR_NS::VtValue(array);
        }
        return value;
    }

    bool holdsAsset(const PXR_NS::VtValue& value) const {
        return value.IsHolding<PXR_NS::SdfAssetPath>() || value.IsHolding<PXR_NS::VtArray<PXR_NS::SdfAssetPath>>();
    }

private:
    PXR_NS::SdfAssetPath rewrite(const PXR_NS::SdfAssetPath& asset) {
        const std::string& path = asset.GetAssetPath();
        if (path.empty()) return asset;
        if (auto done = m_written.find(path); done != m_written.end()) return PXR_NS::SdfAssetPath(done->second);
        PXR_NS::ArResolver& resolver = PXR_NS::ArGetResolver();
        const std::string anchored = resolver.CreateIdentifier(path, PXR_NS::ArResolvedPath(m_source));
        const PXR_NS::SdfAssetPath kept = m_anchorKept ? PXR_NS::SdfAssetPath(anchored) : asset;
        if (path.find("<UDIM>") != std::string::npos) {
            m_result->warnings.push_back(tr("%1: a UDIM set is left where it is").arg(qs(path)));
            return kept;
        }
        if (m_folder.empty()) {
            m_needsFolder = true;
            return kept;
        }
        const PXR_NS::ArResolvedPath resolved = resolver.Resolve(anchored);
        std::shared_ptr<PXR_NS::ArAsset> in = resolved ? resolver.OpenAsset(resolved) : nullptr;
        std::shared_ptr<const char> bytes = in ? in->GetBuffer() : nullptr;
        if (!bytes) {
            m_result->warnings.push_back(tr("%1: couldn't read it, so it stays as it is").arg(qs(path)));
            return kept;
        }
        std::string name = assetFileName(path);
        // Two textures of one name from different places: base.png, base_1.png.
        for (int i = 1; m_taken.count(lower(name)); ++i) {
            const fs::path base(assetFileName(path));
            name = base.stem().string() + "_" + std::to_string(i) + base.extension().string();
        }
        const fs::path file = m_folder / name;
        std::ofstream out(file, std::ios::binary);
        out.write(bytes.get(), std::streamsize(in->GetSize()));
        if (!out) {
            m_result->warnings.push_back(tr("%1: couldn't write %2").arg(qs(path), qs(file.string())));
            return kept;
        }
        m_taken.insert(lower(name));
        m_files.push_back(name);
        const std::string written = "./textures/" + name;
        m_written[path] = written;
        return PXR_NS::SdfAssetPath(written);
    }

public:
    const std::vector<std::string>& files() const { return m_files; }
    // A texture was to be written, and there was no folder for it.
    bool needsFolder() const { return m_needsFolder; }

private:
    std::string m_source;
    fs::path m_folder;
    bool m_anchorKept = false;
    bool m_needsFolder = false;
    Conversion* m_result;
    std::map<std::string, std::string> m_written;  // asset path -> "./textures/<name>"
    std::set<std::string> m_taken;
    std::vector<std::string> m_files;
};

// What kind of network a material output feeds (§6).
enum class Network {
    Preview,
    MaterialX,
    Other
};
Network networkOf(const std::string& output) {
    if (TfStringStartsWith(output, "outputs:mtlx:")) return Network::MaterialX;
    if (output == "outputs:surface" || output == "outputs:displacement" || output == "outputs:volume") {
        return Network::Preview;
    }
    return Network::Other;
}

std::vector<PXR_NS::SdfPath> connections(const PXR_NS::SdfAttributeSpecHandle& attribute) {
    std::vector<PXR_NS::SdfPath> paths;
    const PXR_NS::SdfConnectionsProxy list = attribute->GetConnectionPathList();
    for (const auto& items : {list.GetExplicitItems(), list.GetPrependedItems(), list.GetAppendedItems(),
                              list.GetAddedItems()}) {
        for (const PXR_NS::SdfPath& path : items) paths.push_back(path);
    }
    return paths;
}

// Removes from each Material the outputs of the network `options` drops, and the material's
// children only those outputs lead into. Inputs on the material itself stay: the kept
// network may read them, and unread ones are harmless.
void pruneMaterials(const PXR_NS::SdfLayerHandle& layer, Materials materials) {
    if (materials == Materials::Both) return;
    const Network dropped = materials == Materials::PreviewSurface ? Network::MaterialX : Network::Preview;
    std::vector<PXR_NS::SdfPrimSpecHandle> found;
    layer->Traverse(PXR_NS::SdfPath::AbsoluteRootPath(), [&](const PXR_NS::SdfPath& path) {
        if (!path.IsPrimPath()) return;
        PXR_NS::SdfPrimSpecHandle spec = layer->GetPrimAtPath(path);
        if (spec && spec->GetTypeName() == "Material") found.push_back(spec);
    });
    for (const PXR_NS::SdfPrimSpecHandle& material : found) {
        const PXR_NS::SdfPath materialPath = material->GetPath();
        // The material's child a connection leads into.
        const auto childOf = [&](const PXR_NS::SdfPath& target) -> PXR_NS::TfToken {
            PXR_NS::SdfPath prim = target.GetPrimPath();
            while (!prim.IsEmpty() && prim.GetParentPath() != materialPath) {
                if (prim.IsAbsoluteRootPath()) return {};
                prim = prim.GetParentPath();
            }
            return prim.IsEmpty() ? PXR_NS::TfToken() : prim.GetNameToken();
        };
        std::set<PXR_NS::TfToken> drop;
        std::set<PXR_NS::TfToken> keep;
        std::vector<PXR_NS::SdfAttributeSpecHandle> outputs;
        for (const PXR_NS::SdfAttributeSpecHandle& attribute : material->GetAttributes()) {
            const std::string& name = attribute->GetName();
            if (!TfStringStartsWith(name, "outputs:")) continue;
            const bool dropping = networkOf(name) == dropped;
            if (dropping) outputs.push_back(attribute);
            for (const PXR_NS::SdfPath& target : connections(attribute)) {
                const PXR_NS::TfToken child = childOf(target);
                if (!child.IsEmpty()) (dropping ? drop : keep).insert(child);
            }
        }
        for (const PXR_NS::SdfAttributeSpecHandle& output : outputs) material->RemoveProperty(output);
        for (const PXR_NS::TfToken& child : drop) {
            if (keep.count(child)) continue;
            if (PXR_NS::SdfPrimSpecHandle spec = layer->GetPrimAtPath(materialPath.AppendChild(child))) {
                material->RemoveNameChild(spec);
            }
        }
    }
}

constexpr float kAdobeEmissionLuminance = 1000.0f;

// A folder that doesn't exist yet: `folder`, else folder1, folder2, ...
fs::path freeFolder(const fs::path& folder) {
    std::error_code error;
    if (!fs::exists(folder, error)) return folder;
    for (int i = 1;; ++i) {
        fs::path candidate = folder.parent_path() / (folder.filename().string() + std::to_string(i));
        if (!fs::exists(candidate, error)) return candidate;
    }
}

// Moves `from` to `to`, over what's there. The old files go only once the new ones are in:
// they're moved to `aside` first, not removed, as removing them and then failing to move
// the new ones in would lose both, and a removal can stop halfway (a file open elsewhere,
// on Windows). Returns why it couldn't, with the old ones back, or nothing.
QString moveIntoPlace(const fs::path& from, const fs::path& to, const fs::path& aside) {
    std::error_code error;
    const bool replacing = fs::exists(to, error);
    if (replacing) {
        fs::rename(to, aside, error);
        if (error) return tr("Couldn't replace %1: %2").arg(qs(to.generic_string()), qs(error.message()));
    }
    fs::rename(from, to, error);
    if (error) {
        const QString why = tr("Couldn't move the files to %1: %2").arg(qs(to.generic_string()), qs(error.message()));
        std::error_code ignored;
        if (replacing) fs::rename(aside, to, ignored);
        return why;
    }
    if (replacing) {
        std::error_code ignored;
        fs::remove_all(aside, ignored);
    }
    return {};
}

const char* const kTexturesPrefix = "./textures/";

// An asset value of a Mode::Copy layer, for the edit target's layer: "./textures/<name>"
// names the file in `folder`. Any other value is returned as it is.
PXR_NS::VtValue retargeted(const PXR_NS::VtValue& value, const PXR_NS::SdfLayerHandle& layer, const std::string& folder) {
    const auto one = [&](const PXR_NS::SdfAssetPath& asset) {
        const std::string& path = asset.GetAssetPath();
        if (!TfStringStartsWith(path, kTexturesPrefix)) return asset;
        return PXR_NS::SdfAssetPath(assetPathFor(layer, (fs::path(folder) / path.substr(2)).generic_string()));
    };
    if (value.IsHolding<PXR_NS::SdfAssetPath>()) return PXR_NS::VtValue(one(value.UncheckedGet<PXR_NS::SdfAssetPath>()));
    if (value.IsHolding<PXR_NS::VtArray<PXR_NS::SdfAssetPath>>()) {
        PXR_NS::VtArray<PXR_NS::SdfAssetPath> array = value.UncheckedGet<PXR_NS::VtArray<PXR_NS::SdfAssetPath>>();
        for (PXR_NS::SdfAssetPath& item : array) item = one(item);
        return PXR_NS::VtValue(array);
    }
    return value;
}

// Puts `matrix` on `prim` as xformOp:transform:importCorrection, unless it's the identity.
bool addCorrection(const PXR_NS::UsdPrim& prim, const PXR_NS::GfMatrix4d& matrix) {
    if (PXR_NS::GfIsClose(matrix, PXR_NS::GfMatrix4d(1.0), 1e-12)) return true;
    PXR_NS::UsdGeomXformable xformable(prim);
    bool resets = false;
    // The file's own ops, if its root prim has any, are after it: the correction is the
    // outermost, applied to the file's whole contents (§5).
    std::vector<PXR_NS::UsdGeomXformOp> ops = xformable.GetOrderedXformOps(&resets);
    PXR_NS::UsdGeomXformOp op =
        xformable.AddTransformOp(PXR_NS::UsdGeomXformOp::PrecisionDouble, PXR_NS::TfToken(kCorrectionSuffix));
    if (!op || !op.Set(matrix)) return false;
    ops.insert(ops.begin(), op);
    return xformable.SetXformOpOrder(ops, resets);
}

}  // namespace

// --- File formats ------------------------------------------------------------------------------

std::vector<std::string> readableExtensions() {
    std::set<std::string> all;
    for (const std::string& extension : PXR_NS::SdfFileFormat::FindAllFileFormatExtensions()) all.insert(lower(extension));
    return {all.begin(), all.end()};
}

std::vector<std::string> importExtensions() {
    std::vector<std::string> result;
    for (const std::string& extension : readableExtensions()) {
        if (!usdExtensions().count(extension)) result.push_back(extension);
    }
    return result;
}

bool isUsdFile(const std::string& path) { return usdExtensions().count(extensionOf(path)) > 0; }

Mode suggestedMode(const std::string& path, Mode preferred) {
    return extensionOf(path) == "abc" ? Mode::Reference : preferred;
}

bool hasAdobeEmission(const std::string& path) {
    const std::string extension = extensionOf(path);
    return extension == "gltf" || extension == "glb" || extension == "obj";
}

// Adobe's readers write glTF's and OBJ's emission into OpenPBR as the file's color (strength
// included) times a fixed emission_luminance of 1000 nits, for a physical camera. OpenPBR's
// graph multiplies the two, so Storm, which has no exposure, draws an emissive texture 1000
// times too bright: white. The preview surface network of the same material uses the color
// as it is, as glTF viewers do. Only exactly 1000 is Adobe's; any other value is the file's.
int scaleAdobeEmission(const PXR_NS::SdfLayerHandle& layer) {
    int changed = 0;
    for (const PXR_NS::SdfPath& path : attributePaths(layer)) {
        const std::string& name = path.GetName();
        if (name != "inputs:emissionLuminance" && name != "inputs:emission_luminance") continue;
        PXR_NS::SdfAttributeSpecHandle attribute = layer->GetAttributeAtPath(path);
        if (!attribute->HasDefaultValue()) continue;
        const PXR_NS::VtValue value = attribute->GetDefaultValue();
        if (value.IsHolding<float>() && value.UncheckedGet<float>() == kAdobeEmissionLuminance) {
            attribute->SetDefaultValue(PXR_NS::VtValue(1.0f));
        } else if (value.IsHolding<double>() && value.UncheckedGet<double>() == double(kAdobeEmissionLuminance)) {
            attribute->SetDefaultValue(PXR_NS::VtValue(1.0));
        } else {
            continue;
        }
        ++changed;
    }
    return changed;
}

bool canImport(const std::string& path) {
    const std::string extension = extensionOf(path);
    return !extension.empty() && !usdExtensions().count(extension) &&
           PXR_NS::SdfFileFormat::FindByExtension(extension) != nullptr;
}

QStringList fileFilters(bool usdOnly) {
    const QString usd = tr("USD Files (%1)").arg(patternOf({"usd", "usda", "usdc", "usdz"}));
    if (usdOnly) return {usd};
    // One filter per format: extensions that share a format (gltf and glb) go together.
    std::map<std::string, std::set<std::string>> byFormat;
    for (const std::string& extension : importExtensions()) {
        const PXR_NS::SdfFileFormatConstPtr format = PXR_NS::SdfFileFormat::FindByExtension(extension);
        byFormat[format ? format->GetFormatId().GetString() : extension].insert(extension);
    }
    std::vector<std::pair<std::string, std::vector<std::string>>> formats;
    for (const auto& [id, extensions] : byFormat) formats.push_back({formatName(extensions), {extensions.begin(), extensions.end()}});
    std::sort(formats.begin(), formats.end());

    QStringList filters;
    filters << tr("USD and other scenes (%1)").arg(patternOf(readableExtensions())) << usd;
    for (const auto& [name, extensions] : formats) filters << QStringLiteral("%1 (%2)").arg(qs(name), patternOf(extensions));
    return filters;
}

// --- Options -----------------------------------------------------------------------------------

const char* modeKey(Mode mode) {
    switch (mode) {
        case Mode::Reference: return "reference";
        case Mode::Copy: return "copy";
        case Mode::Convert: break;
    }
    return "convert";
}

const char* materialsKey(Materials materials) {
    switch (materials) {
        case Materials::PreviewSurface: return "preview";
        case Materials::MaterialX: return "materialx";
        case Materials::Both: break;
    }
    return "both";
}

const char* emissionKey(Emission emission) { return emission == Emission::Physical ? "physical" : "file"; }

bool parseEmission(const std::string& key, Emission* emission) {
    if (key == "file")
        *emission = Emission::AsFile;
    else if (key == "physical")
        *emission = Emission::Physical;
    else
        return false;
    return true;
}

bool parseMode(const std::string& key, Mode* mode) {
    if (key == "convert")
        *mode = Mode::Convert;
    else if (key == "reference")
        *mode = Mode::Reference;
    else if (key == "copy")
        *mode = Mode::Copy;
    else
        return false;
    return true;
}

bool parseMaterials(const std::string& key, Materials* materials) {
    if (key == "both")
        *materials = Materials::Both;
    else if (key == "preview")
        *materials = Materials::PreviewSurface;
    else if (key == "materialx")
        *materials = Materials::MaterialX;
    else
        return false;
    return true;
}

// --- Converting --------------------------------------------------------------------------------

std::string defaultFolder(const PXR_NS::SdfLayerHandle& layer, const std::string& source) {
    if (!layer || layer->IsAnonymous()) return {};
    const std::string real = layer->GetRealPath();
    if (real.empty() || PXR_NS::ArIsPackageRelativePath(real)) return {};
    std::string folderName = core::Settings::instance().get<std::string>("Import/folderName", "imported");
    if (folderName.empty()) folderName = "imported";
    return (fs::path(real).parent_path() / folderName / identifierOf(source)).generic_string();
}

void sourceUnits(const PXR_NS::SdfLayerHandle& layer, const std::string& source, PXR_NS::TfToken* upAxis,
                 double* metersPerUnit) {
    conventionFor(extensionOf(source), upAxis, metersPerUnit);
    if (!layer) return;
    const PXR_NS::SdfPrimSpecHandle root = layer->GetPseudoRoot();
    PXR_NS::VtValue value;
    if (root->HasInfo(PXR_NS::UsdGeomTokens->upAxis)) {
        value = root->GetInfo(PXR_NS::UsdGeomTokens->upAxis);
        if (value.IsHolding<PXR_NS::TfToken>()) *upAxis = value.UncheckedGet<PXR_NS::TfToken>();
    }
    if (root->HasInfo(PXR_NS::UsdGeomTokens->metersPerUnit)) {
        value = root->GetInfo(PXR_NS::UsdGeomTokens->metersPerUnit);
        if (value.IsHolding<double>() && value.UncheckedGet<double>() > 0) *metersPerUnit = value.UncheckedGet<double>();
    }
}

std::optional<TimeRange> animatedRange(const PXR_NS::SdfLayerHandle& layer) {
    if (!layer) return std::nullopt;
    if (layer->HasStartTimeCode() && layer->HasEndTimeCode()) {
        const TimeRange range{layer->GetStartTimeCode(), layer->GetEndTimeCode()};
        return range.length() > 0 ? std::optional(range) : std::nullopt;
    }
    const std::set<double> times = layer->ListAllTimeSamples();
    if (times.size() < 2) return std::nullopt;
    return TimeRange{*times.begin(), *times.rbegin()};
}

void correctCopy(const PXR_NS::SdfLayerHandle& layer, const std::string& source) {
    if (!layer || !canImport(source)) return;
    PXR_NS::TfToken upAxis;
    double metersPerUnit = 1.0;
    sourceUnits(layer, source, &upAxis, &metersPerUnit);
    const PXR_NS::SdfPrimSpecHandle root = layer->GetPseudoRoot();
    root->SetInfo(PXR_NS::UsdGeomTokens->upAxis, PXR_NS::VtValue(upAxis));
    root->SetInfo(PXR_NS::UsdGeomTokens->metersPerUnit, PXR_NS::VtValue(metersPerUnit));
    if (hasAdobeEmission(source)) scaleAdobeEmission(layer);
}

Conversion convert(const std::string& source, const std::string& folder, const Options& options) {
    Conversion result;
    std::error_code error;
    if (source.empty() || !fs::is_regular_file(source, error)) {
        result.error = tr("%1 isn't a file").arg(qs(source));
        return result;
    }
    if (!PXR_NS::SdfFileFormat::FindByExtension(extensionOf(source))) {
        result.error = tr("No plugin reads .%1 files").arg(qs(extensionOf(source)));
        return result;
    }
    const bool copying = options.mode == Mode::Copy;
    if (folder.empty() && !copying) {
        result.error = tr("There's no folder to write it to: save the stage first, or choose one");
        return result;
    }

    // Read fresh, so a file read before (and changed since) is read again: the format
    // argument, which the plugins ignore, makes it a layer of its own. Not OpenAsAnonymous(),
    // as the plugins then lose the file's name, which their default prim and package
    // paths come from.
    const PXR_NS::SdfLayer::FileFormatArguments arguments = {
        {"usdcc:import", QUuid::createUuid().toString(QUuid::Id128).toStdString()}};
    const PXR_NS::SdfLayerRefPtr read = PXR_NS::SdfLayer::FindOrOpen(source, arguments);
    if (!read) {
        result.error = tr("Couldn't read %1: see the log for the plugin's message").arg(qs(source));
        return result;
    }

    // Where it goes, and a temporary folder beside it to write into first. A copy with no
    // folder has neither, and can only be a file without textures.
    fs::path target;
    fs::path temp;
    if (!folder.empty()) {
        target = fs::path(folder).lexically_normal();
        // A copy writes only textures/, so only that can be there already.
        const fs::path taken = copying ? target / "textures" : target;
        const bool exists = fs::exists(taken, error) && !fs::is_empty(taken, error);
        if (exists && options.existing == Existing::Fail) {
            result.error = tr("%1 is there already").arg(qs(taken.generic_string()));
            return result;
        }
        if (exists && options.existing == Existing::KeepBoth) target = freeFolder(target);
        fs::create_directories(target.parent_path(), error);
        temp = target.parent_path() / ("." + target.filename().string() + ".importing-" +
                                       QUuid::createUuid().toString(QUuid::Id128).left(8).toStdString());
        fs::create_directories(temp / "textures", error);
        if (error) {
            result.error = tr("Couldn't make %1: %2").arg(qs(temp.generic_string()), qs(error.message()));
            return result;
        }
    }
    const auto fail = [&](const QString& why) {
        std::error_code ignored;
        if (!temp.empty()) fs::remove_all(temp, ignored);
        result.error = why;
        return result;
    };

    PXR_NS::SdfLayerRefPtr copy = PXR_NS::SdfLayer::CreateAnonymous(".usdc");
    copy->TransferContent(read);

    // Textures out of the source, values pointed at them.
    TextureWriter writer(fs::absolute(source, error).lexically_normal().generic_string(),
                         temp.empty() ? fs::path() : temp / "textures", /*anchorKept=*/copying, &result);
    for (const PXR_NS::SdfPath& path : attributePaths(copy)) {
        PXR_NS::SdfAttributeSpecHandle attribute = copy->GetAttributeAtPath(path);
        if (attribute->HasDefaultValue()) {
            const PXR_NS::VtValue value = attribute->GetDefaultValue();
            if (writer.holdsAsset(value)) attribute->SetDefaultValue(writer.rewrite(value));
        }
        for (double time : copy->ListTimeSamplesForPath(path)) {
            PXR_NS::VtValue value;
            if (copy->QueryTimeSample(path, time, &value) && writer.holdsAsset(value)) {
                copy->SetTimeSample(path, time, writer.rewrite(value));
            }
        }
    }
    if (writer.needsFolder()) {
        return fail(tr("%1 has textures, and there's no folder to write them to: save the stage first, or choose one")
                        .arg(qs(fs::path(source).filename().string())));
    }
    if (writer.files().empty() && !temp.empty()) fs::remove(temp / "textures", error);

    pruneMaterials(copy, options.materials);
    if (options.emission == Emission::AsFile && hasAdobeEmission(source)) result.emissionScaled = scaleAdobeEmission(copy);

    // Metadata (§4 step 5).
    sourceUnits(copy, source, &result.upAxis, &result.metersPerUnit);
    result.frames = animatedRange(copy);
    result.timeCodesPerSecond = copy->GetTimeCodesPerSecond();
    const PXR_NS::SdfPrimSpecHandle root = copy->GetPseudoRoot();
    root->SetInfo(PXR_NS::UsdGeomTokens->upAxis, PXR_NS::VtValue(result.upAxis));
    root->SetInfo(PXR_NS::UsdGeomTokens->metersPerUnit, PXR_NS::VtValue(result.metersPerUnit));
    if (copy->GetDefaultPrim().IsEmpty() && !copy->GetRootPrims().empty()) {
        copy->SetDefaultPrim(copy->GetRootPrims().front()->GetNameToken());
    }
    if (copying) {
        // No .usdc, and so nothing to import again: the layer goes to authorCopy() as it is.
        result.layer = copy;
        if (writer.files().empty()) {
            if (!temp.empty()) fs::remove_all(temp, error);
            return result;
        }
        fs::create_directories(target, error);
        const QString why = moveIntoPlace(temp / "textures", target / "textures",
                                          target / (temp.filename().string() + ".old"));
        if (!why.isEmpty()) {
            result.layer = nullptr;
            return fail(why);
        }
        fs::remove_all(temp, error);
        result.folder = target.generic_string();
        for (const std::string& name : writer.files()) {
            result.textures.push_back((target / "textures" / name).generic_string());
        }
        return result;
    }

    PXR_NS::VtDictionary provenance;
    provenance["source"] = PXR_NS::VtValue(fs::absolute(source, error).generic_string());
    provenance["size"] = PXR_NS::VtValue(int64_t(fs::file_size(source, error)));
    provenance["modified"] = PXR_NS::VtValue(
        QFileInfo(QString::fromStdString(source)).lastModified().toUTC().toString(Qt::ISODate).toStdString());
    provenance["sha256"] = PXR_NS::VtValue(sha256Of(source));
    provenance["materials"] = PXR_NS::VtValue(std::string(materialsKey(options.materials)));
    if (hasAdobeEmission(source)) provenance["emission"] = PXR_NS::VtValue(std::string(emissionKey(options.emission)));
    provenance["imported"] = PXR_NS::VtValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString());
    PXR_NS::VtDictionary data = copy->GetCustomLayerData();
    data[kProvenanceKey] = PXR_NS::VtValue(provenance);
    copy->SetCustomLayerData(data);

    const std::string stem = identifierOf(source);
    if (!copy->Export((temp / (stem + ".usdc")).string())) {
        return fail(tr("Couldn't write %1.usdc").arg(qs(stem)));
    }

    // Into place, the old files hidden beside it meanwhile, as temp is.
    if (const QString why = moveIntoPlace(temp, target, target.parent_path() / (temp.filename().string() + ".old"));
        !why.isEmpty()) {
        return fail(why);
    }

    result.folder = target.generic_string();
    result.layerPath = (target / (stem + ".usdc")).generic_string();
    for (const std::string& name : writer.files()) result.textures.push_back((target / "textures" / name).generic_string());
    return result;
}

bool hasTexturesToWrite(const std::string& source) {
    if (!canImport(source)) return false;
    // A fresh read, as convert() makes it, so both see the same file.
    const PXR_NS::SdfLayer::FileFormatArguments arguments = {
        {"usdcc:import", QUuid::createUuid().toString(QUuid::Id128).toStdString()}};
    const PXR_NS::SdfLayerRefPtr read = PXR_NS::SdfLayer::FindOrOpen(source, arguments);
    if (!read) return false;
    // What TextureWriter writes: any asset path but an empty one or a UDIM set.
    const auto written = [](const PXR_NS::VtValue& value) {
        const auto one = [](const PXR_NS::SdfAssetPath& asset) {
            const std::string& path = asset.GetAssetPath();
            return !path.empty() && path.find("<UDIM>") == std::string::npos;
        };
        if (value.IsHolding<PXR_NS::SdfAssetPath>()) return one(value.UncheckedGet<PXR_NS::SdfAssetPath>());
        if (value.IsHolding<PXR_NS::VtArray<PXR_NS::SdfAssetPath>>()) {
            const auto& array = value.UncheckedGet<PXR_NS::VtArray<PXR_NS::SdfAssetPath>>();
            return std::any_of(array.begin(), array.end(), one);
        }
        return false;
    };
    for (const PXR_NS::SdfPath& path : attributePaths(read)) {
        const PXR_NS::SdfAttributeSpecHandle attribute = read->GetAttributeAtPath(path);
        const PXR_NS::SdfValueTypeName type = attribute->GetTypeName();
        if (type != PXR_NS::SdfValueTypeNames->Asset && type != PXR_NS::SdfValueTypeNames->AssetArray) continue;
        if (attribute->HasDefaultValue() && written(attribute->GetDefaultValue())) return true;
        for (double time : read->ListTimeSamplesForPath(path)) {
            PXR_NS::VtValue value;
            if (read->QueryTimeSample(path, time, &value) && written(value)) return true;
        }
    }
    return false;
}

// --- Re-import ---------------------------------------------------------------------------------

Provenance provenance(const PXR_NS::SdfLayerHandle& layer) {
    Provenance result;
    if (!layer) return result;
    const PXR_NS::VtDictionary data = layer->GetCustomLayerData();
    const auto found = data.find(kProvenanceKey);
    if (found == data.end() || !found->second.IsHolding<PXR_NS::VtDictionary>()) return result;
    const PXR_NS::VtDictionary& p = found->second.UncheckedGet<PXR_NS::VtDictionary>();
    const auto text = [&](const char* key) {
        const auto item = p.find(key);
        return item != p.end() && item->second.IsHolding<std::string>() ? item->second.UncheckedGet<std::string>()
                                                                        : std::string();
    };
    result.source = text("source");
    result.imported = !result.source.empty();
    result.modified = text("modified");
    result.sha256 = text("sha256");
    if (const auto size = p.find("size"); size != p.end() && size->second.IsHolding<int64_t>()) {
        result.size = size->second.UncheckedGet<int64_t>();
    }
    parseMaterials(text("materials"), &result.options.materials);
    parseEmission(text("emission"), &result.options.emission);
    return result;
}

Provenance provenanceOf(const std::string& layerPath) {
    if (layerPath.empty() || !isUsdFile(layerPath)) return {};
    if (PXR_NS::SdfLayerHandle open = PXR_NS::SdfLayer::Find(layerPath)) return provenance(open);
    // Only its metadata: the rest of a big conversion isn't needed to say where it came from.
    const PXR_NS::SdfLayerRefPtr read = PXR_NS::SdfLayer::OpenAsAnonymous(layerPath, /*metadataOnly=*/true);
    return provenance(read);
}

SourceState sourceState(const Provenance& provenance) {
    std::error_code error;
    if (!provenance.imported || !fs::is_regular_file(provenance.source, error)) return SourceState::Missing;
    const int64_t size = int64_t(fs::file_size(provenance.source, error));
    const std::string modified =
        QFileInfo(QString::fromStdString(provenance.source)).lastModified().toUTC().toString(Qt::ISODate).toStdString();
    return size == provenance.size && modified == provenance.modified ? SourceState::Unchanged : SourceState::Changed;
}

Conversion reimport(const std::string& layerPath) {
    const Provenance from = provenanceOf(layerPath);
    if (!from.imported) {
        Conversion result;
        result.error = tr("%1 wasn't imported, so there's nothing to import again").arg(qs(fs::path(layerPath).filename().string()));
        return result;
    }
    if (sourceState(from) == SourceState::Missing) {
        Conversion result;
        result.error = tr("%1 isn't there any more").arg(qs(from.source));
        return result;
    }
    Options options = from.options;
    options.existing = Existing::Replace;
    const std::string folder = fs::path(layerPath).parent_path().generic_string();
    Conversion result = convert(from.source, folder, options);
    // The stem names the layer: a source renamed since writes another file, and the
    // stage's reference wouldn't see it.
    if (result.ok() && fs::path(result.layerPath).filename() != fs::path(layerPath).filename()) {
        result.warnings.push_back(tr("The source's name changed: it's written as %1, which the stage doesn't reference")
                                      .arg(qs(fs::path(result.layerPath).filename().string())));
    }
    return result;
}

void reloadConverted(const std::string& layerPath) {
    if (PXR_NS::SdfLayerHandle open = PXR_NS::SdfLayer::Find(layerPath)) open->Reload(/*force=*/true);
}

// --- Placing it --------------------------------------------------------------------------------

PXR_NS::GfMatrix4d correction(const PXR_NS::TfToken& fromUp, double fromMetersPerUnit, const PXR_NS::TfToken& toUp,
                              double toMetersPerUnit) {
    PXR_NS::GfMatrix4d scale(1.0);
    if (fromMetersPerUnit > 0 && toMetersPerUnit > 0) scale.SetScale(fromMetersPerUnit / toMetersPerUnit);
    double angle = 0;
    if (fromUp == PXR_NS::UsdGeomTokens->y && toUp == PXR_NS::UsdGeomTokens->z) angle = 90;
    if (fromUp == PXR_NS::UsdGeomTokens->z && toUp == PXR_NS::UsdGeomTokens->y) angle = -90;
    PXR_NS::GfMatrix4d rotate(1.0);
    if (angle != 0) rotate.SetRotate(PXR_NS::GfRotation(PXR_NS::GfVec3d(1, 0, 0), angle));
    return scale * rotate;  // row vectors: scaled, then turned
}

namespace {
QString unitText(double metersPerUnit) {
    struct Unit {
        double meters;
        const char* name;
    };
    static const Unit units[] = {{1.0, "m"}, {0.01, "cm"}, {0.001, "mm"}, {0.0254, "in"}, {0.3048, "ft"}, {1000.0, "km"}};
    for (const Unit& unit : units) {
        if (std::abs(metersPerUnit - unit.meters) < unit.meters * 1e-6) return QStringLiteral("1 %1").arg(unit.name);
    }
    return QStringLiteral("%1 m").arg(metersPerUnit);
}

bool sameUnits(double a, double b) { return std::abs(a - b) <= std::max(a, b) * 1e-6; }
}  // namespace

QString unitsText(const PXR_NS::TfToken& upAxis, double metersPerUnit) {
    return QStringLiteral("%1-up, %2").arg(qs(upAxis.GetString()), unitText(metersPerUnit));
}

QString correctionText(const PXR_NS::TfToken& fromUp, double fromMetersPerUnit, const PXR_NS::TfToken& toUp,
                       double toMetersPerUnit) {
    if (fromUp == toUp && sameUnits(fromMetersPerUnit, toMetersPerUnit)) return {};
    return QStringLiteral("%1 → %2").arg(unitsText(fromUp, fromMetersPerUnit), unitsText(toUp, toMetersPerUnit));
}

std::string folderNameFor(const std::string& source) { return identifierOf(source); }

PXR_NS::TfToken primName(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfPath& parent, const std::string& source) {
    const std::string base = identifierOf(source);
    std::string name = base;
    // GetPrimAtPath finds an inactive prim too, and its name is just as taken.
    for (int i = 1; stage && stage->GetPrimAtPath(parent.AppendChild(PXR_NS::TfToken(name))); ++i) {
        name = base + std::to_string(i);
    }
    return PXR_NS::TfToken(name);
}

std::string assetPathFor(const PXR_NS::SdfLayerHandle& layer, const std::string& file) {
    std::error_code error;
    const fs::path absolute = fs::absolute(file, error).lexically_normal();
    if (!layer || layer->IsAnonymous()) return absolute.generic_string();
    const std::string real = layer->GetRealPath();
    if (real.empty() || PXR_NS::ArIsPackageRelativePath(real)) return absolute.generic_string();
    const fs::path relative = absolute.lexically_relative(fs::path(real).parent_path().lexically_normal());
    if (relative.empty() || relative.is_absolute()) return absolute.generic_string();
    const std::string text = relative.generic_string();
    return TfStringStartsWith(text, "..") ? text : "./" + text;
}

PXR_NS::SdfPath author(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfPath& parent, const PXR_NS::TfToken& name,
                       const std::string& assetPath, bool payload, const PXR_NS::GfMatrix4d& matrix) {
    if (!stage || name.IsEmpty()) return {};
    const PXR_NS::SdfPath path = parent.AppendChild(name);
    PXR_NS::UsdPrim prim = stage->DefinePrim(path, PXR_NS::TfToken("Xform"));
    if (!prim) return {};
    PXR_NS::UsdModelAPI(prim).SetKind(PXR_NS::KindTokens->component);
    const bool added = payload ? prim.GetPayloads().AddPayload(assetPath) : prim.GetReferences().AddReference(assetPath);
    if (!added) return {};
    return addCorrection(prim, matrix) ? path : PXR_NS::SdfPath();
}

PXR_NS::SdfPath authorCopy(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfPath& parent,
                           const PXR_NS::TfToken& name, const PXR_NS::SdfLayerHandle& source, const std::string& folder,
                           const PXR_NS::GfMatrix4d& matrix) {
    if (!stage || name.IsEmpty() || !source) return {};
    // What a reference to the layer would bring in: its default prim and what's under it.
    const PXR_NS::SdfPath from = source->GetDefaultPrimAsPath();
    if (from.IsEmpty() || !source->GetPrimAtPath(from)) return {};
    const PXR_NS::SdfPath path = parent.AppendChild(name);
    // Through the stage first, so the edit target has the specs above it, wherever it maps
    // the path to (a variant, in variant edit mode).
    if (!stage->DefinePrim(path, PXR_NS::TfToken("Xform"))) return {};
    const PXR_NS::UsdEditTarget target = stage->GetEditTarget();
    const PXR_NS::SdfLayerHandle layer = target.GetLayer();
    const PXR_NS::SdfPath spec = target.MapToSpecPath(path);
    if (!layer || spec.IsEmpty() || !PXR_NS::SdfCopySpec(source, from, layer, spec)) return {};

    // A reference plays at the file's own speed whatever the two frame rates are, and so does
    // the copy: a glTF's times are in seconds, one time code each.
    const double fileRate = source->GetTimeCodesPerSecond();
    const double stageRate = stage->GetTimeCodesPerSecond();
    const double rate = fileRate > 0 && stageRate > 0 ? stageRate / fileRate : 1.0;
    const PXR_NS::SdfLayerOffset toLayer = target.GetMapFunction().GetTimeOffset().GetInverse();
    if (std::abs(rate - 1.0) > 1e-9 || !toLayer.IsIdentity()) prim_copy::retime(layer, {spec}, rate, toLayer);

    // The textures: the copy named them as a layer in `folder` would.
    std::vector<PXR_NS::SdfPath> attributes;
    layer->Traverse(spec, [&](const PXR_NS::SdfPath& item) {
        if (item.IsPropertyPath() && layer->GetAttributeAtPath(item)) attributes.push_back(item);
    });
    for (const PXR_NS::SdfPath& item : attributes) {
        const PXR_NS::SdfAttributeSpecHandle attribute = layer->GetAttributeAtPath(item);
        const PXR_NS::SdfValueTypeName type = attribute->GetTypeName();
        if (type != PXR_NS::SdfValueTypeNames->Asset && type != PXR_NS::SdfValueTypeNames->AssetArray) continue;
        if (attribute->HasDefaultValue()) {
            attribute->SetDefaultValue(retargeted(attribute->GetDefaultValue(), layer, folder));
        }
        for (double time : layer->ListTimeSamplesForPath(item)) {
            PXR_NS::VtValue value;
            if (layer->QueryTimeSample(item, time, &value)) layer->SetTimeSample(item, time, retargeted(value, layer, folder));
        }
    }

    // The prim a reference would be on: defined, a component, and something to put the
    // correction on, whatever the file's root is.
    PXR_NS::UsdPrim prim = stage->GetPrimAtPath(path);
    if (!prim) return {};
    prim.SetSpecifier(PXR_NS::SdfSpecifierDef);
    if (!prim.IsA<PXR_NS::UsdGeomXformable>()) prim.SetTypeName(PXR_NS::TfToken("Xform"));
    PXR_NS::UsdModelAPI(prim).SetKind(PXR_NS::KindTokens->component);
    return addCorrection(prim, matrix) ? path : PXR_NS::SdfPath();
}

}  // namespace usdcc::usd::mesh_import
