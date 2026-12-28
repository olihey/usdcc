#pragma once

// An image file as a thumbnail (docs/in-progress/ASSET_BROWSER.md §4.2): scaled down, an EXR's or
// HDR's linear values through the view transform. Qt reads what it can, OpenUSD's HioImage the
// rest.

#include "usdcc/core/export.h"

#include <pxr/usd/ar/resolverContext.h>

#include <QImage>
#include <QString>

#include <string>

namespace usdcc::usd {

class ImageTransform;

// The longer side of a thumbnail: the largest tile on a high-DPI screen.
inline constexpr int kThumbnailSide = 512;

struct USDCC_USD_UI_API ThumbnailPicture {
    QImage image;           // null when it couldn't be read
    bool isLinear = false;  // it went through the transform
};
// `path` (on disk, on a server, or in a package) resolved in `context` and read, no larger than
// kThumbnailSide. `transform` (ColorManagement::imageTransform(), taken on the UI thread) shows
// linear values; without one they're clipped. Safe on any thread; downloads a server's file.
USDCC_USD_UI_API ThumbnailPicture readThumbnailPicture(const std::string& path, const PXR_NS::ArResolverContext& context,
                                                       const ImageTransform* transform);

}  // namespace usdcc::usd
