#pragma once

#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <memory>
#include <string>

namespace df {

// The caller owns COM, Media Foundation and the D3D11 device. Use these
// objects serially on the thread that owns the immediate context.
class VideoWriter {
public:
    VideoWriter();
    ~VideoWriter();
    VideoWriter(const VideoWriter&) = delete;
    VideoWriter& operator=(const VideoWriter&) = delete;

    // The path must be a disposable output file, never the original recording.
    void open(ID3D11Device* device, const std::wstring& path, int width, int height,
              int fps, int bitrate, bool draft);
    void write(ID3D11Texture2D* safeBgra);
    void finish();
    bool hardware() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

class VideoReader {
public:
    VideoReader();
    ~VideoReader();
    VideoReader(const VideoReader&) = delete;
    VideoReader& operator=(const VideoReader&) = delete;

    void open(ID3D11Device* device, const std::wstring& path);
    void seek(int64_t us);
    int64_t durationUs() const; // Zero for a draft with no readable duration.
    // The SRV-compatible texture is reusable until the next call to next().
    bool next(Microsoft::WRL::ComPtr<ID3D11Texture2D>& bgra);
    int width() const;
    int height() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace df
