// Media Foundation's sink writer. The editions of Windows without media features don't have it, so
// its DLLs are loaded when they are needed: linked, usdcc wouldn't start there.

#include "nv12.h"
#include "writers.h"

#include <windows.h>

#include <objbase.h>

#include <codecapi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace usdcc::video {
namespace {

constexpr std::int64_t kSecond = 10'000'000;  // Media Foundation counts 100 ns

struct MediaFoundation {
    decltype(&::MFStartup) startup = nullptr;
    decltype(&::MFShutdown) shutdown = nullptr;
    decltype(&::MFCreateMediaType) createMediaType = nullptr;
    decltype(&::MFCreateSample) createSample = nullptr;
    decltype(&::MFCreateMemoryBuffer) createBuffer = nullptr;
    decltype(&::MFCreateSinkWriterFromURL) createWriter = nullptr;

    bool complete() const { return startup && shutdown && createMediaType && createSample && createBuffer && createWriter; }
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
        load(platform, "MFCreateSample", functions.createSample);
        load(platform, "MFCreateMemoryBuffer", functions.createBuffer);
        const HMODULE writing = ::LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        load(writing, "MFCreateSinkWriterFromURL", functions.createWriter);
        return functions;
    }();
    return loaded;
}

class WindowsWriter : public Writer {
public:
    explicit WindowsWriter(const Format& format) : m_functions(mediaFoundation()), m_format(format) {}
    ~WindowsWriter() override {
        m_writer.Reset();
        if (m_started) m_functions.shutdown();
        if (m_com) ::CoUninitialize();
    }

    bool open(const std::filesystem::path& file) {
        m_com = SUCCEEDED(::CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        if (!check(m_functions.startup(MF_VERSION, MFSTARTUP_LITE), "start")) return false;
        m_started = true;
        return check(m_functions.createWriter(file.c_str(), nullptr, nullptr, &m_writer), "open the file") && addVideo() &&
               (!m_format.sound || addSound()) && check(m_writer->BeginWriting(), "begin");
    }

    bool add(const Picture& picture, std::span<const std::int16_t> sound) override {
        const std::int64_t begin = frameTime(m_format.rate, m_frames, kSecond);
        const std::int64_t end = frameTime(m_format.rate, m_frames + 1, kSecond);
        const std::size_t size = nv12Size(m_format.width, m_format.height);
        const auto fillPicture = [&](std::uint8_t* to) { toNv12(picture, m_format.width, m_format.height, to); };
        if (!write(m_video, size, begin, end - begin, fillPicture)) return false;
        ++m_frames;
        // In pieces of a tenth of a second at most, so that none is far ahead of the pictures.
        constexpr std::size_t kPiece = std::size_t{kSampleRate} / 10 * kChannels;
        for (; m_format.sound && !sound.empty(); sound = sound.subspan(std::min(kPiece, sound.size()))) {
            const auto piece = sound.first(std::min(kPiece, sound.size()));
            const std::int64_t from = m_samples * kSecond / kSampleRate;
            m_samples += static_cast<std::int64_t>(piece.size()) / kChannels;
            const auto fillSound = [&](std::uint8_t* to) { std::memcpy(to, piece.data(), piece.size_bytes()); };
            if (!write(m_sound, piece.size_bytes(), from, m_samples * kSecond / kSampleRate - from, fillSound)) return false;
        }
        return true;
    }

    bool finish(const Progress& /*progress*/) override { return check(m_writer->Finalize(), "finish"); }

private:
    bool check(HRESULT result, const char* doing) {
        if (SUCCEEDED(result)) return true;
        char text[96];
        std::snprintf(text, sizeof text, "Windows' video writer couldn't %s (0x%08lx)", doing, static_cast<unsigned long>(result));
        return fail(text);
    }

    bool describePicture(const GUID& kind, ComPtr<IMFMediaType>& type) {
        return check(m_functions.createMediaType(&type), "describe the picture") &&
               check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "describe the picture") &&
               check(type->SetGUID(MF_MT_SUBTYPE, kind), "describe the picture") &&
               check(::MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(m_format.width), static_cast<UINT32>(m_format.height)),
                     "describe the picture") &&
               check(::MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(m_format.rate.frames), static_cast<UINT32>(m_format.rate.seconds)),
                     "describe the picture") &&
               check(::MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1), "describe the picture") &&
               check(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive), "describe the picture") &&
               check(type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709), "describe the picture") &&
               check(type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709), "describe the picture") &&
               check(type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709), "describe the picture") &&
               check(type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235), "describe the picture");
    }

    bool addVideo() {
        ComPtr<IMFMediaType> encoded;
        ComPtr<IMFMediaType> given;
        // A type is a list of attributes, as the encoder takes them.
        ComPtr<IMFMediaType> encoder;
        // Pictures in their order: with others between them they would begin late, and the file
        // doesn't say so.
        if (!check(m_functions.createMediaType(&encoder), "describe the picture") ||
            !check(encoder->SetUINT32(CODECAPI_AVEncMPVDefaultBPictureCount, 0), "describe the picture")) {
            return false;
        }
        return describePicture(MFVideoFormat_H264, encoded) &&
               check(encoded->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(bitsPerSecond(m_format))), "describe the picture") &&
               check(encoded->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High), "describe the picture") &&
               check(m_writer->AddStream(encoded.Get(), &m_video), "encode a picture of this size") && describePicture(MFVideoFormat_NV12, given) &&
               check(given->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(m_format.width)), "describe the picture") &&
               check(m_writer->SetInputMediaType(m_video, given.Get(), encoder.Get()), "encode a picture of this size");
    }

    bool describeSound(const GUID& kind, UINT32 bytesPerSecond, ComPtr<IMFMediaType>& type) {
        return check(m_functions.createMediaType(&type), "describe the sound") &&
               check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio), "describe the sound") &&
               check(type->SetGUID(MF_MT_SUBTYPE, kind), "describe the sound") &&
               check(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16), "describe the sound") &&
               check(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kSampleRate), "describe the sound") &&
               check(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, kChannels), "describe the sound") &&
               check(type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bytesPerSecond), "describe the sound");
    }

    bool addSound() {
        constexpr UINT32 kFrame = kChannels * sizeof(std::int16_t);
        ComPtr<IMFMediaType> encoded;
        ComPtr<IMFMediaType> given;
        // 192 kbit/s, the most its encoder has.
        return describeSound(MFAudioFormat_AAC, 24000, encoded) && check(m_writer->AddStream(encoded.Get(), &m_sound), "encode sound") &&
               describeSound(MFAudioFormat_PCM, kSampleRate * kFrame, given) &&
               check(given->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, kFrame), "describe the sound") &&
               check(m_writer->SetInputMediaType(m_sound, given.Get(), nullptr), "encode sound");
    }

    template <typename Fill>
    bool write(DWORD stream, std::size_t size, std::int64_t begin, std::int64_t length, const Fill& fill) {
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFSample> sample;
        BYTE* to = nullptr;
        if (!check(m_functions.createBuffer(static_cast<DWORD>(size), &buffer), "take a frame") ||
            !check(buffer->Lock(&to, nullptr, nullptr), "take a frame")) {
            return false;
        }
        fill(to);
        return check(buffer->Unlock(), "take a frame") && check(buffer->SetCurrentLength(static_cast<DWORD>(size)), "take a frame") &&
               check(m_functions.createSample(&sample), "take a frame") && check(sample->AddBuffer(buffer.Get()), "take a frame") &&
               check(sample->SetSampleTime(begin), "take a frame") && check(sample->SetSampleDuration(length), "take a frame") &&
               check(m_writer->WriteSample(stream, sample.Get()), "write a frame");
    }

    const MediaFoundation& m_functions;
    Format m_format;
    ComPtr<IMFSinkWriter> m_writer;
    DWORD m_video = 0;
    DWORD m_sound = 0;
    std::int64_t m_frames = 0;
    std::int64_t m_samples = 0;
    bool m_com = false;
    bool m_started = false;
};

}  // namespace

std::unique_ptr<Writer> makeSystemWriter(const std::filesystem::path& file, const Format& format, std::string& problem) {
    if (!mediaFoundation().complete()) return nullptr;
    auto writer = std::make_unique<WindowsWriter>(format);
    if (writer->open(file)) return writer;
    problem = writer->problem();
    return nullptr;
}

}  // namespace usdcc::video
