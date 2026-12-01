#include "video_encoder.h"

#include <algorithm>

namespace usdcc::broadcast {

QString VideoEncoder::codecOf(const QByteArray& annexB) {
    // Each NAL unit follows a start code (00 00 01, or 00 00 00 01); the SPS is type 7, and
    // its first three bytes after the header are profile, constraint flags and level.
    for (qsizetype i = 0; i + 6 < annexB.size(); ++i) {
        if (annexB[i] == 0 && annexB[i + 1] == 0 && annexB[i + 2] == 1) {
            const qsizetype nal = i + 3;
            if ((quint8(annexB[nal]) & 0x1f) == 7 && nal + 3 < annexB.size()) {
                const QString hex = QStringLiteral("%1%2%3")
                                        .arg(quint8(annexB[nal + 1]), 2, 16, QLatin1Char('0'))
                                        .arg(quint8(annexB[nal + 2]), 2, 16, QLatin1Char('0'))
                                        .arg(quint8(annexB[nal + 3]), 2, 16, QLatin1Char('0'));
                return QStringLiteral("avc1.") + hex.toUpper();
            }
            i = nal - 1;
        }
    }
    return {};
}

QImage VideoEncoder::fit(const QImage& image, int maxWidth, bool smooth) {
    QImage scaled = image.width() > maxWidth
                        ? image.scaledToWidth(maxWidth, smooth ? Qt::SmoothTransformation : Qt::FastTransformation)
                        : image;
    // 4:2:0 needs even sizes: the last column or row goes.
    const int width = scaled.width() & ~1;
    const int height = scaled.height() & ~1;
    if (width != scaled.width() || height != scaled.height()) scaled = scaled.copy(0, 0, width, height);
    return scaled;
}

int VideoEncoder::bitsFor(const Options& options, QSize size) {
    const double area = double(size.width()) * size.height() / (1920.0 * 1080.0);
    return std::max(500'000, int(options.bitsPerSecond * area));
}

#if !defined(__APPLE__) && !defined(_WIN32)
std::unique_ptr<VideoEncoder> VideoEncoder::create(const Options&, QString* why) {
    if (why) *why = QStringLiteral("No H.264 encoder on this platform");
    return nullptr;
}

bool VideoEncoder::isAvailable() { return false; }
#endif

}  // namespace usdcc::broadcast
