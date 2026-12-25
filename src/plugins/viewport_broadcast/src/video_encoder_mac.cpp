// H.264 on macOS: VideoToolbox, on the GPU's media engine where there is one
// (docs/done/VIEWPORT_BROADCAST.md §11.9). A system framework: nothing to ship.
#include "video_encoder.h"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <VideoToolbox/VideoToolbox.h>

#include <cstring>
#include <utility>

namespace usdcc::broadcast {

namespace {

const char kStartCode[] = {0, 0, 0, 1};

CFNumberRef number(int value) { return CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &value); }

class VideoToolboxEncoder : public VideoEncoder {
public:
    explicit VideoToolboxEncoder(const Options& options) : m_options(options) {}
    ~VideoToolboxEncoder() override { stop(); }

    QString name() const override {
        return m_hardware ? QStringLiteral("VideoToolbox (GPU)") : QStringLiteral("VideoToolbox (software)");
    }

    bool start(QSize size, QString* why) {
        stop();
        const void* keys[] = {kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder};
        const void* values[] = {m_options.hardware ? kCFBooleanTrue : kCFBooleanFalse};
        CFDictionaryRef specification = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1,
                                                           &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        CFNumberRef format = number(kCVPixelFormatType_32BGRA);
        CFNumberRef width = number(size.width());
        CFNumberRef height = number(size.height());
        const void* bufferKeys[] = {kCVPixelBufferPixelFormatTypeKey, kCVPixelBufferWidthKey, kCVPixelBufferHeightKey};
        const void* bufferValues[] = {format, width, height};
        CFDictionaryRef buffers = CFDictionaryCreate(kCFAllocatorDefault, bufferKeys, bufferValues, 3,
                                                     &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        const OSStatus status = VTCompressionSessionCreate(kCFAllocatorDefault, size.width(), size.height(),
                                                           kCMVideoCodecType_H264, specification, buffers, nullptr,
                                                           &VideoToolboxEncoder::output, this, &m_session);
        CFRelease(specification);
        CFRelease(buffers);
        CFRelease(format);
        CFRelease(width);
        CFRelease(height);
        if (status != noErr || !m_session) {
            if (why) *why = QStringLiteral("VideoToolbox couldn't start an H.264 session (%1)").arg(int(status));
            m_session = nullptr;
            return false;
        }
        // Live: no frames held back, none reordered (no B-frames), so each decodes as it comes.
        VTSessionSetProperty(m_session, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
        VTSessionSetProperty(m_session, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
        VTSessionSetProperty(m_session, kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_Main_AutoLevel);
        CFNumberRef bits = number(bitsFor(m_options, size));
        VTSessionSetProperty(m_session, kVTCompressionPropertyKey_AverageBitRate, bits);
        CFRelease(bits);
        CFNumberRef rate = number(m_options.framesPerSecond);
        VTSessionSetProperty(m_session, kVTCompressionPropertyKey_ExpectedFrameRate, rate);
        CFRelease(rate);
        CFNumberRef keyInterval = number(m_options.keyEverySeconds);
        VTSessionSetProperty(m_session, kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration, keyInterval);
        CFRelease(keyInterval);
        VTCompressionSessionPrepareToEncodeFrames(m_session);
        // Whether it got the hardware encoder, asked for or not.
        CFBooleanRef hardware = nullptr;
        m_hardware = VTSessionCopyProperty(m_session, kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder,
                                           kCFAllocatorDefault, static_cast<void*>(&hardware)) == noErr &&
                     hardware && CFBooleanGetValue(hardware);
        if (hardware) CFRelease(hardware);
        m_size = size;
        return true;
    }

    std::optional<Frame> encode(const QImage& image, qint64 timestampUs, bool key) override {
        if (image.isNull() || (image.width() & 1) || (image.height() & 1)) return std::nullopt;
        if (!m_session || image.size() != m_size) {
            if (!start(image.size(), nullptr)) return std::nullopt;
            key = true;
        }
        CVPixelBufferRef pixels = nullptr;
        CVPixelBufferPoolRef pool = VTCompressionSessionGetPixelBufferPool(m_session);
        if (!pool || CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool, &pixels) != kCVReturnSuccess) {
            return std::nullopt;
        }
        // Qt's RGB32 is 0xffRRGGBB: B, G, R, A in memory here, which is BGRA.
        const QImage bgra = image.convertToFormat(QImage::Format_RGB32);
        CVPixelBufferLockBaseAddress(pixels, 0);
        auto* target = static_cast<uchar*>(CVPixelBufferGetBaseAddress(pixels));
        const size_t stride = CVPixelBufferGetBytesPerRow(pixels);
        const size_t row = size_t(bgra.width()) * 4;
        for (int y = 0; y < bgra.height(); ++y) std::memcpy(target + size_t(y) * stride, bgra.constScanLine(y), row);
        CVPixelBufferUnlockBaseAddress(pixels, 0);

        CFDictionaryRef properties = nullptr;
        if (key) {
            const void* keys[] = {kVTEncodeFrameOptionKey_ForceKeyFrame};
            const void* values[] = {kCFBooleanTrue};
            properties = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                                            &kCFTypeDictionaryValueCallBacks);
        }
        m_frame.reset();
        m_failed = false;
        const OSStatus status = VTCompressionSessionEncodeFrame(m_session, pixels, CMTimeMake(timestampUs, 1'000'000),
                                                                kCMTimeInvalid, properties, nullptr, nullptr);
        if (properties) CFRelease(properties);
        CVPixelBufferRelease(pixels);
        if (status != noErr) return std::nullopt;
        // Waits for this frame: it is out before encode() returns (RealTime, no reordering).
        VTCompressionSessionCompleteFrames(m_session, kCMTimeInvalid);
        if (m_failed || !m_frame) return std::nullopt;
        m_frame->size = m_size;
        if (m_frame->key) m_frame->codec = codecOf(m_frame->annexB);
        return std::exchange(m_frame, std::nullopt);
    }

private:
    void stop() {
        if (!m_session) return;
        VTCompressionSessionCompleteFrames(m_session, kCMTimeInvalid);
        VTCompressionSessionInvalidate(m_session);
        CFRelease(m_session);
        m_session = nullptr;
    }

    // VideoToolbox's output: length-prefixed NAL units (AVCC), made Annex B, with the
    // parameter sets in front of a key frame.
    static void output(void* refcon, void*, OSStatus status, VTEncodeInfoFlags, CMSampleBufferRef sample) {
        auto* self = static_cast<VideoToolboxEncoder*>(refcon);
        if (status != noErr || !sample || !CMSampleBufferDataIsReady(sample)) {
            self->m_failed = true;
            return;
        }
        Frame frame;
        CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sample, false);
        frame.key = true;
        if (attachments && CFArrayGetCount(attachments) > 0) {
            auto dictionary = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(attachments, 0));
            frame.key = !CFDictionaryContainsKey(dictionary, kCMSampleAttachmentKey_NotSync);
        }
        CMFormatDescriptionRef format = CMSampleBufferGetFormatDescription(sample);
        int headerLength = 4;
        if (frame.key && format) {
            size_t count = 0;
            CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, 0, nullptr, nullptr, &count, &headerLength);
            for (size_t i = 0; i < count; ++i) {
                const uint8_t* set = nullptr;
                size_t size = 0;
                if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, i, &set, &size, nullptr, nullptr) == noErr) {
                    frame.annexB.append(kStartCode, 4);
                    frame.annexB.append(reinterpret_cast<const char*>(set), qsizetype(size));
                }
            }
        }
        CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
        size_t total = 0;
        char* data = nullptr;
        if (!block || CMBlockBufferGetDataPointer(block, 0, nullptr, &total, &data) != kCMBlockBufferNoErr || headerLength != 4) {
            self->m_failed = true;
            return;
        }
        for (size_t at = 0; at + 4 <= total;) {
            const quint32 length = (quint32(quint8(data[at])) << 24) | (quint32(quint8(data[at + 1])) << 16) |
                                   (quint32(quint8(data[at + 2])) << 8) | quint32(quint8(data[at + 3]));
            at += 4;
            if (at + length > total) break;
            frame.annexB.append(kStartCode, 4);
            frame.annexB.append(data + at, qsizetype(length));
            at += length;
        }
        self->m_frame = std::move(frame);
    }

    Options m_options;
    VTCompressionSessionRef m_session = nullptr;
    bool m_hardware = false;
    QSize m_size;
    std::optional<Frame> m_frame;
    bool m_failed = false;
};

}  // namespace

std::unique_ptr<VideoEncoder> VideoEncoder::create(const Options& options, QString* why) {
    auto encoder = std::make_unique<VideoToolboxEncoder>(options);
    // Tried at a small size, so a machine where it can't start says so now.
    if (!encoder->start(QSize(320, 240), why)) return nullptr;
    return encoder;
}

bool VideoEncoder::isAvailable() { return true; }

}  // namespace usdcc::broadcast
