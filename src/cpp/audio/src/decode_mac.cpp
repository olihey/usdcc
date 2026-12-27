// MP4 files with AudioToolbox, from memory.

#include "system_decoder.h"

#include <AudioToolbox/AudioToolbox.h>

#include <algorithm>
#include <array>
#include <cstring>

namespace usdcc::audio {
namespace {

using Bytes = std::span<const std::byte>;

OSStatus readBytes(void* client, SInt64 position, UInt32 wanted, void* buffer, UInt32* read) {
    const Bytes& file = *static_cast<const Bytes*>(client);
    *read = 0;
    if (position < 0) return kAudioFilePositionError;
    if (static_cast<std::size_t>(position) >= file.size()) return kAudioFileEndOfFileError;
    const Bytes rest = file.subspan(static_cast<std::size_t>(position));
    *read = static_cast<UInt32>(std::min<std::size_t>(wanted, rest.size()));
    std::memcpy(buffer, rest.data(), *read);
    return noErr;
}

SInt64 sizeOfFile(void* client) { return static_cast<SInt64>(static_cast<const Bytes*>(client)->size()); }

struct OpenFile {
    AudioFileID file = nullptr;
    ExtAudioFileRef reader = nullptr;

    OpenFile() = default;
    OpenFile(const OpenFile&) = delete;
    OpenFile& operator=(const OpenFile&) = delete;
    ~OpenFile() {
        if (reader) ExtAudioFileDispose(reader);
        if (file) AudioFileClose(file);
    }
};

}  // namespace

bool decodeWithSystem(std::span<const std::byte> file, double longestSeconds, Decoded& decoded, std::string& /*problem*/) {
    OpenFile opened;
    if (AudioFileOpenWithCallbacks(&file, &readBytes, nullptr, &sizeOfFile, nullptr, kAudioFileM4AType, &opened.file) != noErr) return false;
    if (ExtAudioFileWrapAudioFileID(opened.file, false, &opened.reader) != noErr) return false;

    AudioStreamBasicDescription format{};
    UInt32 size = sizeof(format);
    if (ExtAudioFileGetProperty(opened.reader, kExtAudioFileProperty_FileDataFormat, &size, &format) != noErr) return false;
    // More than two aren't mixed down here: decode() refuses them.
    const UInt32 channels = format.mChannelsPerFrame;
    decoded.channels = channels;
    decoded.rate = static_cast<std::uint32_t>(format.mSampleRate);
    if (channels < 1 || channels > 2 || decoded.rate == 0) return true;

    AudioStreamBasicDescription wanted{};
    wanted.mSampleRate = format.mSampleRate;
    wanted.mFormatID = kAudioFormatLinearPCM;
    wanted.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    wanted.mBitsPerChannel = 16;
    wanted.mChannelsPerFrame = channels;
    wanted.mFramesPerPacket = 1;
    wanted.mBytesPerFrame = channels * 2;
    wanted.mBytesPerPacket = wanted.mBytesPerFrame;
    if (ExtAudioFileSetProperty(opened.reader, kExtAudioFileProperty_ClientDataFormat, sizeof(wanted), &wanted) != noErr) return false;

    std::array<std::int16_t, 2 * 4096> block{};
    const double longest = longestSeconds * decoded.rate * channels;
    while (static_cast<double>(decoded.samples.size()) <= longest) {
        AudioBufferList list{};
        list.mNumberBuffers = 1;
        list.mBuffers[0] = {channels, static_cast<UInt32>(sizeof(block)), block.data()};
        UInt32 frames = static_cast<UInt32>(block.size()) / channels;
        // What a damaged file gives up to there is kept.
        if (ExtAudioFileRead(opened.reader, &frames, &list) != noErr || frames == 0) break;
        decoded.samples.insert(decoded.samples.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(frames * channels));
    }
    return true;
}

}  // namespace usdcc::audio
