#pragma once

// Where a file's thumbnail may already be (docs/in-progress/ASSET_BROWSER.md §4.1): in the
// .asset_info of its folder, in the file itself, or where another tool left one. Qt-free;
// usdcc/usd/thumbnail_service.h shows them and makes the ones that are missing.

#include <pxr/usd/ar/resolverContext.h>

#include <set>
#include <string>
#include <vector>

namespace usdcc::usd {

// By the extension: an image a texture can be ("png", "exr", "tx"), read here or not.
bool isImageFile(const std::string& path);
// "usd", "usda", "usdc", "usdz".
bool isUsdFile(const std::string& path);

// What of a folder's thumbnails is there, so that a file without one costs no request of its
// own: names, not paths. A folder is on disk ("/show/tex") or a server's ("webdav://studio/tex/").
struct ThumbnailFolder {
    std::set<std::string> assetInfo;  // in .asset_info
    std::set<std::string> thumbs;     // in .thumbs/256x256
};
// Two listings, whatever the folder holds. For any thread but the UI's: a server may take its
// time. A folder that isn't there or can't be listed has none.
ThumbnailFolder readThumbnailFolder(const std::string& folder, const PXR_NS::ArResolverContext& context);

// The folder a file is in, as ThumbnailFolder takes it, and the file's own name.
std::string folderOfFile(const std::string& file);
std::string nameOfFile(const std::string& file);
// `name` in `folder`.
std::string fileInFolder(const std::string& folder, const std::string& name);

// The thumbnail in `file`'s .asset_info; empty when there is none.
std::string assetInfoThumbnail(const std::string& file, const ThumbnailFolder& folder);
// The one other tools left: .thumbs/256x256/<file name>.png, then <name>.png beside the file when
// `beside`, the names in its folder, has it. An everyday picture takes no neighbour's: wood.png
// beside wood.jpg may be another picture.
std::string otherToolsThumbnail(const std::string& file, const ThumbnailFolder& folder, const std::set<std::string>& beside);

// The default image of AssetPreviewsAPI on a USD file's default prim, as a path to resolve; empty
// without one. Reads the root layer, without composing: the whole file, from a server. Any thread.
std::string assetPreviewsThumbnail(const std::string& file, const PXR_NS::ArResolverContext& context);

}  // namespace usdcc::usd
