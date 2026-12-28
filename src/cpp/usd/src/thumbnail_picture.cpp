#include "usdcc/usd/thumbnail_picture.h"

#include "usdcc/usd/color_management.h"

#include <pxr/base/gf/half.h>
#include <pxr/base/tf/errorMark.h>
#include <pxr/imaging/hio/image.h>
#include <pxr/imaging/hio/types.h>
#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/resolvedPath.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>

#include <QBuffer>
#include <QByteArray>
#include <QImageReader>
#include <QSize>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace usdcc::usd {

namespace {

// HioImage reads a whole image into memory first: one that takes more isn't tried.
constexpr size_t kMaxDecodedBytes = size_t(1536) * 1024 * 1024;

// Within kThumbnailSide, never larger than it is, never without a side.
QSize thumbnailSize(const QSize& size) {
    if (std::max(size.width(), size.height()) <= kThumbnailSide) return size;
    return size.scaled(kThumbnailSide, kThumbnailSide, Qt::KeepAspectRatio).expandedTo({1, 1});
}

QImage readWithQt(const PXR_NS::ArResolvedPath& file) {
    const std::shared_ptr<PXR_NS::ArAsset> asset = PXR_NS::ArGetResolver().OpenAsset(file);
    const std::shared_ptr<const char> bytes = asset ? asset->GetBuffer() : nullptr;
    if (!bytes) return {};
    QByteArray data = QByteArray::fromRawData(bytes.get(), static_cast<qsizetype>(asset->GetSize()));
    QBuffer buffer(&data);
    if (!buffer.open(QIODevice::ReadOnly)) return {};
    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    // A JPEG is decoded near this size, which is many times faster than all of it.
    if (reader.size().isValid()) reader.setScaledSize(thumbnailSize(reader.size()));
    QImage image = reader.read();
    if (image.isNull()) return {};
    if (thumbnailSize(image.size()) != image.size()) {
        image = image.scaled(thumbnailSize(image.size()), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    return image.convertToFormat(image.hasAlphaChannel() ? QImage::Format_ARGB32 : QImage::Format_RGB32);
}

// One channel's value: a float's own, an integer's over its range.
float channelValue(const std::byte* at, PXR_NS::HioType type) {
    switch (type) {
        case PXR_NS::HioTypeUnsignedByte:
        case PXR_NS::HioTypeUnsignedByteSRGB:
            return static_cast<float>(*reinterpret_cast<const uint8_t*>(at)) / 255.0f;
        case PXR_NS::HioTypeUnsignedShort:
            return static_cast<float>(*reinterpret_cast<const uint16_t*>(at)) / 65535.0f;
        case PXR_NS::HioTypeHalfFloat:
            return static_cast<float>(*reinterpret_cast<const PXR_NS::GfHalf*>(at));
        case PXR_NS::HioTypeFloat:
            return *reinterpret_cast<const float*>(at);
        default:
            return 0.0f;
    }
}

ThumbnailPicture readWithHio(const PXR_NS::ArResolvedPath& file, const ImageTransform* transform) {
    using Hio = PXR_NS::HioImage;
    const PXR_NS::HioImageSharedPtr source = Hio::OpenForReading(file.GetPathString(), 0, 0, Hio::SourceColorSpace::Auto, true);
    if (!source || source->GetWidth() <= 0 || source->GetHeight() <= 0) return {};
    const PXR_NS::HioFormat format = source->GetFormat();
    const PXR_NS::HioType type = PXR_NS::HioGetHioType(format);
    const int channels = PXR_NS::HioGetComponentCount(format);
    const bool known = type == PXR_NS::HioTypeUnsignedByte || type == PXR_NS::HioTypeUnsignedByteSRGB ||
                       type == PXR_NS::HioTypeUnsignedShort || type == PXR_NS::HioTypeHalfFloat || type == PXR_NS::HioTypeFloat;
    if (!known || PXR_NS::HioIsCompressed(format) || channels < 1 || channels > 4) return {};
    const size_t pixelBytes = PXR_NS::HioGetDataSizeOfFormat(format);
    if (size_t(source->GetWidth()) * size_t(source->GetHeight()) * pixelBytes > kMaxDecodedBytes) return {};

    const QSize size = thumbnailSize({source->GetWidth(), source->GetHeight()});
    std::vector<std::byte> pixels(size_t(size.width()) * size_t(size.height()) * pixelBytes);
    Hio::StorageSpec storage;
    storage.width = size.width();
    storage.height = size.height();
    storage.depth = 1;
    storage.format = format;
    storage.flipped = false;
    storage.data = pixels.data();
    if (!source->Read(storage)) return {};

    const bool linear = type == PXR_NS::HioTypeHalfFloat || type == PXR_NS::HioTypeFloat;
    const size_t channelBytes = pixelBytes / size_t(channels);
    // One channel is grey, two are grey and alpha.
    const bool grey = channels < 3;
    const bool alpha = channels == 2 || channels == 4;
    QImage image(size, QImage::Format_RGBA32FPx4);
    for (int y = 0; y < size.height(); ++y) {
        auto* row = reinterpret_cast<float*>(image.scanLine(y));
        const std::byte* from = pixels.data() + size_t(y) * size_t(size.width()) * pixelBytes;
        for (int x = 0; x < size.width(); ++x, from += pixelBytes) {
            const auto channel = [&](int index) { return channelValue(from + size_t(index) * channelBytes, type); };
            float* rgba = row + size_t(x) * 4;
            for (int c = 0; c < 3; ++c) {
                const float value = channel(grey ? 0 : c);
                rgba[c] = std::isfinite(value) ? value : 0.0f;
            }
            rgba[3] = alpha ? std::clamp(channel(channels - 1), 0.0f, 1.0f) : 1.0f;
        }
        if (linear && transform) transform->apply(row, size_t(size.width()));
        for (int i = 0; i < size.width() * 4; ++i) row[i] = std::clamp(row[i], 0.0f, 1.0f);
    }
    return {image.convertToFormat(alpha ? QImage::Format_ARGB32 : QImage::Format_RGB32), linear};
}

}  // namespace

ThumbnailPicture readThumbnailPicture(const std::string& path, const PXR_NS::ArResolverContext& context, const ImageTransform* transform) {
    const PXR_NS::ArResolverContextBinder binder(context);
    // A file that can't be read gets an icon, not a line in the Log for each.
    PXR_NS::TfErrorMark errors;
    ThumbnailPicture picture;
    const PXR_NS::ArResolvedPath file = PXR_NS::ArGetResolver().Resolve(path);
    if (!file.empty()) {
        picture.image = readWithQt(file);
        if (picture.image.isNull()) picture = readWithHio(file, transform);
    }
    errors.Clear();
    return picture;
}

}  // namespace usdcc::usd
