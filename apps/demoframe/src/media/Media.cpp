#include "Media.h"

#include <d3d11_4.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace df {
using Microsoft::WRL::ComPtr;
namespace {

void check(HRESULT hr, const char* operation) {
    if (FAILED(hr)) {
        char code[32]{};
        std::snprintf(code, sizeof(code), " (0x%08lX)", static_cast<unsigned long>(hr));
        throw std::runtime_error(std::string(operation) + code);
    }
}

ComPtr<IMFDXGIDeviceManager> createManager(ID3D11Device* device) {
    // MF transforms can use the immediate context from their own worker threads.
    ComPtr<ID3D11DeviceContext> immediate;
    device->GetImmediateContext(&immediate);
    ComPtr<ID3D11Multithread> sync;
    check(immediate.As(&sync), "Access D3D11 thread protection");
    sync->SetMultithreadProtected(TRUE);
    UINT token{};
    ComPtr<IMFDXGIDeviceManager> manager;
    check(MFCreateDXGIDeviceManager(&token, &manager), "Create DXGI manager");
    check(manager->ResetDevice(device, token), "Register video device");
    return manager;
}

ComPtr<ID3D11Texture2D> bgraTexture(ID3D11Device* device, UINT w, UINT h, bool readback) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.Usage = readback ? D3D11_USAGE_STAGING : D3D11_USAGE_DEFAULT;
    desc.BindFlags = readback ? 0 : D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    desc.CPUAccessFlags = readback ? D3D11_CPU_ACCESS_READ : 0;
    ComPtr<ID3D11Texture2D> texture;
    check(device->CreateTexture2D(&desc, nullptr, &texture), "Allocate BGRA video texture");
    return texture;
}

ComPtr<IMFMediaType> videoType(REFGUID format, UINT w, UINT h, UINT fps) {
    ComPtr<IMFMediaType> type;
    check(MFCreateMediaType(&type), "Create media type");
    check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "Select video");
    check(type->SetGUID(MF_MT_SUBTYPE, format), "Select pixel format");
    check(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, w, h), "Set frame dimensions");
    check(MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, fps, 1), "Set frame rate");
    check(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1), "Set pixel aspect");
    check(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive), "Set progressive video");
    if (format != MFVideoFormat_RGB32) {
        check(type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709), "Set BT.709");
        check(type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235), "Set video range");
    }
    return type;
}

bool hardwareEncoder(IMFSinkWriter* writer, DWORD stream) {
    // Enabling hardware transforms alone does not prove the encoder is hardware.
    ComPtr<IMFSinkWriterEx> extended;
    if (FAILED(writer->QueryInterface(IID_PPV_ARGS(&extended)))) return false;
    for (DWORD i = 0; ; ++i) {
        GUID category{};
        ComPtr<IMFTransform> transform;
        if (FAILED(extended->GetTransformForStream(stream, i, &category, &transform))) return false;
        if (category != MFT_CATEGORY_VIDEO_ENCODER) continue;
        ComPtr<IMFAttributes> attributes;
        UINT32 length{};
        return SUCCEEDED(transform->GetAttributes(&attributes)) &&
               SUCCEEDED(attributes->GetStringLength(MFT_ENUM_HARDWARE_URL_Attribute, &length)) && length;
    }
}

// A separate sample owns each NV12 surface until the asynchronous encoder
// releases it. Reusing an in-flight surface corrupts frames on fast exports.
struct GpuConverter {
    ComPtr<ID3D11VideoDevice> video;
    ComPtr<ID3D11VideoContext> context;
    ComPtr<ID3D11VideoProcessorEnumerator> enumeration;
    ComPtr<ID3D11VideoProcessor> processor;
    ComPtr<IMFVideoSampleAllocatorEx> allocator;
    ComPtr<ID3D11Texture2D> input;
    ComPtr<ID3D11VideoProcessorInputView> view;

    void init(ID3D11Device* device, ID3D11DeviceContext* immediate, IMFDXGIDeviceManager* manager,
              IMFMediaType* type, UINT w, UINT h, UINT fps) {
        check(device->QueryInterface(IID_PPV_ARGS(&video)), "Access video device");
        check(immediate->QueryInterface(IID_PPV_ARGS(&context)), "Access video context");
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc{};
        desc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        desc.InputFrameRate = desc.OutputFrameRate = DXGI_RATIONAL{fps, 1};
        desc.InputWidth = desc.OutputWidth = w;
        desc.InputHeight = desc.OutputHeight = h;
        desc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        check(video->CreateVideoProcessorEnumerator(&desc, &enumeration), "Find video processor");
        check(video->CreateVideoProcessor(enumeration.Get(), 0, &processor), "Create video processor");
        context->VideoProcessorSetStreamAutoProcessingMode(processor.Get(), 0, FALSE);
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE rgb{}, yuv{};
        rgb.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
        yuv.YCbCr_Matrix = 1; // BT.709
        yuv.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        context->VideoProcessorSetStreamColorSpace(processor.Get(), 0, &rgb);
        context->VideoProcessorSetOutputColorSpace(processor.Get(), &yuv);
        input = bgraTexture(device, w, h, false);
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputDesc{};
        inputDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        check(video->CreateVideoProcessorInputView(input.Get(), enumeration.Get(), &inputDesc, &view),
              "Create RGB input view");

        check(MFCreateVideoSampleAllocatorEx(IID_PPV_ARGS(&allocator)), "Create video sample pool");
        check(allocator->SetDirectXManager(manager), "Bind sample pool to video device");
        ComPtr<IMFAttributes> options;
        check(MFCreateAttributes(&options, 1), "Create pool settings");
        check(options->SetUINT32(MF_SA_D3D11_BINDFLAGS, D3D11_BIND_RENDER_TARGET), "Set surface flags");
        check(allocator->InitializeSampleAllocatorEx(3, 16, options.Get(), type), "Allocate NV12 surfaces");
    }

    ComPtr<IMFSample> convert(ID3D11DeviceContext* immediate, ID3D11Texture2D* bgra) {
        ComPtr<IMFSample> sample;
        const ULONGLONG start = GetTickCount64();
        for (;;) {
            const HRESULT hr = allocator->AllocateSample(&sample);
            if (hr == MF_E_SAMPLEALLOCATOR_EMPTY && GetTickCount64() - start < 2000) {
                Sleep(1);
                continue;
            }
            check(hr, "Obtain NV12 surface");
            break;
        }
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFDXGIBuffer> dxgi;
        ComPtr<ID3D11Texture2D> target;
        check(sample->GetBufferByIndex(0, &buffer), "Access NV12 buffer");
        check(buffer.As(&dxgi), "Access DXGI buffer");
        check(dxgi->GetResource(IID_PPV_ARGS(&target)), "Access NV12 texture");
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC desc{};
        desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        ComPtr<ID3D11VideoProcessorOutputView> output;
        check(video->CreateVideoProcessorOutputView(target.Get(), enumeration.Get(), &desc, &output),
              "Create NV12 output view");
        immediate->CopyResource(input.Get(), bgra);
        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable = TRUE;
        stream.pInputSurface = view.Get();
        check(context->VideoProcessorBlt(processor.Get(), output.Get(), 0, 1, &stream), "Convert to NV12");
        DWORD size{};
        check(buffer->GetMaxLength(&size), "Get NV12 size");
        check(buffer->SetCurrentLength(size), "Set NV12 size");
        return sample;
    }
};

} // namespace

struct VideoWriter::State {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    std::wstring path;
    UINT w{}, h{}, rate{}, bitrate{};
    bool draft{}, hardware{};
    int attempt{};
    DWORD stream{};
    LONGLONG frames{};
    ComPtr<ID3D11Texture2D> staging;
    ComPtr<IMFDXGIDeviceManager> manager;
    std::unique_ptr<GpuConverter> converter;
    ComPtr<IMFSinkWriter> writer;

    void configure(bool gpu, bool fragmented) {
        ComPtr<IMFAttributes> options;
        check(MFCreateAttributes(&options, 4), "Create encoder settings");
        check(options->SetGUID(MF_TRANSCODE_CONTAINERTYPE,
                               fragmented ? MFTranscodeContainerType_FMPEG4 : MFTranscodeContainerType_MPEG4),
              "Select MP4 container");
        if (!draft)
            check(options->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE), "Enable offline export");
        auto input = videoType(gpu ? MFVideoFormat_NV12 : MFVideoFormat_RGB32, w, h, rate);
        if (gpu) {
            manager = createManager(device.Get());
            check(options->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, manager.Get()), "Bind encoder GPU");
            check(options->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE), "Enable hardware encoding");
            converter = std::make_unique<GpuConverter>();
            converter->init(device.Get(), context.Get(), manager.Get(), input.Get(), w, h, rate);
        } else {
            staging = bgraTexture(device.Get(), w, h, true);
            check(input->SetUINT32(MF_MT_DEFAULT_STRIDE, w * 4), "Set top-down RGB stride");
        }
        auto output = videoType(MFVideoFormat_H264, w, h, rate);
        check(output->SetUINT32(MF_MT_AVG_BITRATE, bitrate), "Set H.264 bitrate");
        check(MFCreateSinkWriterFromURL(path.c_str(), nullptr, options.Get(), &writer), "Create output MP4");
        check(writer->AddStream(output.Get(), &stream), "Add H.264 video stream");
        check(writer->SetInputMediaType(stream, input.Get(), nullptr), "Configure H.264 encoder");
        check(writer->BeginWriting(), "Start MP4 writer");
        hardware = hardwareEncoder(writer.Get(), stream);
    }

    void start() {
        // Prefer GPU + fragmented MP4 for drafts, then regular MP4. Retry
        // without a DXGI manager for devices without a compatible video engine.
        for (; attempt < 4; ++attempt) {
            const bool fragmented = (attempt % 2 == 0);
            if (fragmented && !draft) continue;
            writer.Reset();
            converter.reset();
            manager.Reset();
            staging.Reset();
            try {
                configure(attempt < 2, fragmented);
                return;
            } catch (const std::runtime_error&) {
                if (attempt == 3) throw;
            }
        }
    }

    ComPtr<IMFSample> readback(ID3D11Texture2D* source) {
        ComPtr<IMFMediaBuffer> buffer;
        check(MFCreateMemoryBuffer(w * h * 4, &buffer), "Allocate RGB buffer");
        context->CopyResource(staging.Get(), source);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Read RGB texture");
        BYTE* bytes{};
        HRESULT hr = buffer->Lock(&bytes, nullptr, nullptr);
        if (SUCCEEDED(hr)) {
            for (UINT y = 0; y < h; ++y)
                std::memcpy(bytes + y * w * 4, static_cast<BYTE*>(mapped.pData) + y * mapped.RowPitch, w * 4);
            hr = buffer->Unlock();
        }
        context->Unmap(staging.Get(), 0);
        check(hr, "Copy RGB video frame");
        check(buffer->SetCurrentLength(w * h * 4), "Set RGB size");
        ComPtr<IMFSample> sample;
        check(MFCreateSample(&sample), "Create RGB sample");
        check(sample->AddBuffer(buffer.Get()), "Attach RGB buffer");
        return sample;
    }

    void push(ID3D11Texture2D* source) {
        auto sample = converter ? converter->convert(context.Get(), source) : readback(source);
        // Derive both endpoints from the frame index to avoid accumulating
        // fractional 100 ns ticks at 30 and 60 fps.
        const LONGLONG time = frames * 10000000LL / rate;
        const LONGLONG end = (frames + 1) * 10000000LL / rate;
        check(sample->SetSampleTime(time), "Set video timestamp");
        check(sample->SetSampleDuration(end - time), "Set frame duration");
        check(writer->WriteSample(stream, sample.Get()), "Write video frame");
        ++frames;
    }
};

VideoWriter::VideoWriter() = default;
VideoWriter::~VideoWriter() = default;

void VideoWriter::open(ID3D11Device* device, const std::wstring& path, int width, int height,
                       int fps, int bitrate, bool draft) {
    if (state_ && state_->writer) throw std::runtime_error("Video writer is already open.");
    if (!device || path.empty() || width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
        width % 2 || height % 2 || fps <= 0 || bitrate <= 0)
        throw std::runtime_error("H.264 requires positive, even frame dimensions and valid video settings.");
    auto s = std::make_unique<State>();
    s->device = device;
    device->GetImmediateContext(&s->context);
    s->path = path;
    s->w = width;
    s->h = height;
    s->rate = fps;
    s->bitrate = bitrate;
    s->draft = draft;
    s->start();
    state_ = std::move(s);
}

void VideoWriter::write(ID3D11Texture2D* safeBgra) {
    if (!state_ || !state_->writer || !safeBgra) throw std::runtime_error("Missing video writer or frame.");
    auto& s = *state_;
    D3D11_TEXTURE2D_DESC desc{};
    safeBgra->GetDesc(&desc);
    ComPtr<ID3D11Device> owner;
    safeBgra->GetDevice(&owner);
    if (desc.Width != s.w || desc.Height != s.h || desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM ||
        desc.ArraySize != 1 || desc.MipLevels != 1 || desc.SampleDesc.Count != 1 || owner.Get() != s.device.Get())
        throw std::runtime_error("Video frame does not match the configured device, dimensions or BGRA format.");
    for (;;) {
        try {
            s.push(safeBgra);
            return;
        } catch (const std::runtime_error&) {
            // Some drivers only negotiate the format on the first sample.
            // Never truncate a recording after a frame has been accepted.
            if (s.frames != 0 || s.attempt == 3) throw;
            ++s.attempt;
            s.start();
        }
    }
}

void VideoWriter::finish() {
    if (!state_ || !state_->writer) return;
    auto& s = *state_;
    const HRESULT hr = s.writer->Finalize();
    s.writer.Reset();
    s.converter.reset();
    s.manager.Reset();
    s.staging.Reset();
    check(hr, "Finalize MP4");
    if (!s.frames) throw std::runtime_error("No video frames were recorded.");
}

bool VideoWriter::hardware() const { return state_ && state_->hardware; }

struct VideoReader::State {
    static constexpr DWORD video = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IMFDXGIDeviceManager> manager;
    ComPtr<IMFSourceReader> reader;
    std::wstring file;
    ComPtr<ID3D11Texture2D> output;
    std::vector<uint32_t> pixels;
    UINT w{}, h{};
    LONG stride{};
    LONGLONG duration{}, frameTicks{166667}, skipBefore{};
    bool ended{}, pending{};

    void readFormat() {
        ComPtr<IMFMediaType> type;
        check(reader->GetCurrentMediaType(video, &type), "Get decoded format");
        GUID format{};
        check(type->GetGUID(MF_MT_SUBTYPE, &format), "Get decoded pixel format");
        if (format != MFVideoFormat_ARGB32 && format != MFVideoFormat_RGB32)
            throw std::runtime_error("Unexpected decoded video format.");
        UINT width{}, height{};
        check(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height), "Get decoded size");
        if (!width || !height || width > 16384 || height > 16384 ||
            (output && (width != w || height != h)))
            throw std::runtime_error("Invalid or changing video dimensions.");
        w = width;
        h = height;
        stride = static_cast<LONG>(MFGetAttributeUINT32(type.Get(), MF_MT_DEFAULT_STRIDE, 0));
        if (!stride) stride = -static_cast<LONG>(w * 4);
        UINT num{}, den{};
        if (SUCCEEDED(MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &num, &den)) && num && den)
            frameTicks = (10000000LL * den + num / 2) / num;
    }

    void configure(const std::wstring& path, bool gpu) {
        file = path;
        ComPtr<IMFAttributes> options;
        check(MFCreateAttributes(&options, 3), "Create decoder settings");
        if (gpu) {
            manager = createManager(device.Get());
            check(options->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, manager.Get()), "Bind decoder GPU");
            check(options->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE), "Enable hardware decoding");
            check(options->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE),
                  "Enable hardware color conversion");
        } else {
            check(options->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE), "Enable RGB conversion");
        }
        check(MFCreateSourceReaderFromURL(path.c_str(), options.Get(), &reader), "Open recorded MP4");
        check(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE),
              "Disable unused streams");
        check(reader->SetStreamSelection(video, TRUE), "Enable video stream");
        ComPtr<IMFMediaType> type;
        check(MFCreateMediaType(&type), "Create decoded media type");
        check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), "Select video stream");
        check(type->SetGUID(MF_MT_SUBTYPE, gpu ? MFVideoFormat_ARGB32 : MFVideoFormat_RGB32), "Select RGB output");
        check(reader->SetCurrentMediaType(video, nullptr, type.Get()), "Configure H.264 decoder");
        readFormat();
        output = bgraTexture(device.Get(), w, h, false);
        PROPVARIANT length{};
        if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE),
                                                       MF_PD_DURATION, &length))
            && length.vt == VT_UI8 && length.uhVal.QuadPart <= INT64_MAX)
            duration = static_cast<LONGLONG>(length.uhVal.QuadPart);
        PropVariantClear(&length);
        // Verify negotiation on an actual frame. It may fail after SetCurrentMediaType.
        pending = decode();
        if (!pending) throw std::runtime_error("Recording has no decodable video frames.");
    }

    void upload(IMFMediaBuffer* buffer) {
        // A negative pitch means scanline zero is at the end of the buffer.
        // Lock2D already returns that first visible row, even for a padded DIB.
        pixels.resize(static_cast<size_t>(w) * h);
        ComPtr<IMF2DBuffer> twoD;
        BYTE* first{};
        LONG pitch = stride;
        if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&twoD)))) {
            check(twoD->Lock2D(&first, &pitch), "Access RGB scanlines");
        } else {
            DWORD size{};
            check(buffer->Lock(&first, nullptr, &size), "Access RGB frame");
            const auto rowSize = pitch < 0 ? -static_cast<int64_t>(pitch) : static_cast<int64_t>(pitch);
            if (rowSize * (h - 1) + w * 4 > size) {
                buffer->Unlock();
                throw std::runtime_error("Truncated RGB frame.");
            }
            if (pitch < 0) first += rowSize * (h - 1);
        }
        const bool valid = pitch >= static_cast<LONG>(w * 4) || pitch <= -static_cast<LONG>(w * 4);
        if (valid) {
            for (UINT y = 0; y < h; ++y) {
                const auto* row = first + static_cast<ptrdiff_t>(y) * pitch;
                auto* dst = pixels.data() + static_cast<size_t>(y) * w;
                std::memcpy(dst, row, w * 4);
                for (UINT x = 0; x < w; ++x) dst[x] |= 0xff000000u;
            }
        }
        check(twoD ? twoD->Unlock2D() : buffer->Unlock(), "Release RGB frame");
        if (!valid) throw std::runtime_error("Invalid RGB stride.");
        context->UpdateSubresource(output.Get(), 0, nullptr, pixels.data(), w * 4, 0);
    }

    void copy(IMFSample* sample) {
        ComPtr<IMFMediaBuffer> buffer;
        check(sample->GetBufferByIndex(0, &buffer), "Access decoded frame");
        ComPtr<IMFDXGIBuffer> dxgi;
        if (FAILED(buffer.As(&dxgi))) {
            upload(buffer.Get());
            return;
        }
        ComPtr<ID3D11Texture2D> source;
        UINT index{};
        check(dxgi->GetResource(IID_PPV_ARGS(&source)), "Access decoded texture");
        check(dxgi->GetSubresourceIndex(&index), "Get decoded surface index");
        D3D11_TEXTURE2D_DESC desc{};
        source->GetDesc(&desc);
        if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM || desc.Width < w || desc.Height < h)
            throw std::runtime_error("Unexpected GPU decoder surface.");
        const D3D11_BOX crop{0, 0, 0, w, h, 1};
        context->CopySubresourceRegion(output.Get(), 0, 0, 0, 0, source.Get(), index, &crop);
    }

    bool decode() {
        while (!ended) {
            DWORD flags{};
            LONGLONG time{};
            ComPtr<IMFSample> sample;
            check(reader->ReadSample(video, 0, nullptr, &flags, &time, &sample), "Decode video frame");
            if (flags & MF_SOURCE_READERF_ERROR) throw std::runtime_error("Video decoder reported an error.");
            ended = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) readFormat();
            if (!sample || time < skipBefore) continue;
            skipBefore = 0;
            copy(sample.Get());
            return true;
        }
        return false;
    }
};

VideoReader::VideoReader() = default;
VideoReader::~VideoReader() = default;

void VideoReader::open(ID3D11Device* device, const std::wstring& path) {
    if (!device || path.empty()) throw std::runtime_error("Missing video device or recording path.");
    state_.reset();
    for (bool gpu : {true, false}) {
        auto s = std::make_unique<State>();
        s->device = device;
        device->GetImmediateContext(&s->context);
        try {
            s->configure(path, gpu);
            state_ = std::move(s);
            return;
        } catch (const std::runtime_error&) {
            if (!gpu) throw;
        }
    }
}

void VideoReader::seek(int64_t us) {
    if (!state_) throw std::runtime_error("No video is open.");
    auto& s = *state_;
    const auto last = s.duration > 0 ? (std::max)(0LL, s.duration - s.frameTicks) : INT64_MAX;
    const auto target = (std::clamp)(us, int64_t{0}, int64_t{INT64_MAX / 10}) * 10;
    PROPVARIANT position{};
    position.vt = VT_I8;
    position.hVal.QuadPart = (std::min)(target, last);
    // MF typically starts on an earlier key frame. Select the nearest CFR frame.
    const auto threshold = (std::max)(0LL, position.hVal.QuadPart - s.frameTicks / 2);
    if (FAILED(s.reader->SetCurrentPosition(GUID_NULL, position))) {
        // An interrupted fragmented recording may still decode sequentially
        // without a seek index. Reopen and advance from the first frame.
        auto device = s.device;
        auto path = s.file;
        open(device.Get(), path);
        state_->skipBefore = threshold;
        state_->pending = threshold == 0;
        return;
    }
    s.skipBefore = threshold;
    s.ended = s.pending = false;
}

bool VideoReader::next(ComPtr<ID3D11Texture2D>& bgra) {
    if (!state_) throw std::runtime_error("No video is open.");
    auto& s = *state_;
    if (!s.pending && !s.decode()) {
        bgra.Reset();
        return false;
    }
    s.pending = false;
    bgra = s.output;
    return true;
}

int64_t VideoReader::durationUs() const { return state_ ? state_->duration / 10 : 0; }
int VideoReader::width() const { return state_ ? static_cast<int>(state_->w) : 0; }
int VideoReader::height() const { return state_ ? static_cast<int>(state_->h) : 0; }

} // namespace df
