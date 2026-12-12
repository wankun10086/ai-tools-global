#include "Session.h"

#include <d3d11_4.h>
#include <shlobj.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <utility>

namespace df {
namespace {
constexpr int recordingRate = 32'000'000;
constexpr int exportRate = 16'000'000;
constexpr uintmax_t reserve = 256ULL * 1024 * 1024;

std::wstring uniqueName() {
    GUID id{};
    check(CoCreateGuid(&id), "Generate file ID");
    wchar_t text[40]{};
    if (!StringFromGUID2(id, text, 40)) throw std::runtime_error("Cannot format file ID.");
    return text;
}

void spaceFor(const fs::path& folder, uintmax_t extra = 0) {
    if (fs::space(folder).available < reserve + extra)
        throw std::runtime_error("Low disk space. Free some storage and leave at least 256 MB available.");
}

bool ordinary(const fs::path& path, bool folder = false) {
    const auto attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_REPARSE_POINT) &&
           bool(attr & FILE_ATTRIBUTE_DIRECTORY) == folder;
}

bool validDirectory(const fs::path& path, const fs::path& base) {
    const auto name = path.filename().wstring();
    GUID id{};
    return path.parent_path() == base && name.size() == 38 && name.front() == L'{' &&
           name.back() == L'}' && SUCCEEDED(IIDFromString(name.c_str(), &id)) && ordinary(path, true);
}

// Only move files in the same directory. Never remove the destination first.
void publish(const fs::path& temporary, const fs::path& file) {
    if (!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        check(HRESULT_FROM_WIN32(GetLastError()), "Save completed file");
}

struct Temporary {
    fs::path path;
    explicit Temporary(const fs::path& directory)
        : path(directory / (uniqueName() + L".partial.mp4")) {
        const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) check(HRESULT_FROM_WIN32(GetLastError()), "Reserve temporary video");
        CloseHandle(file);
    }
    ~Temporary() { if (!path.empty()) DeleteFileW(path.c_str()); }
};

Pointer filtered(Pointer p, const std::vector<Mask>& masks) {
    const Pointer hidden{p.us, 0, 0, -1};
    if (p.buttons < 0 || p.buttons > 2 || !(p.x >= 0 && p.x <= 1 && p.y >= 0 && p.y <= 1))
        return hidden;
    for (const auto& m : masks)
        if (p.x >= m.x && p.x <= m.x + m.w && p.y >= m.y && p.y <= m.y + m.h) return hidden;
    return p;
}

// Store only the four fields, without the trailing padding of the native struct.
void writePoint(std::ostream& file, const Pointer& p) {
    file.write(reinterpret_cast<const char*>(&p.us), sizeof(p.us));
    file.write(reinterpret_cast<const char*>(&p.x), sizeof(p.x));
    file.write(reinterpret_cast<const char*>(&p.y), sizeof(p.y));
    file.write(reinterpret_cast<const char*>(&p.buttons), sizeof(p.buttons));
}

bool readPoint(std::istream& file, Pointer& p) {
    file.read(reinterpret_cast<char*>(&p.us), sizeof(p.us));
    file.read(reinterpret_cast<char*>(&p.x), sizeof(p.x));
    file.read(reinterpret_cast<char*>(&p.y), sizeof(p.y));
    file.read(reinterpret_cast<char*>(&p.buttons), sizeof(p.buttons));
    return bool(file);
}
} // namespace

void check(HRESULT result, const char* operation) {
    if (SUCCEEDED(result)) return;
    char code[32]{};
    std::snprintf(code, sizeof(code), " (0x%08lX)", static_cast<unsigned long>(result));
    throw std::runtime_error(std::string(operation) + code);
}

std::wstring explain(const std::exception& e) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, e.what(), -1, nullptr, 0);
    if (n <= 1) return L"Cannot complete this operation.";
    std::wstring result(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, e.what(), -1, result.data(), n);
    result.resize(result.size() - 1);
    return result;
}

int64_t clockUs() {
    static const auto frequency = [] {
        LARGE_INTEGER value{};
        QueryPerformanceFrequency(&value);
        return value.QuadPart;
    }();
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return (counter.QuadPart / frequency) * 1000000LL +
           (counter.QuadPart % frequency) * 1000000LL / frequency;
}

ComPtr<ID3D11Device> graphics() {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> immediate;
    constexpr D3D_FEATURE_LEVEL feature = D3D_FEATURE_LEVEL_11_0;
    auto create = [&](D3D_DRIVER_TYPE driver, UINT flags) {
        return D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | flags,
                                 &feature, 1, D3D11_SDK_VERSION, &device, nullptr, &immediate);
    };
    if (FAILED(create(D3D_DRIVER_TYPE_HARDWARE, D3D11_CREATE_DEVICE_VIDEO_SUPPORT)) &&
        FAILED(create(D3D_DRIVER_TYPE_HARDWARE, 0)))
        check(create(D3D_DRIVER_TYPE_WARP, 0), "Create Direct3D 11 device");
    ComPtr<ID3D11Multithread> guard;
    check(immediate.As(&guard), "Enable D3D11 thread protection");
    guard->SetMultithreadProtected(TRUE);
    return device;
}

fs::path Session::root() {
    PWSTR local{};
    check(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local), "Find local app data");
    fs::path base(local);
    CoTaskMemFree(local);
    base /= L"DemoFrame";
    base /= L"Sessions";
    fs::create_directories(base);
    return base;
}

std::vector<fs::path> Session::list() {
    const auto base = root();
    std::vector<std::pair<fs::file_time_type, fs::path>> entries;
    for (const auto& item : fs::directory_iterator(base, fs::directory_options::skip_permission_denied)) {
        const auto& p = item.path();
        if (!validDirectory(p, base) || !ordinary(p / L"session.json") || !ordinary(p / L"recording.mp4"))
            continue;
        std::error_code ec;
        const auto time = fs::last_write_time(p / L"recording.mp4", ec);
        if (!ec) entries.emplace_back(time, p);
    }
    std::sort(entries.rbegin(), entries.rend());
    std::vector<fs::path> paths;
    for (const auto& item : entries) paths.push_back(item.second);
    return paths;
}

void Session::saveInfo() const {
    if (!validDirectory(dir, root())) throw std::runtime_error("Invalid recording directory.");
    const auto temp = dir / L"session.json.tmp";
    if (fs::exists(temp)) throw std::runtime_error("Unexpected draft metadata file.");
    std::ofstream info(temp, std::ios::binary);
    info.imbue(std::locale::classic());
    info << std::setprecision(9)
         << "{\"version\":1,\"width\":" << width << ",\"height\":" << height
         << ",\"fps\":" << fps << ",\"frames\":" << frames << ",\"masks\":[";
    for (size_t i = 0; i < masks.size(); ++i) {
        const auto& m = masks[i];
        if (i) info << ',';
        info << '[' << m.x << ',' << m.y << ',' << m.w << ',' << m.h << ',' << int(m.blur) << ']';
    }
    info << "]}\n";
    info.close();
    if (!info) throw std::runtime_error("Cannot write recording metadata.");
    publish(temp, dir / L"session.json");
}

void Session::begin(ID3D11Device* device, int w, int h, int rate, const std::vector<Mask>& regions) {
    if (writer || track.is_open()) throw std::runtime_error("A recording is already open.");
    if (regions.size() > 3 || (rate != 60 && rate != 30))
        throw std::runtime_error("Invalid recording parameters.");
    const auto base = root();
    spaceFor(base, 32 * 1024 * 1024);
    const auto folder = base / uniqueName();
    if (!fs::create_directory(folder)) throw std::runtime_error("Cannot create a new recording directory.");
    dir = folder;
    width = w;
    height = h;
    fps = rate;
    frames = 0;
    events.clear();
    masks = regions;
    try {
        saveInfo();
        track.open(dir / L"cursor.bin", std::ios::binary | std::ios::trunc);
        if (!track) throw std::runtime_error("Cannot save cursor events.");
        writer = std::make_unique<VideoWriter>();
        writer->open(device, movie().wstring(), w, h, rate, recordingRate, true);
    } catch (...) {
        discard();
        throw;
    }
}

void Session::pointer(Pointer point) {
    if (!track.is_open()) throw std::runtime_error("No active cursor recording.");
    point.us = (std::max)(point.us, events.empty() ? 0LL : events.back().us);
    point = filtered(point, masks);
    if (!events.empty()) {
        const auto& prev = events.back();
        if (point.buttons <= 0 && point.buttons == prev.buttons &&
            point.x == prev.x && point.y == prev.y && point.us - prev.us < 100000) return;
    }
    writePoint(track, point);
    if (!track) throw std::runtime_error("Cannot save cursor events.");
    events.push_back(point);
}

void Session::append(ID3D11Texture2D* safe) {
    if (!writer) throw std::runtime_error("No active recording.");
    if (frames % fps == 0) {
        spaceFor(dir);
        track.flush();
        if (!track) throw std::runtime_error("Cannot flush cursor events.");
    }
    writer->write(safe);
    ++frames;
}

void Session::finish() {
    if (!writer) return;
    track.close();
    auto current = std::move(writer);
    current->finish();
    saveInfo();
    if (!track) throw std::runtime_error("Video saved, but some cursor events may be missing.");
}

void Session::discard() {
    writer.reset();
    if (track.is_open()) track.close();
    if (dir.empty()) return;
    if (!validDirectory(dir, root())) throw std::runtime_error("Refusing to delete an unknown directory.");
    for (const auto* name : {L"recording.mp4", L"cursor.bin", L"session.json.tmp", L"session.json"}) {
        const auto file = dir / name;
        if (ordinary(file)) fs::remove(file);
    }
    // Never recurse into a directory containing files we do not own.
    if (fs::is_empty(dir)) fs::remove(dir);
    dir.clear();
    events.clear();
    masks.clear();
    frames = 0;
}

void Session::restore(const fs::path& path, ID3D11Device* device) {
    if (writer) throw std::runtime_error("Stop the current recording before opening a draft.");
    if (!validDirectory(path, root()) || !ordinary(path / L"session.json") || !ordinary(path / L"recording.mp4"))
        throw std::runtime_error("Invalid recording directory.");
    Session draft;
    draft.dir = path;
    int64_t savedFrames = 0;
    const auto meta = path / L"session.json";
    if (fs::file_size(meta) > 16384) throw std::runtime_error("Invalid recording metadata.");
    std::ifstream input(meta, std::ios::binary);
    const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    try {
        using namespace winrt::Windows::Data::Json;
        const auto info = JsonObject::Parse(winrt::to_hstring(json));
        const auto rate = info.GetNamedNumber(L"fps");
        if (info.GetNamedNumber(L"version") != 1 || (rate != 30 && rate != 60))
            throw std::runtime_error("Unsupported recording format.");
        draft.fps = static_cast<int>(rate);
        const auto count = info.GetNamedNumber(L"frames", 0);
        if (count >= 1 && count < double(INT64_MAX / 1000000))
            savedFrames = static_cast<int64_t>(count);
        const auto regions = info.GetNamedArray(L"masks");
        if (regions.Size() > 3) throw std::runtime_error("Invalid privacy regions.");
        for (uint32_t i = 0; i < regions.Size(); ++i) {
            const auto m = regions.GetArrayAt(i);
            draft.masks.push_back({float(m.GetNumberAt(0)), float(m.GetNumberAt(1)),
                                   float(m.GetNumberAt(2)), float(m.GetNumberAt(3)), m.GetNumberAt(4) != 0});
        }
    } catch (const winrt::hresult_error&) {
        throw std::runtime_error("Unreadable recording metadata.");
    }
    VideoReader reader;
    reader.open(device, draft.movie().wstring());
    draft.width = reader.width();
    draft.height = reader.height();
    const auto duration = reader.durationUs();
    if (savedFrames && duration > 0 && duration < INT64_MAX / 100) {
        draft.frames = (duration * draft.fps + 500000) / 1000000;
    }
    if (!draft.frames && savedFrames) draft.frames = savedFrames;
    if (!draft.frames) {
        // A crash can leave a partial final fragment and no reliable duration.
        // Only expose its fully decodable prefix. Never edit the original draft.
        ComPtr<ID3D11Texture2D> frame;
        try {
            while (reader.next(frame)) ++draft.frames;
        } catch (const std::runtime_error&) {
            if (!draft.frames || FAILED(device->GetDeviceRemovedReason())) throw;
        }
    }
    if (!draft.frames) throw std::runtime_error("No recoverable frames.");
    if (ordinary(path / L"cursor.bin")) {
        std::ifstream cursor(path / L"cursor.bin", std::ios::binary);
        Pointer p{};
        const auto end = draft.timeAt(draft.frames);
        while (readPoint(cursor, p)) {
            if (p.us < 0 || p.us > end || (!draft.events.empty() && p.us < draft.events.back().us)) break;
            draft.events.push_back(filtered(p, draft.masks));
        }
    }
    *this = std::move(draft);
}

namespace {
struct Apartment {
    Apartment() { check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "Initialize export thread"); }
    ~Apartment() { CoUninitialize(); }
};

void renderMovie(ExportJob& job, const Session& session, const Style& style, const fs::path& destination) {
    if (session.writer || session.frames <= 0 || (session.fps != 60 && session.fps != 30))
        throw std::runtime_error("Finish the recording before exporting.");
    if (destination.empty() || _wcsicmp(destination.extension().c_str(), L".mp4") != 0)
        throw std::runtime_error("Choose an MP4 destination.");
    const auto path = fs::absolute(destination);
    const auto folder = path.parent_path();
    if (fs::equivalent(folder, session.dir) || validDirectory(folder, Session::root()) || (fs::exists(path) &&
        (!ordinary(path) || fs::equivalent(path, session.movie()))))
        throw std::runtime_error("Choose a destination outside the recording folder.");
    const auto seconds = static_cast<uintmax_t>(session.frames / session.fps + 1);
    spaceFor(folder, seconds * (exportRate / 8));
    if (job.cancel) return;

    auto device = graphics();
    Renderer renderer;
    renderer.init(device.Get());
    VideoReader reader;
    reader.open(device.Get(), session.movie().wstring());
    const int w = style.portrait ? 1080 : 1920;
    const int h = style.portrait ? 1920 : 1080;
    Temporary temp(folder);
    VideoWriter writer;
    writer.open(device.Get(), temp.path.wstring(), w, h, session.fps, exportRate, false);
    ComPtr<ID3D11Texture2D> decoded;
    for (int64_t i = 0; i < session.frames; ++i) {
        if (job.cancel) return;
        if (i % session.fps == 0) spaceFor(folder);
        if (!reader.next(decoded))
            throw std::runtime_error("The draft ended before all recorded frames could be exported.");
        const auto frame = renderer.compose(decoded.Get(), session.events, session.timeAt(i), style, w, h);
        writer.write(frame.Get());
        job.progress = static_cast<int>((i + 1) * 98 / session.frames);
    }
    writer.finish();
    if (job.cancel) return;
    job.progress = 99;
    {
        VideoReader verifyOutput;
        verifyOutput.open(device.Get(), temp.path.wstring());
        if (verifyOutput.width() != w || verifyOutput.height() != h || !verifyOutput.next(decoded))
            throw std::runtime_error("The exported MP4 could not be verified.");
        if (std::abs(verifyOutput.durationUs() - session.timeAt(session.frames)) > session.timeAt(1))
            throw std::runtime_error("The exported MP4 has an unexpected duration.");
        if (session.frames > 1) {
            verifyOutput.seek(session.timeAt(session.frames - 1));
            if (!verifyOutput.next(decoded)) throw std::runtime_error("Missing final frame in exported MP4.");
        }
    }
    if (job.cancel) return;
    publish(temp.path, path);
    temp.path.clear();
    job.progress = 100;
}
} // namespace

void ExportJob::run(const Session& session, const Style& style, const fs::path& path) noexcept {
    try {
        Apartment apartment;
        renderMovie(*this, session, style, path);
    } catch (const std::exception& e) {
        error = explain(e);
    } catch (...) {
        error = L"Export failed. The recording has been kept.";
    }
    done = true;
}

bool benchmark(ID3D11Device* device, int fps) {
    if (!device || (fps != 30 && fps != 60)) return false;
    try {
        const auto folder = Session::root();
        spaceFor(folder);
        Temporary temp(folder);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = 1920;
        desc.Height = 1080;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> frame;
        ComPtr<ID3D11RenderTargetView> target;
        check(device->CreateTexture2D(&desc, nullptr, &frame), "Allocate benchmark frame");
        check(device->CreateRenderTargetView(frame.Get(), nullptr, &target), "Create benchmark target");
        ComPtr<ID3D11DeviceContext> immediate;
        device->GetImmediateContext(&immediate);
        ComPtr<ID3D11DeviceContext1> context;
        check(immediate.As(&context), "Get benchmark context");
        VideoWriter writer;
        // Use the unthrottled writer to measure throughput, not the real-time clock.
        writer.open(device, temp.path.wstring(), 1920, 1080, fps, recordingRate, false);
        const auto start = clockUs();
        for (int i = 0; i < fps; ++i) {
            const float clear[] = {.06f, .11f, .17f, 1.f};
            context->ClearRenderTargetView(target.Get(), clear);
            for (int row = 0; row < 32; ++row) {
                const int x = (row * 83 + i * (6 + row % 7)) % 1280;
                const float color[] = {.15f + .02f * row, .64f, .89f, 1.f};
                const D3D11_RECT rect{x, row * 32 + 20, x + 520, row * 32 + 38};
                context->ClearView(target.Get(), color, &rect, 1);
            }
            writer.write(frame.Get());
        }
        writer.finish();
        if (clockUs() - start > 1'000'000) return false;
        VideoReader reader;
        reader.open(device, temp.path.wstring());
        return reader.width() == 1920 && reader.height() == 1080 &&
               std::abs(reader.durationUs() - 1'000'000) <= 1'000'000 / fps;
    } catch (...) {
        return false;
    }
}

} // namespace df
