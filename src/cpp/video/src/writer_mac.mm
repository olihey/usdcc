// AVFoundation's AVAssetWriter.

#include "writers.h"

#import <AVFoundation/AVFoundation.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>
#include <thread>
#include <utility>
#include <vector>

namespace usdcc::video {
namespace {

using namespace std::chrono_literals;

// A sound's frame: left and right, 16 bits each.
constexpr std::size_t kSoundFrame = std::size_t{kChannels} * sizeof(std::int16_t);
// So many pictures wait for the encoder at most.
constexpr std::size_t kWaiting = 4;
// Without a step for so long it has stopped.
constexpr auto kPatience = 60s;

std::string textOf(NSError* error) {
    NSString* text = error.localizedDescription;
    return text ? std::string(text.UTF8String) : std::string("the system's video writer stopped");
}

struct SoundPiece {
    std::vector<std::int16_t> samples;
    std::int64_t begin = 0;  // in frames of sound
};

class MacWriter : public Writer {
public:
    explicit MacWriter(const Format& format) : m_format(format) {}
    ~MacWriter() override {
        for (CVPixelBufferRef picture : m_pictures) CVPixelBufferRelease(picture);
        if (m_soundFormat) CFRelease(m_soundFormat);
        if (m_writer.status == AVAssetWriterStatusWriting) [m_writer cancelWriting];
    }

    bool open(const std::filesystem::path& file) {
        @autoreleasepool {
            NSError* error = nil;
            NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:file.c_str()]];
            m_writer = [[AVAssetWriter alloc] initWithURL:url fileType:AVFileTypeMPEG4 error:&error];
            if (!m_writer) return fail(textOf(error));
            NSDictionary* video = @{
                AVVideoCodecKey : AVVideoCodecTypeH264,
                AVVideoWidthKey : @(m_format.width),
                AVVideoHeightKey : @(m_format.height),
                AVVideoColorPropertiesKey : @{
                    AVVideoColorPrimariesKey : AVVideoColorPrimaries_ITU_R_709_2,
                    AVVideoTransferFunctionKey : AVVideoTransferFunction_ITU_R_709_2,
                    AVVideoYCbCrMatrixKey : AVVideoYCbCrMatrix_ITU_R_709_2,
                },
                AVVideoCompressionPropertiesKey : @{
                    AVVideoProfileLevelKey : AVVideoProfileLevelH264HighAutoLevel,
                    AVVideoAverageBitRateKey : @(bitsPerSecond(m_format)),
                },
            };
            if (![m_writer canApplyOutputSettings:video forMediaType:AVMediaTypeVideo]) return fail("the system can't encode this picture");
            m_video = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:video];
            // Else it waits for sound further ahead than the pictures, which there never is.
            m_video.expectsMediaDataInRealTime = YES;
            m_video.mediaTimeScale = static_cast<CMTimeScale>(m_format.rate.frames);
            m_adaptor = [AVAssetWriterInputPixelBufferAdaptor
                assetWriterInputPixelBufferAdaptorWithAssetWriterInput:m_video
                                           sourcePixelBufferAttributes:@{
                                               (__bridge NSString*)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
                                               (__bridge NSString*)kCVPixelBufferWidthKey : @(m_format.width),
                                               (__bridge NSString*)kCVPixelBufferHeightKey : @(m_format.height),
                                           }];
            [m_writer addInput:m_video];
            if (m_format.sound) {
                m_sound = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio
                                                             outputSettings:@{
                                                                 AVFormatIDKey : @(kAudioFormatMPEG4AAC),
                                                                 AVSampleRateKey : @(kSampleRate),
                                                                 AVNumberOfChannelsKey : @(kChannels),
                                                                 AVEncoderBitRateKey : @192000,
                                                             }];
                m_sound.expectsMediaDataInRealTime = YES;
                [m_writer addInput:m_sound];
                AudioStreamBasicDescription pcm = {};
                pcm.mSampleRate = kSampleRate;
                pcm.mFormatID = kAudioFormatLinearPCM;
                pcm.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
                pcm.mBytesPerPacket = pcm.mBytesPerFrame = kSoundFrame;
                pcm.mFramesPerPacket = 1;
                pcm.mChannelsPerFrame = kChannels;
                pcm.mBitsPerChannel = 16;
                if (CMAudioFormatDescriptionCreate(nullptr, &pcm, 0, nullptr, 0, nullptr, nullptr, &m_soundFormat) != noErr) {
                    return fail("the system can't encode this sound");
                }
            }
            if (![m_writer startWriting]) return fail(textOf(m_writer.error));
            [m_writer startSessionAtSourceTime:kCMTimeZero];
            return true;
        }
    }

    bool add(const Picture& picture, std::span<const std::int16_t> sound) override {
        @autoreleasepool {
            CVPixelBufferRef copy = nullptr;
            if (CVPixelBufferPoolCreatePixelBuffer(nullptr, m_adaptor.pixelBufferPool, &copy) != kCVReturnSuccess) {
                return fail(m_writer.error ? textOf(m_writer.error) : "no memory for a picture");
            }
            CVPixelBufferLockBaseAddress(copy, 0);
            auto* to = static_cast<std::uint8_t*>(CVPixelBufferGetBaseAddress(copy));
            const std::size_t bytesPerRow = CVPixelBufferGetBytesPerRow(copy);
            for (int y = 0; y < m_format.height; ++y) {
                std::memcpy(to + static_cast<std::size_t>(y) * bytesPerRow, picture.pixels + y * picture.bytesPerRow,
                            static_cast<std::size_t>(m_format.width) * 4);
            }
            CVPixelBufferUnlockBaseAddress(copy, 0);
            m_pictures.push_back(copy);
            // In pieces of a tenth of a second at most: the writer puts them between the pictures.
            constexpr std::size_t kPiece = std::size_t{kSampleRate} / 10 * kChannels;
            for (; m_sound && !sound.empty(); sound = sound.subspan(std::min(kPiece, sound.size()))) {
                const auto piece = sound.first(std::min(kPiece, sound.size()));
                m_pieces.push_back({{piece.begin(), piece.end()}, m_soundEnd});
                m_soundEnd += static_cast<std::int64_t>(piece.size()) / kChannels;
            }
            return drain(kWaiting);
        }
    }

    bool finish(const Progress& /*progress*/) override {
        @autoreleasepool {
            m_finishing = true;
            if (!drain(0)) return false;
            [m_writer endSessionAtSourceTime:CMTimeMake(m_frames * m_format.rate.seconds, static_cast<CMTimeScale>(m_format.rate.frames))];
            dispatch_semaphore_t written = dispatch_semaphore_create(0);
            [m_writer finishWritingWithCompletionHandler:^{
              dispatch_semaphore_signal(written);
            }];
            dispatch_semaphore_wait(written, DISPATCH_TIME_FOREVER);
            return m_writer.status == AVAssetWriterStatusCompleted || fail(textOf(m_writer.error));
        }
    }

private:
    // Hands over what the writer takes, until at most `left` pictures wait.
    bool drain(std::size_t left) {
        auto last = std::chrono::steady_clock::now();
        for (;;) {
            bool any = false;
            while (!m_pictures.empty() && m_video.readyForMoreMediaData) {
                const CMTime at = CMTimeMake(m_frames * m_format.rate.seconds, static_cast<CMTimeScale>(m_format.rate.frames));
                if (![m_adaptor appendPixelBuffer:m_pictures.front() withPresentationTime:at]) return fail(textOf(m_writer.error));
                CVPixelBufferRelease(m_pictures.front());
                m_pictures.pop_front();
                ++m_frames;
                any = true;
            }
            while (!m_pieces.empty() && m_sound.readyForMoreMediaData) {
                if (!append(m_pieces.front())) return fail(textOf(m_writer.error));
                m_pieces.pop_front();
                any = true;
            }
            if (m_finishing && m_pictures.empty() && !m_videoDone) {
                [m_video markAsFinished];
                m_videoDone = true;
                any = true;
            }
            if (m_finishing && m_pieces.empty() && !m_soundDone) {
                [m_sound markAsFinished];
                m_soundDone = true;
                any = true;
            }
            if (m_pictures.size() <= left && (!m_finishing || m_pieces.empty())) return true;
            if (m_writer.status != AVAssetWriterStatusWriting) return fail(textOf(m_writer.error));
            const auto now = std::chrono::steady_clock::now();
            if (any) last = now;
            if (now - last > kPatience) return fail("the system's video writer doesn't go on");
            if (!any) std::this_thread::sleep_for(1ms);
        }
    }

    bool append(const SoundPiece& piece) {
        const std::size_t size = piece.samples.size() * sizeof(std::int16_t);
        CMBlockBufferRef block = nullptr;
        if (CMBlockBufferCreateWithMemoryBlock(nullptr, nullptr, size, nullptr, nullptr, 0, size, kCMBlockBufferAssureMemoryNowFlag, &block) != noErr) {
            return false;
        }
        CMSampleBufferRef buffer = nullptr;
        const bool made = CMBlockBufferReplaceDataBytes(piece.samples.data(), block, 0, size) == noErr &&
                          CMAudioSampleBufferCreateReadyWithPacketDescriptions(nullptr, block, m_soundFormat, static_cast<CMItemCount>(size / kSoundFrame),
                                                                               CMTimeMake(piece.begin, kSampleRate), nullptr, &buffer) == noErr;
        const bool added = made && [m_sound appendSampleBuffer:buffer];
        if (buffer) CFRelease(buffer);
        CFRelease(block);
        return added;
    }

    Format m_format;
    AVAssetWriter* m_writer = nil;
    AVAssetWriterInput* m_video = nil;
    AVAssetWriterInput* m_sound = nil;
    AVAssetWriterInputPixelBufferAdaptor* m_adaptor = nil;
    CMAudioFormatDescriptionRef m_soundFormat = nullptr;
    std::deque<CVPixelBufferRef> m_pictures;
    std::deque<SoundPiece> m_pieces;
    std::int64_t m_frames = 0;    // handed over
    std::int64_t m_soundEnd = 0;  // of m_pieces
    bool m_finishing = false;
    bool m_videoDone = false;
    bool m_soundDone = false;
};

}  // namespace

std::unique_ptr<Writer> makeSystemWriter(const std::filesystem::path& file, const Format& format, std::string& problem) {
    auto writer = std::make_unique<MacWriter>(format);
    if (writer->open(file)) return writer;
    problem = writer->problem();
    return nullptr;
}

}  // namespace usdcc::video
