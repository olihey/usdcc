#include "usdcc/usd/private_stage.h"

#include <pxr/base/tf/errorMark.h>
#include <pxr/base/tf/pathUtils.h>
#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/ar/resolvedPath.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/usdUtils/dependencies.h>

#include <map>
#include <set>
#include <utility>

namespace usdcc::usd {

namespace {

using PXR_NS::ArResolvedPath;
using PXR_NS::SdfLayer;
using PXR_NS::SdfLayerRefPtr;

// The copies of one file and of what it references.
class Copies {
public:
    explicit Copies(std::uint64_t maxBytes) : m_maxBytes(maxBytes) {}

    // The copy of the layer at `path`; null when it can't be read, or once they are too large.
    SdfLayerRefPtr open(const ArResolvedPath& path) {
        const std::string& name = path.GetPathString();
        // Also what ends a circle of references.
        if (const auto found = m_byPath.find(name); found != m_byPath.end()) return found->second;
        const PXR_NS::SdfFileFormatConstPtr format = PXR_NS::SdfFileFormat::FindByExtension(name);
        if (!format) return {};
        if (format->IsPackage()) {
            const std::string inside = format->GetPackageRootLayerPath(name);
            if (inside.empty()) return {};
            const SdfLayerRefPtr first = open(ArResolvedPath(PXR_NS::ArJoinPackageRelativePath(name, inside)));
            m_byPath[name] = first;
            return first;
        }
        const std::shared_ptr<PXR_NS::ArAsset> asset = PXR_NS::ArGetResolver().OpenAsset(path);
        if (!asset) return {};
        bytes += asset->GetSize();
        if (m_maxBytes > 0 && bytes > m_maxBytes) tooLarge = true;
        if (tooLarge) return {};
        const SdfLayerRefPtr layer = copyOf(name, *format);
        m_byPath[name] = layer;
        if (!layer) return {};
        layers.push_back(layer);
        const std::set<std::string> composed = layer->GetCompositionAssetDependencies();
        PXR_NS::UsdUtilsModifyAssetPaths(
            layer, [&](const std::string& authored) { return privatePath(authored, path, composed.count(authored) > 0); }, true);
        return layer;
    }

    std::vector<SdfLayerRefPtr> layers;
    std::uint64_t bytes = 0;
    bool tooLarge = false;

private:
    static SdfLayerRefPtr copyOf(const std::string& name, const PXR_NS::SdfFileFormat& format) {
        if (format.GetPrimaryFileExtension().starts_with("usd")) return SdfLayer::OpenAsAnonymous(name);
        // The readers of glTF and OBJ name the prims and the textures after the layer's own path,
        // which an anonymous one doesn't have. Nobody edits a layer of such a file.
        const SdfLayerRefPtr shared = SdfLayer::FindOrOpen(name);
        if (!shared || shared->StreamsData()) return shared ? SdfLayer::OpenAsAnonymous(name) : shared;
        const SdfLayerRefPtr copy = SdfLayer::CreateAnonymous("copy.usda");
        copy->TransferContent(shared);
        return copy;
    }

    // What a copy names in place of `authored`: another copy, or the file by its whole path, as an
    // anonymous layer is in no folder a relative one could start from.
    std::string privatePath(const std::string& authored, const ArResolvedPath& from, bool composed) {
        // An expression is only known once it is composed.
        if (authored.empty() || authored.front() == '`' || SdfLayer::IsAnonymousLayerIdentifier(authored)) return authored;
        std::string name;
        SdfLayer::FileFormatArguments arguments;
        SdfLayer::SplitIdentifier(authored, &name, &arguments);
        std::string whole = PXR_NS::ArIsPackageRelativePath(from) ? inPackage(name, from) : PXR_NS::ArGetResolver().CreateIdentifier(name, from);
        // A path without "./" is looked for beside the file, where no file has a tile set's name.
        if (whole == name && name.find("<UDIM>") != std::string::npos) whole = PXR_NS::ArGetResolver().CreateIdentifier("./" + name, from);
        if (composed && arguments.empty()) {
            const ArResolvedPath found = PXR_NS::ArGetResolver().Resolve(whole);
            const SdfLayerRefPtr copy = found ? open(found) : SdfLayerRefPtr();
            if (copy) return copy->GetIdentifier();
        }
        return SdfLayer::CreateIdentifier(whole, arguments);
    }

    // `name` as a file in the package `from` is in: beside `from`, else from the package's root.
    static std::string inPackage(const std::string& name, const std::string& from) {
        if (PXR_NS::ArIsPackageRelativePath(name) || !PXR_NS::TfIsRelativePath(name)) return name;
        const auto [package, inside] = PXR_NS::ArSplitPackageRelativePathInner(from);
        const std::string beside = PXR_NS::ArJoinPackageRelativePath(package, PXR_NS::TfNormPath(PXR_NS::TfGetPathName(inside) + name));
        if (name.starts_with("./") || name.starts_with("../") || PXR_NS::ArGetResolver().Resolve(beside)) return beside;
        const std::string atRoot = PXR_NS::ArJoinPackageRelativePath(package, PXR_NS::TfNormPath(name));
        return PXR_NS::ArGetResolver().Resolve(atRoot) ? atRoot : beside;
    }

    std::uint64_t m_maxBytes;
    std::map<std::string, SdfLayerRefPtr> m_byPath;
};

}  // namespace

PrivateStage openPrivateStage(const std::string& file, const PXR_NS::ArResolverContext& context, std::uint64_t maxBytes) {
    const PXR_NS::ArResolverContextBinder binder(context);
    PXR_NS::TfErrorMark errors;
    PrivateStage result;
    Copies copies(maxBytes);
    const ArResolvedPath path = PXR_NS::ArGetResolver().Resolve(file);
    const SdfLayerRefPtr root = path ? copies.open(path) : SdfLayerRefPtr();
    result.bytes = copies.bytes;
    result.tooLarge = copies.tooLarge;
    if (root && !copies.tooLarge) {
        result.stage = PXR_NS::UsdStage::Open(root, SdfLayer::CreateAnonymous("private.usda"), context, PXR_NS::UsdStage::LoadAll);
        result.layers = std::move(copies.layers);
    }
    if (!result.stage) {
        if (!path) {
            result.error = "it isn't there";
        } else if (copies.tooLarge) {
            result.error = "it is too large";
        } else {
            result.error = errors.IsClean() ? "it can't be read" : errors.begin()->GetCommentary();
        }
    }
    errors.Clear();
    return result;
}

}  // namespace usdcc::usd
