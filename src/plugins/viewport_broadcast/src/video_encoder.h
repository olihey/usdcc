#pragma once

// H.264 for a viewport broadcast (docs/done/VIEWPORT_BROADCAST.md §4.2, §11.9): the machine's own
// encoder, no library of ours. VideoToolbox on macOS, Media Foundation on Windows; none
// elsewhere, where watchers keep JPEG.
//
// One encoder serves every watcher. It is used from one thread at a time (the broadcast's
// worker), and gives Annex B (start codes) with no B-frames, so each frame can be decoded as
// it comes, as the page's VideoDecoder takes it.

#include <QByteArray>
#include <QImage>
#include <QSize>
#include <QString>

#include <memory>
#include <optional>

namespace usdcc::broadcast {

class VideoEncoder {
public:
    struct Options {
        int bitsPerSecond = 4'000'000;  // At 1920 wide; scaled with the area for other sizes
        int framesPerSecond = 30;       // What the rate control expects; frames come when the picture changes
        int keyEverySeconds = 10;       // A key frame at least this often, for a watcher that lost one
        // The GPU's encoder where there is one (VideoToolbox's hardware, NVENC, AMF, Quick
        // Sync), else the processor's. False: the processor's only (for the tests).
        bool hardware = true;
    };

    struct Frame {
        QByteArray annexB;  // The access unit; a key frame starts with its SPS and PPS
        bool key = false;
        QSize size;
        QString codec;  // For a key frame: "avc1.PPCCLL", from its SPS (WebCodecs' codec string)
    };

    virtual ~VideoEncoder() = default;

    // This platform's, or nullptr with why in `why` (none here, or the system's failed).
    static std::unique_ptr<VideoEncoder> create(const Options& options, QString* why = nullptr);
    // Whether this platform has one at all, without starting it.
    static bool isAvailable();
    // The name the log and the stats give it: "VideoToolbox", "Media Foundation: NVIDIA
    // H.264 Encoder MFT".
    virtual QString name() const = 0;

    // Encodes `image` (any format; its size even in both directions) shown at `timestampUs`.
    // A key frame when `key`, at the first frame, and when the size changed since the last.
    // nullopt when the encoder failed (it may then be dropped); a frame with no bytes when
    // it held this one back, so there is nothing to send yet.
    virtual std::optional<Frame> encode(const QImage& image, qint64 timestampUs, bool key) = 0;

    // The codec string of an access unit's SPS, "avc1.42E01F"; empty when it has none.
    static QString codecOf(const QByteArray& annexB);
    // `image`, made even in both directions and at most `maxWidth` wide.
    static QImage fit(const QImage& image, int maxWidth, bool smooth);
    // The rate for `size`: `options.bitsPerSecond` at 1920×1080, by area, at least 500 kbit/s.
    static int bitsFor(const Options& options, QSize size);
};

}  // namespace usdcc::broadcast
