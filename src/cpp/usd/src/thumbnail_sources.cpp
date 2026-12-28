#include "usdcc/usd/thumbnail_sources.h"

#include "usdcc/assets/transport.h"
#include "usdcc/core/utf8_path.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/asset_sources.h"

#include <pxr/base/tf/errorMark.h>
#include <pxr/base/tf/pathUtils.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/ar/resolvedPath.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/schema.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <memory>
#include <system_error>

namespace usdcc::usd {

namespace {

// A text layer is parsed whole before its default prim can be asked: a larger one is left alone.
constexpr size_t kMaxTextLayerBytes = 32 * 1024 * 1024;

std::string extensionOf(const std::string& path) { return PXR_NS::TfStringToLowerAscii(PXR_NS::TfGetExtension(path)); }

template <size_t N>
bool isOneOf(const std::string& extension, const std::array<const char*, N>& extensions) {
    return std::any_of(extensions.begin(), extensions.end(), [&extension](const char* each) { return extension == each; });
}

std::set<std::string> namesOnDisk(const std::string& folder) {
    std::set<std::string> names;
    std::error_code error;
    for (std::filesystem::directory_iterator each(usdcc::core::utf8Path(folder), error), end; !error && each != end; each.increment(error)) {
        const std::u8string name = each->path().filename().u8string();
        names.emplace(name.begin(), name.end());
    }
    return names;
}

std::set<std::string> namesOnServer(const std::string& folder, const PXR_NS::ArResolverContext& context) {
    std::set<std::string> names;
    const std::shared_ptr<AssetSource> source = AssetSourceRegistry::instance().forScheme(folder.substr(0, folder.find("://")));
    if (!source) return names;
    usdcc::assets::Cancel cancel;
    try {
        for (const AssetListEntry& each : source->list(folder, context, cancel)) {
            if (!each.isFolder) names.insert(each.name);
        }
    } catch (const std::exception&) {  // NOLINT(bugprone-empty-catch): most folders have none, which is no failure
    }
    return names;
}

// Whether the default prim can be read without parsing a very large text.
bool isQuicklyRead(const PXR_NS::ArResolvedPath& file) {
    if (extensionOf(file.GetPathString()) == "usdz") return true;
    const std::shared_ptr<PXR_NS::ArAsset> asset = PXR_NS::ArGetResolver().OpenAsset(file);
    if (!asset) return false;
    std::array<char, 8> start{};
    const bool binary = asset->Read(start.data(), start.size(), 0) == start.size() && std::memcmp(start.data(), "PXR-USDC", start.size()) == 0;
    return binary || asset->GetSize() <= kMaxTextLayerBytes;
}

}  // namespace

bool isImageFile(const std::string& path) {
    static constexpr std::array kImages = {"png", "jpg", "jpeg", "exr", "hdr", "tif", "tiff", "tga", "bmp", "tx", "webp"};
    return isOneOf(extensionOf(path), kImages);
}

bool isUsdFile(const std::string& path) {
    static constexpr std::array kLayers = {"usd", "usda", "usdc", "usdz"};
    return isOneOf(extensionOf(path), kLayers);
}

ThumbnailFolder readThumbnailFolder(const std::string& folder, const PXR_NS::ArResolverContext& context) {
    const std::string assetInfo = fileInFolder(folder, ".asset_info");
    const std::string thumbs = fileInFolder(folder, ".thumbs/256x256");
    if (isLocalAssetPath(folder)) return {namesOnDisk(assetInfo), namesOnDisk(thumbs)};
    return {namesOnServer(assetInfo + "/", context), namesOnServer(thumbs + "/", context)};
}

std::string folderOfFile(const std::string& file) {
    const size_t slash = file.rfind('/');
    if (slash == std::string::npos) return {};
    // A server's folder keeps its '/', as does the root of a disk.
    return file.substr(0, isLocalAssetPath(file) && slash > 0 ? slash : slash + 1);
}

std::string nameOfFile(const std::string& file) { return file.substr(file.rfind('/') + 1); }

std::string fileInFolder(const std::string& folder, const std::string& name) {
    return folder.empty() || folder.back() == '/' ? folder + name : folder + "/" + name;
}

std::string assetInfoThumbnail(const std::string& file, const ThumbnailFolder& folder) {
    const std::string name = nameOfFile(file) + ".png";
    return folder.assetInfo.count(name) ? fileInFolder(folderOfFile(file), ".asset_info/" + name) : std::string();
}

std::string otherToolsThumbnail(const std::string& file, const ThumbnailFolder& folder, const std::set<std::string>& beside) {
    const std::string name = nameOfFile(file);
    if (folder.thumbs.count(name + ".png")) return fileInFolder(folderOfFile(file), ".thumbs/256x256/" + name + ".png");
    static constexpr std::array kEveryday = {"png", "jpg", "jpeg", "bmp", "webp"};
    if (isOneOf(extensionOf(name), kEveryday)) return {};
    const std::string neighbour = PXR_NS::TfStringGetBeforeSuffix(name) + ".png";
    return beside.count(neighbour) ? fileInFolder(folderOfFile(file), neighbour) : std::string();
}

std::string assetPreviewsThumbnail(const std::string& file, const PXR_NS::ArResolverContext& context) {
    if (!isUsdFile(file)) return {};
    const PXR_NS::ArResolverContextBinder binder(context);
    // A broken file is the business of whoever opens it.
    PXR_NS::TfErrorMark errors;
    std::string image;
    const PXR_NS::ArResolvedPath resolved = PXR_NS::ArGetResolver().Resolve(file);
    if (!resolved.empty() && isQuicklyRead(resolved)) {
        // Anonymous: a stage that opens the file later reads it for itself.
        const PXR_NS::SdfLayerRefPtr layer = PXR_NS::SdfLayer::OpenAsAnonymous(resolved.GetPathString());
        const PXR_NS::SdfPrimSpecHandle prim = layer ? layer->GetPrimAtPath(layer->GetDefaultPrimAsPath()) : PXR_NS::SdfPrimSpecHandle();
        const PXR_NS::VtValue info = prim ? prim->GetInfo(PXR_NS::SdfFieldKeys->AssetInfo) : PXR_NS::VtValue();
        if (info.IsHolding<PXR_NS::VtDictionary>()) {
            const PXR_NS::VtValue* value =
                info.UncheckedGet<PXR_NS::VtDictionary>().GetValueAtPath("previews:thumbnails:default:defaultImage");
            if (value && value->IsHolding<PXR_NS::SdfAssetPath>()) image = value->UncheckedGet<PXR_NS::SdfAssetPath>().GetAssetPath();
        }
        if (!image.empty()) {
            const bool package = layer->GetFileFormat()->IsPackage();
            image = package ? PXR_NS::ArJoinPackageRelativePath(resolved.GetPathString(), PXR_NS::TfNormPath(image))
                            : PXR_NS::ArGetResolver().CreateIdentifier(image, resolved);
        }
    }
    errors.Clear();
    return image;
}

}  // namespace usdcc::usd
