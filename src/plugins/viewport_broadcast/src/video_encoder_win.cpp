// H.264 on Windows: a Media Foundation encoder transform (docs/done/VIEWPORT_BROADCAST.md §11.9).
// Part of Windows and the GPU drivers: nothing to ship, no licence of ours.
//
// The GPU's own encoder first (NVENC, AMF, Quick Sync: hardware transforms, which are
// asynchronous: they say when they take input and when output is ready, as events, which
// encode() waits for), then Microsoft's software encoder (synchronous). Input is NV12 in
// system memory, made here from the picture, which every one of them takes.
#include "video_encoder.h"

#include <QtGlobal>

// WIN32_LEAN_AND_MEAN is on for the whole build: the COM and OLE headers are named here.
#include <objbase.h>
#include <oleauto.h>
#include <strmif.h>  // ICodecAPI

#include <codecapi.h>  // Its CODECAPI_* GUIDs are __uuidof(), nothing to link
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <mutex>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace usdcc::broadcast {

namespace {

// Media Foundation, started once for the process and left running.
bool startMediaFoundation() {
    static std::once_flag once;
    static bool started = false;
    std::call_once(once, [] { started = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)); });
    return started;
}

// COM on the calling thread: the broadcast's worker threads use the transform in turn.
void ensureCom() {
    thread_local bool done = false;
    if (!done) {
        const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        done = SUCCEEDED(result) || result == RPC_E_CHANGED_MODE;
    }
}

quint8 clamp8(int value) { return quint8(std::clamp(value, 0, 255)); }

// RGB32 to NV12 (a Y plane, then U and V interleaved at half size), BT.709, video range.
void toNv12(const QImage& rgb, uchar* out) {
    const int width = rgb.width();
    const int height = rgb.height();
    uchar* luma = out;
    uchar* chroma = out + size_t(width) * height;
    for (int y = 0; y < height; ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(rgb.constScanLine(y));
        for (int x = 0; x < width; ++x) {
            const int r = qRed(line[x]), g = qGreen(line[x]), b = qBlue(line[x]);
            luma[size_t(y) * width + x] = clamp8(((47 * r + 157 * g + 16 * b + 128) >> 8) + 16);
        }
    }
    for (int y = 0; y < height; y += 2) {
        const auto* top = reinterpret_cast<const QRgb*>(rgb.constScanLine(y));
        const auto* bottom = reinterpret_cast<const QRgb*>(rgb.constScanLine(y + 1));
        for (int x = 0; x < width; x += 2) {
            const int r = (qRed(top[x]) + qRed(top[x + 1]) + qRed(bottom[x]) + qRed(bottom[x + 1])) / 4;
            const int g = (qGreen(top[x]) + qGreen(top[x + 1]) + qGreen(bottom[x]) + qGreen(bottom[x + 1])) / 4;
            const int b = (qBlue(top[x]) + qBlue(top[x + 1]) + qBlue(bottom[x]) + qBlue(bottom[x + 1])) / 4;
            uchar* uv = chroma + size_t(y / 2) * width + x;
            uv[0] = clamp8(((-26 * r - 87 * g + 112 * b + 128) >> 8) + 128);
            uv[1] = clamp8(((112 * r - 102 * g - 10 * b + 128) >> 8) + 128);
        }
    }
}

QString hex(HRESULT hr) { return QStringLiteral("0x%1").arg(quint32(hr), 8, 16, QLatin1Char('0')); }

class MediaFoundationEncoder : public VideoEncoder {
public:
    MediaFoundationEncoder(const Options& options, bool hardware) : m_options(options), m_hardware(hardware) {}
    ~MediaFoundationEncoder() override { stop(); }

    QString name() const override {
        return m_name.isEmpty() ? QStringLiteral("Media Foundation") : QStringLiteral("Media Foundation: %1").arg(m_name);
    }

    // The first encoder of the kind asked for that takes this size, NV12 in and H.264 out.
    bool start(QSize size, QString* why) {
        stop();
        ensureCom();
        if (!startMediaFoundation()) {
            if (why) *why = QStringLiteral("Media Foundation didn't start");
            return false;
        }
        MFT_REGISTER_TYPE_INFO input{MFMediaType_Video, MFVideoFormat_NV12};
        MFT_REGISTER_TYPE_INFO output{MFMediaType_Video, MFVideoFormat_H264};
        const UINT32 flags = (m_hardware ? MFT_ENUM_FLAG_HARDWARE : MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT) |
                             MFT_ENUM_FLAG_SORTANDFILTER;
        IMFActivate** activates = nullptr;
        UINT32 count = 0;
        HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flags, &input, &output, &activates, &count);
        QStringList tried;
        bool started = false;
        for (UINT32 i = 0; SUCCEEDED(hr) && i < count && !started; ++i) {
            QString name;
            LPWSTR friendly = nullptr;
            UINT32 length = 0;
            if (SUCCEEDED(activates[i]->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &friendly, &length))) {
                name = QString::fromWCharArray(friendly, int(length));
                CoTaskMemFree(friendly);
            }
            QString reason;
            started = SUCCEEDED(activates[i]->ActivateObject(IID_PPV_ARGS(&m_transform))) && open(size, &reason);
            if (started) {
                m_name = name;
            } else {
                tried.append(QStringLiteral("%1: %2").arg(name.isEmpty() ? QStringLiteral("?") : name, reason));
                activates[i]->ShutdownObject();
                closeTransform();
            }
        }
        for (UINT32 i = 0; i < count; ++i) activates[i]->Release();
        CoTaskMemFree(activates);
        if (!started) {
            if (why) {
                *why = count == 0 ? QStringLiteral("No %1 H.264 encoder in Media Foundation (%2)")
                                        .arg(m_hardware ? QStringLiteral("GPU") : QStringLiteral("software"), hex(hr))
                                  : QStringLiteral("No H.264 encoder took the picture: %1").arg(tried.join(QStringLiteral("; ")));
            }
            return false;
        }
        m_size = size;
        return true;
    }

    std::optional<Frame> encode(const QImage& image, qint64 timestampUs, bool key) override {
        if (image.isNull() || (image.width() & 1) || (image.height() & 1)) return std::nullopt;
        ensureCom();
        if (!m_transform || image.size() != m_size) {
            if (!start(image.size(), nullptr)) return std::nullopt;
            key = true;
        }
        if (m_async) {
            // What it finished meanwhile, then room for this picture.
            if (!pump(0, Until::Nothing)) return std::nullopt;
            if (m_needInput == 0 && !pump(kInputWaitMs, Until::Input)) return std::nullopt;
            if (m_needInput == 0) return std::nullopt;  // It stopped asking for input: stuck
        }
        if (key && m_codec) {
            VARIANT value;
            VariantInit(&value);
            value.vt = VT_UI4;
            value.ulVal = 1;
            m_codec->SetValue(&CODECAPI_AVEncVideoForceKeyFrame, &value);
        }
        const QImage rgb = image.convertToFormat(QImage::Format_RGB32);
        const DWORD bytes = DWORD(size_t(rgb.width()) * rgb.height() * 3 / 2);
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFSample> sample;
        if (FAILED(MFCreateMemoryBuffer(bytes, &buffer)) || FAILED(MFCreateSample(&sample))) return std::nullopt;
        BYTE* data = nullptr;
        if (FAILED(buffer->Lock(&data, nullptr, nullptr))) return std::nullopt;
        toNv12(rgb, data);
        buffer->Unlock();
        buffer->SetCurrentLength(bytes);
        sample->AddBuffer(buffer.Get());
        sample->SetSampleTime(timestampUs * 10);  // In 100 ns
        sample->SetSampleDuration(10'000'000 / std::max(1, m_options.framesPerSecond));
        if (FAILED(m_transform->ProcessInput(0, sample.Get(), 0))) return std::nullopt;

        if (m_async) {
            --m_needInput;
            // A GPU encoder takes a few milliseconds; one that holds the frame longer gives
            // it with a later one.
            if (!pump(kOutputWaitMs, Until::Output)) return std::nullopt;
        } else {
            for (;;) {
                const std::optional<bool> more = takeOutput();
                if (!more) return std::nullopt;
                if (!*more) break;
            }
        }
        if (m_ready.empty()) {
            Frame held;  // Nothing to send yet
            held.size = m_size;
            return held;
        }
        Frame frame = std::move(m_ready.front());
        m_ready.pop_front();
        return frame;
    }

private:
    static constexpr int kInputWaitMs = 1000;
    static constexpr int kOutputWaitMs = 100;
    enum class Until {
        Nothing,
        Input,
        Output
    };

    // Types and settings on a transform just made: false (and why) when it won't take them.
    bool open(QSize size, QString* why) {
        ComPtr<IMFAttributes> attributes;
        UINT32 async = 0;
        if (SUCCEEDED(m_transform->GetAttributes(&attributes)) && attributes) {
            if (SUCCEEDED(attributes->GetUINT32(MF_TRANSFORM_ASYNC, &async)) && async) {
                // An asynchronous transform must be unlocked before it is used.
                if (FAILED(attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE))) {
                    *why = QStringLiteral("it couldn't be unlocked");
                    return false;
                }
            }
            attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
        }
        m_async = async != 0;
        if (m_async && FAILED(m_transform.As(&m_events))) {
            *why = QStringLiteral("it is asynchronous and has no events");
            return false;
        }

        // The output's type first: an H.264 encoder takes its input's after it.
        ComPtr<IMFMediaType> out;
        MFCreateMediaType(&out);
        out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        out->SetUINT32(MF_MT_AVG_BITRATE, UINT32(bitsFor(m_options, size)));
        MFSetAttributeSize(out.Get(), MF_MT_FRAME_SIZE, UINT32(size.width()), UINT32(size.height()));
        MFSetAttributeRatio(out.Get(), MF_MT_FRAME_RATE, UINT32(m_options.framesPerSecond), 1);
        MFSetAttributeRatio(out.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        out->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
        out->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        HRESULT hr = m_transform->SetOutputType(0, out.Get(), 0);
        if (FAILED(hr)) {
            *why = QStringLiteral("not H.264 Main at %1×%2 (%3)").arg(size.width()).arg(size.height()).arg(hex(hr));
            return false;
        }
        // The input: its own NV12 type where it offers one (GPU encoders want theirs), at this size.
        ComPtr<IMFMediaType> in;
        for (DWORD i = 0; !in; ++i) {
            ComPtr<IMFMediaType> offered;
            if (FAILED(m_transform->GetInputAvailableType(0, i, &offered))) break;
            GUID subtype{};
            if (SUCCEEDED(offered->GetGUID(MF_MT_SUBTYPE, &subtype)) && subtype == MFVideoFormat_NV12) in = offered;
        }
        if (!in) {
            MFCreateMediaType(&in);
            in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        }
        MFSetAttributeSize(in.Get(), MF_MT_FRAME_SIZE, UINT32(size.width()), UINT32(size.height()));
        MFSetAttributeRatio(in.Get(), MF_MT_FRAME_RATE, UINT32(m_options.framesPerSecond), 1);
        MFSetAttributeRatio(in.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        in->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        hr = m_transform->SetInputType(0, in.Get(), 0);
        if (FAILED(hr)) {
            *why = QStringLiteral("no NV12 input at %1×%2 (%3)").arg(size.width()).arg(size.height()).arg(hex(hr));
            return false;
        }
        // Live: low latency (an output for each input), no B-frames, a steady rate, a key
        // frame now and then. A setting one doesn't have is left to it.
        m_transform.As(&m_codec);
        if (m_codec) {
            VARIANT value;
            VariantInit(&value);
            value.vt = VT_BOOL;
            value.boolVal = VARIANT_TRUE;
            m_codec->SetValue(&CODECAPI_AVLowLatencyMode, &value);
            value.vt = VT_UI4;
            value.ulVal = 0;
            m_codec->SetValue(&CODECAPI_AVEncMPVDefaultBPictureCount, &value);
            value.ulVal = UINT32(m_options.framesPerSecond * m_options.keyEverySeconds);
            m_codec->SetValue(&CODECAPI_AVEncMPVGOPSize, &value);
            value.ulVal = eAVEncCommonRateControlMode_CBR;
            m_codec->SetValue(&CODECAPI_AVEncCommonRateControlMode, &value);
            value.ulVal = UINT32(bitsFor(m_options, size));
            m_codec->SetValue(&CODECAPI_AVEncCommonMeanBitRate, &value);
        }
        hr = m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        if (SUCCEEDED(hr)) hr = m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        if (FAILED(hr)) {
            *why = QStringLiteral("it didn't start streaming (%1)").arg(hex(hr));
            return false;
        }
        readParameterSets();
        return true;
    }

    void readParameterSets() {
        ComPtr<IMFMediaType> current;
        m_parameterSets.clear();
        if (SUCCEEDED(m_transform->GetOutputCurrentType(0, &current))) {
            UINT32 length = 0;
            if (SUCCEEDED(current->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &length)) && length > 0) {
                m_parameterSets.resize(length);
                current->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, reinterpret_cast<UINT8*>(m_parameterSets.data()), length,
                                 nullptr);
            }
        }
    }

    // An asynchronous transform's events, as they come, until the condition holds or `waitMs`
    // ran out: it asks for input (counted), has output (taken), or failed (false).
    bool pump(int waitMs, Until until) {
        const ULONGLONG end = GetTickCount64() + ULONGLONG(waitMs);
        for (;;) {
            if ((until == Until::Input && m_needInput > 0) || (until == Until::Output && !m_ready.empty())) return true;
            ComPtr<IMFMediaEvent> event;
            const HRESULT hr = m_events->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event);
            if (hr == MF_E_NO_EVENTS_AVAILABLE) {
                if (until == Until::Nothing || GetTickCount64() >= end) return true;
                Sleep(1);
                continue;
            }
            if (FAILED(hr)) return false;
            MediaEventType type = MEUnknown;
            HRESULT status = S_OK;
            event->GetType(&type);
            event->GetStatus(&status);
            if (FAILED(status) || type == MEError) return false;
            if (type == METransformNeedInput) {
                ++m_needInput;
            } else if (type == METransformHaveOutput) {
                if (!takeOutput()) return false;
            }
        }
    }

    // One ProcessOutput: an access unit into m_ready. True when there was one, false when it
    // needs more input, nullopt when it failed.
    std::optional<bool> takeOutput() {
        for (;;) {
            MFT_OUTPUT_STREAM_INFO info{};
            if (FAILED(m_transform->GetOutputStreamInfo(0, &info))) return std::nullopt;
            const bool provides = info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES);
            ComPtr<IMFSample> outSample;
            if (!provides) {
                ComPtr<IMFMediaBuffer> outBuffer;
                const DWORD size = std::max<DWORD>(info.cbSize, DWORD(m_size.width() * m_size.height() * 3 / 2));
                if (FAILED(MFCreateMemoryBuffer(size, &outBuffer)) || FAILED(MFCreateSample(&outSample))) return std::nullopt;
                outSample->AddBuffer(outBuffer.Get());
            }
            MFT_OUTPUT_DATA_BUFFER out{};
            out.pSample = outSample.Get();
            DWORD status = 0;
            const HRESULT hr = m_transform->ProcessOutput(0, 1, &out, &status);
            if (out.pEvents) out.pEvents->Release();
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return false;
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
                // The encoder chose its output's details: take them, and ask again.
                ComPtr<IMFMediaType> type;
                if (FAILED(m_transform->GetOutputAvailableType(0, 0, &type)) ||
                    FAILED(m_transform->SetOutputType(0, type.Get(), 0))) {
                    return std::nullopt;
                }
                readParameterSets();
                continue;
            }
            if (FAILED(hr)) return std::nullopt;
            IMFSample* produced = out.pSample;
            Frame frame;
            frame.size = m_size;
            ComPtr<IMFMediaBuffer> contiguous;
            if (produced && SUCCEEDED(produced->ConvertToContiguousBuffer(&contiguous))) {
                BYTE* bits = nullptr;
                DWORD length = 0;
                if (SUCCEEDED(contiguous->Lock(&bits, nullptr, &length))) {
                    frame.annexB.append(reinterpret_cast<const char*>(bits), qsizetype(length));
                    contiguous->Unlock();
                }
                UINT32 clean = 0;
                if (SUCCEEDED(produced->GetUINT32(MFSampleExtension_CleanPoint, &clean)) && clean) frame.key = true;
            }
            if (provides && produced) produced->Release();
            if (frame.annexB.isEmpty()) return true;
            // A key frame carries its parameter sets, as the page's decoder needs them in band.
            if (frame.key && codecOf(frame.annexB).isEmpty() && !m_parameterSets.isEmpty()) {
                frame.annexB.prepend(m_parameterSets);
            }
            if (frame.key) frame.codec = codecOf(frame.annexB);
            m_ready.push_back(std::move(frame));
            return true;
        }
    }

    void closeTransform() {
        m_events.Reset();
        m_codec.Reset();
        m_transform.Reset();
        m_parameterSets.clear();
        m_ready.clear();
        m_needInput = 0;
        m_async = false;
    }

    void stop() {
        if (m_transform) {
            m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
            if (m_async) m_transform->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
            // An asynchronous transform holds a reference to its own event queue: shut it down.
            ComPtr<IMFShutdown> shutdown;
            if (SUCCEEDED(m_transform.As(&shutdown))) shutdown->Shutdown();
        }
        closeTransform();
    }

    Options m_options;
    bool m_hardware;
    QString m_name;  // The transform's friendly name: "NVIDIA H.264 Encoder MFT"
    ComPtr<IMFTransform> m_transform;
    ComPtr<ICodecAPI> m_codec;
    ComPtr<IMFMediaEventGenerator> m_events;  // An asynchronous (GPU) transform's
    bool m_async = false;
    int m_needInput = 0;  // Input it asked for and didn't get yet
    std::deque<Frame> m_ready;  // Access units out, one a frame, in order
    QByteArray m_parameterSets;
    QSize m_size;
};

}  // namespace

std::unique_ptr<VideoEncoder> VideoEncoder::create(const Options& options, QString* why) {
    // The GPU's, then the processor's. Tried at a small size, so a machine where neither
    // starts says so now.
    QString gpu;
    if (options.hardware) {
        auto encoder = std::make_unique<MediaFoundationEncoder>(options, true);
        if (encoder->start(QSize(320, 240), &gpu)) return encoder;
    }
    auto encoder = std::make_unique<MediaFoundationEncoder>(options, false);
    QString software;
    if (encoder->start(QSize(320, 240), &software)) return encoder;
    if (why) *why = gpu.isEmpty() ? software : gpu + QStringLiteral("; ") + software;
    return nullptr;
}

bool VideoEncoder::isAvailable() { return true; }

}  // namespace usdcc::broadcast
