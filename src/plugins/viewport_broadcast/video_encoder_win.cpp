// H.264 on Windows: a Media Foundation encoder transform (docs/VIEWPORT_BROADCAST.md §11.9).
// Part of Windows: nothing to ship, no licence of ours. The synchronous ones only, which is
// Microsoft's own encoder on the processor; the GPUs' (NVENC, AMF, Quick Sync) are
// asynchronous transforms, not used yet (§11.9 says what that needs).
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

class MediaFoundationEncoder : public VideoEncoder {
public:
    explicit MediaFoundationEncoder(const Options& options) : m_options(options) {}
    ~MediaFoundationEncoder() override { stop(); }

    QString name() const override { return QStringLiteral("Media Foundation"); }

    bool start(QSize size, QString* why) {
        stop();
        ensureCom();
        if (!startMediaFoundation()) {
            if (why) *why = QStringLiteral("Media Foundation didn't start");
            return false;
        }
        MFT_REGISTER_TYPE_INFO input{MFMediaType_Video, MFVideoFormat_NV12};
        MFT_REGISTER_TYPE_INFO output{MFMediaType_Video, MFVideoFormat_H264};
        IMFActivate** activates = nullptr;
        UINT32 count = 0;
        HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER,
                               MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER, &input,
                               &output, &activates, &count);
        if (SUCCEEDED(hr) && count > 0) {
            hr = activates[0]->ActivateObject(IID_PPV_ARGS(&m_transform));
        }
        for (UINT32 i = 0; i < count; ++i) activates[i]->Release();
        CoTaskMemFree(activates);
        if (FAILED(hr) || !m_transform) {
            if (why) *why = QStringLiteral("No H.264 encoder in Media Foundation (0x%1)").arg(quint32(hr), 8, 16, QLatin1Char('0'));
            m_transform.Reset();
            return false;
        }

        // The output's type first: the H.264 encoder takes its input's after it.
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
        hr = m_transform->SetOutputType(0, out.Get(), 0);
        ComPtr<IMFMediaType> in;
        MFCreateMediaType(&in);
        in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        MFSetAttributeSize(in.Get(), MF_MT_FRAME_SIZE, UINT32(size.width()), UINT32(size.height()));
        MFSetAttributeRatio(in.Get(), MF_MT_FRAME_RATE, UINT32(m_options.framesPerSecond), 1);
        MFSetAttributeRatio(in.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        in->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        if (SUCCEEDED(hr)) hr = m_transform->SetInputType(0, in.Get(), 0);
        if (FAILED(hr)) {
            if (why) *why = QStringLiteral("The H.264 encoder didn't take the picture's format (0x%1)").arg(quint32(hr), 8, 16, QLatin1Char('0'));
            m_transform.Reset();
            return false;
        }
        // Live: low latency (an output for each input), no B-frames, a key frame now and then.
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
        }
        m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        ComPtr<IMFMediaType> current;
        if (SUCCEEDED(m_transform->GetOutputCurrentType(0, &current))) {
            UINT32 length = 0;
            if (SUCCEEDED(current->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &length)) && length > 0) {
                m_parameterSets.resize(length);
                current->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, reinterpret_cast<UINT8*>(m_parameterSets.data()), length,
                                 nullptr);
            }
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

        Frame frame;
        frame.size = m_size;
        for (;;) {
            MFT_OUTPUT_STREAM_INFO info{};
            if (FAILED(m_transform->GetOutputStreamInfo(0, &info))) return std::nullopt;
            const bool provides = info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES);
            ComPtr<IMFSample> outSample;
            if (!provides) {
                ComPtr<IMFMediaBuffer> outBuffer;
                MFCreateMemoryBuffer(std::max<DWORD>(info.cbSize, bytes), &outBuffer);
                MFCreateSample(&outSample);
                outSample->AddBuffer(outBuffer.Get());
            }
            MFT_OUTPUT_DATA_BUFFER out{};
            out.pSample = outSample.Get();
            DWORD status = 0;
            const HRESULT hr = m_transform->ProcessOutput(0, 1, &out, &status);
            if (out.pEvents) out.pEvents->Release();
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) break;
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
                // The encoder chose its output's details: take them, and ask again.
                ComPtr<IMFMediaType> type;
                if (SUCCEEDED(m_transform->GetOutputAvailableType(0, 0, &type))) m_transform->SetOutputType(0, type.Get(), 0);
                continue;
            }
            if (FAILED(hr)) return std::nullopt;
            IMFSample* produced = out.pSample;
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
        }
        // A key frame carries its parameter sets, as the page's decoder needs them in band.
        if (frame.key && codecOf(frame.annexB).isEmpty() && !m_parameterSets.isEmpty()) {
            frame.annexB.prepend(m_parameterSets);
        }
        if (frame.key) frame.codec = codecOf(frame.annexB);
        return frame;  // Empty when the encoder holds this one back: nothing to send yet
    }

private:
    void stop() {
        if (m_transform) {
            m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        m_codec.Reset();
        m_transform.Reset();
        m_parameterSets.clear();
    }

    Options m_options;
    ComPtr<IMFTransform> m_transform;
    ComPtr<ICodecAPI> m_codec;
    QByteArray m_parameterSets;
    QSize m_size;
};

}  // namespace

std::unique_ptr<VideoEncoder> VideoEncoder::create(const Options& options, QString* why) {
    auto encoder = std::make_unique<MediaFoundationEncoder>(options);
    if (!encoder->start(QSize(320, 240), why)) return nullptr;
    return encoder;
}

bool VideoEncoder::isAvailable() { return true; }

}  // namespace usdcc::broadcast
