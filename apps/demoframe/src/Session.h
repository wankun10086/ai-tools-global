#pragma once
#include "Model.h"
#include "media/Media.h"
#include "render/Renderer.h"
#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>

namespace df {
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
int64_t clockUs();
ComPtr<ID3D11Device> graphics();
void check(HRESULT result, const char* operation);
std::wstring explain(const std::exception& e);

struct Session {
    fs::path dir;
    int width{}, height{}, fps = 60;
    int64_t frames{};
    std::vector<Pointer> events;
    std::vector<Mask> masks;
    std::ofstream track;
    std::unique_ptr<VideoWriter> writer;
    fs::path movie() const { return dir / L"recording.mp4"; }
    static fs::path root();
    static std::vector<fs::path> list();
    void begin(ID3D11Device*, int w, int h, int rate, const std::vector<Mask>& regions);
    void pointer(Pointer point);
    void append(ID3D11Texture2D* safe);
    void finish();
    void discard();
    void restore(const fs::path& path, ID3D11Device* device);
    void saveInfo() const;
    int64_t timeAt(int64_t index) const { return index * 1000000LL / fps; }
};

struct ExportJob {
    std::atomic<int> progress{};
    std::atomic<bool> cancel{}, done{};
    std::wstring error;
    void run(const Session& session, const Style& style, const fs::path& path) noexcept;
};

bool benchmark(ID3D11Device* device, int fps);
int verify(const fs::path& output);
}
