// UsdccFbxFileFormat: .fbx as a read-only USD layer, through ufbx
// (docs/in-progress/MESH_IMPORT.md §8.1), and UsdccFbxPackageResolver, which serves the images
// embedded in an FBX as "<file>.fbx[<name>]", as usdGltf's resolver does for a .glb.

#include "fbx_reader.h"

#include <pxr/base/tf/diagnostic.h>
#include <pxr/base/tf/pathUtils.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/tf/registryManager.h>
#include <pxr/base/tf/staticTokens.h>
#include <pxr/base/tf/type.h>
#include <pxr/usd/ar/definePackageResolver.h>
#include <pxr/usd/ar/inMemoryAsset.h>
#include <pxr/usd/ar/packageResolver.h>
#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/usdaFileFormat.h>

#include <filesystem>
#include <map>
#include <mutex>

PXR_NAMESPACE_OPEN_SCOPE

#define USDCC_FBX_TOKENS ((Id, "fbx"))((Version, "1.0"))((Target, "usd"))
TF_DECLARE_PUBLIC_TOKENS(UsdccFbxFileFormatTokens, USDCC_FBX_TOKENS);
TF_DEFINE_PUBLIC_TOKENS(UsdccFbxFileFormatTokens, USDCC_FBX_TOKENS);

class UsdccFbxFileFormat : public SdfFileFormat {
public:
    bool CanRead(const std::string& file) const override {
        return TfStringToLower(TfGetExtension(file)) == UsdccFbxFileFormatTokens->Id.GetString();
    }

    bool Read(SdfLayer* layer, const std::string& resolvedPath, bool /*metadataOnly*/) const override {
        std::string error;
        const SdfLayerRefPtr read = usdcc::fbx::read(resolvedPath, &error);
        if (!read) {
            TF_RUNTIME_ERROR("Couldn't read the FBX file %s: %s", resolvedPath.c_str(), error.c_str());
            return false;
        }
        layer->TransferContent(read);
        return true;
    }

    // Read-only: an FBX layer prints as .usda, so it can be shown and exported.
    bool WriteToString(const SdfLayer& layer, std::string* str, const std::string& comment) const override {
        return SdfFileFormat::FindById(SdfUsdaFileFormatTokens->Id)->WriteToString(layer, str, comment);
    }
    bool WriteToStream(const SdfSpecHandle& spec, std::ostream& out, size_t indent) const override {
        return SdfFileFormat::FindById(SdfUsdaFileFormatTokens->Id)->WriteToStream(spec, out, indent);
    }

protected:
    SDF_FILE_FORMAT_FACTORY_ACCESS;

    UsdccFbxFileFormat()
        : SdfFileFormat(UsdccFbxFileFormatTokens->Id, UsdccFbxFileFormatTokens->Version,
                        UsdccFbxFileFormatTokens->Target, UsdccFbxFileFormatTokens->Id) {}
    ~UsdccFbxFileFormat() override = default;
};

TF_REGISTRY_FUNCTION(TfType) { SDF_DEFINE_FILE_FORMAT(UsdccFbxFileFormat, SdfFileFormat); }

class UsdccFbxPackageResolver : public ArPackageResolver {
public:
    std::string Resolve(const std::string& packagePath, const std::string& packagedPath) override {
        return find(packagePath, packagedPath) ? packagedPath : std::string();
    }

    std::shared_ptr<ArAsset> OpenAsset(const std::string& packagePath, const std::string& resolvedPackagedPath) override {
        const usdcc::fbx::EmbeddedImage* image = find(packagePath, resolvedPackagedPath);
        if (!image) return nullptr;
        return ArInMemoryAsset::FromBuffer(image->bytes, image->size);
    }

    void BeginCacheScope(VtValue*) override {}
    void EndCacheScope(VtValue*) override {}

private:
    // An FBX's images, loaded once per file and kept while it's unchanged: a material asks
    // for each of its textures, and reading an FBX again for each would be slow.
    struct Entry {
        std::filesystem::file_time_type modified;
        std::vector<usdcc::fbx::EmbeddedImage> images;
    };

    const usdcc::fbx::EmbeddedImage* find(const std::string& packagePath, const std::string& name) {
        std::error_code error;
        const auto modified = std::filesystem::last_write_time(packagePath, error);
        std::lock_guard<std::mutex> lock(m_mutex);
        Entry& entry = m_files[packagePath];
        if (entry.images.empty() || entry.modified != modified) {
            entry.images = usdcc::fbx::embeddedImages(packagePath);
            entry.modified = modified;
        }
        for (const usdcc::fbx::EmbeddedImage& image : entry.images) {
            if (image.name == name) return &image;
        }
        return nullptr;
    }

    std::mutex m_mutex;
    std::map<std::string, Entry> m_files;
};

AR_DEFINE_PACKAGE_RESOLVER(UsdccFbxPackageResolver, ArPackageResolver);

PXR_NAMESPACE_CLOSE_SCOPE
