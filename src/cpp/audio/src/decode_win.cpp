// MP4 files with Media Foundation, from memory. The editions of Windows without media features
// don't have it, so its DLLs are loaded when they are needed: linked, usdcc wouldn't start there.

#include "system_decoder.h"

#include <windows.h>

#include <objbase.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <cstring>
#include <limits>

using Microsoft::WRL::ComPtr;

namespace usdcc::audio {
namespace {

struct MediaFoundation {
    decltype(&::MFStartup) startup = nullptr;
    decltype(&::MFShutdown) shutdown = nullptr;
    decltype(&::MFCreateMediaType) createMediaType = nullptr;
    decltype(&::MFCreateMFByteStreamOnStream) createByteStream = nullptr;
    decltype(&::MFCreateSourceReaderFromByteStream) createReader = nullptr;

    bool complete() const { return startup && shutdown && createMediaType && createByteStream && createReader; }
};

template <typename Function>
void load(HMODULE library, const char* name, Function& function) {
    if (library) function = reinterpret_cast<Function>(::GetProcAddress(library, name));
}

// Loaded once, and kept.
const MediaFoundation& mediaFoundation() {
    static const MediaFoundation loaded = [] {
        MediaFoundation functions;
        const HMODULE platform = ::LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        load(platform, "MFStartup", functions.startup);
        load(platform, "MFShutdown", functions.shutdown);
        load(platform, "MFCreateMediaType", functions.createMediaType);
        load(platform, "MFCreateMFByteStreamOnStream", functions.createByteStream);
        const HMODULE reading = ::LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        load(reading, "MFCreateSourceReaderFromByteStream", functions.createReader);
        return functions;
    }();
    return loaded;
}

// COM and Media Foundation on this thread, for as long as it lives.
struct Session {
    const MediaFoundation& functions;
    bool com = false;
    bool started = false;

    explicit Session(const MediaFoundation& loaded) : functions(loaded) {
        // Failing is fine too: the thread has COM already, of another kind.
        com = SUCCEEDED(::CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        started = SUCCEEDED(functions.startup(MF_VERSION, MFSTARTUP_LITE));
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session() {
        if (started) functions.shutdown();
        if (com) ::CoUninitialize();
    }
};

constexpr auto kAudioStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);

ComPtr<IMFSourceReader> openReader(const MediaFoundation& functions, std::span<const std::byte> file) {
    if (file.size() > std::numeric_limits<UINT>::max()) return nullptr;
    ComPtr<IStream> stream;
    stream.Attach(::SHCreateMemStream(reinterpret_cast<const BYTE*>(file.data()), static_cast<UINT>(file.size())));
    ComPtr<IMFByteStream> bytes;
    if (!stream || FAILED(functions.createByteStream(stream.Get(), &bytes))) return nullptr;
    // There is no name to tell the format by.
    ComPtr<IMFAttributes> attributes;
    if (SUCCEEDED(bytes.As(&attributes))) attributes->SetString(MF_BYTESTREAM_CONTENT_TYPE, L"audio/mp4");

    ComPtr<IMFSourceReader> reader;
    if (FAILED(functions.createReader(bytes.Get(), nullptr, &reader))) return nullptr;
    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    if (FAILED(reader->SetStreamSelection(kAudioStream, TRUE))) return nullptr;
    ComPtr<IMFMediaType> wanted;
    if (FAILED(functions.createMediaType(&wanted))) return nullptr;
    wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    wanted->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    wanted->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    if (FAILED(reader->SetCurrentMediaType(kAudioStream, nullptr, wanted.Get()))) return nullptr;
    return reader;
}

bool readFormat(IMFSourceReader& reader, Decoded& decoded) {
    ComPtr<IMFMediaType> type;
    UINT32 channels = 0;
    UINT32 rate = 0;
    UINT32 bits = 0;
    if (FAILED(reader.GetCurrentMediaType(kAudioStream, &type)) || FAILED(type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)) ||
        FAILED(type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) || FAILED(type->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits))) {
        return false;
    }
    // In the middle of a file it can't change: what is there was read as the one before.
    if (!decoded.samples.empty() && (channels != decoded.channels || rate != decoded.rate)) return false;
    decoded.channels = channels;
    decoded.rate = rate;
    return bits == 16 && channels > 0 && rate > 0;
}

bool append(IMFSample& sample, Decoded& decoded) {
    ComPtr<IMFMediaBuffer> buffer;
    BYTE* data = nullptr;
    DWORD size = 0;
    if (FAILED(sample.ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&data, nullptr, &size))) return false;
    const std::size_t before = decoded.samples.size();
    const std::size_t count = size / sizeof(std::int16_t);
    decoded.samples.resize(before + count);
    std::memcpy(decoded.samples.data() + before, data, count * sizeof(std::int16_t));
    buffer->Unlock();
    return true;
}

}  // namespace

bool decodeWithSystem(std::span<const std::byte> file, double longestSeconds, Decoded& decoded, std::string& problem) {
    const MediaFoundation& functions = mediaFoundation();
    if (!functions.complete()) {
        problem = "M4A can't be decoded without Windows' Media Feature Pack. Install it, or convert the file to MP3, WAV or FLAC.";
        return false;
    }
    // Before the reader, which has to go first.
    const Session session(functions);
    if (!session.started) return false;
    const ComPtr<IMFSourceReader> reader = openReader(functions, file);
    if (!reader || !readFormat(*reader.Get(), decoded)) return false;

    while (static_cast<double>(decoded.samples.size()) <= longestSeconds * decoded.rate * decoded.channels) {
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        // What a damaged file gives up to there is kept.
        if (FAILED(reader->ReadSample(kAudioStream, 0, nullptr, &flags, nullptr, &sample)) || (flags & MF_SOURCE_READERF_ERROR)) break;
        if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) && !readFormat(*reader.Get(), decoded)) return false;
        if (sample && !append(*sample.Get(), decoded)) break;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
    return true;
}

}  // namespace usdcc::audio
