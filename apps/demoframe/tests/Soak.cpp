#include "Session.h"
#include "capture/Capture.h"
#include "FrameClock.h"
#include <dxgi1_2.h>

#include <d3d11_1.h>
#include <psapi.h>
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>

namespace df {
namespace {
constexpr int width = 1920, height = 1080, rate = 60, bits = 20;
constexpr int secretX = 1408, secretY = 32, secretW = 256, secretH = 128;
constexpr int64_t second = 1'000'000;
constexpr char title[] = "DemoFrame synthetic 1080p60 soak";

struct Pattern {
    ComPtr<ID3D11DeviceContext1> context;
    ComPtr<ID3D11Texture2D> texture, strip;
    ComPtr<ID3D11RenderTargetView> target;

    explicit Pattern(ID3D11Device* device) {
        ComPtr<ID3D11DeviceContext> immediate;
        device->GetImmediateContext(&immediate);
        check(immediate.As(&context), "Access test graphics context");
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        check(device->CreateTexture2D(&desc, nullptr, &texture), "Allocate synthetic frame");
        check(device->CreateRenderTargetView(texture.Get(), nullptr, &target), "Open synthetic target");
        desc.Width = secretX + secretW;
        desc.Height = secretY + secretH;
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(device->CreateTexture2D(&desc, nullptr, &strip), "Allocate verification strip");
    }

    void draw(int id) {
        const float background[] = {.07f, .09f, .14f, 1.f};
        context->ClearRenderTargetView(target.Get(), background);
        // Each column contains a bit and its complement. A blank or flipped
        // image must not be interpreted as a plausible sequence number.
        D3D11_RECT cells[bits]{};
        for (int bit = 0; bit < bits; ++bit) {
            const int x = 32 + bit * 56, y = (id & (1 << bit)) ? 32 : 112;
            cells[bit] = {x, y, x + 48, y + 48};
        }
        const float white[] = {1.f, 1.f, 1.f, 1.f};
        context->ClearView(target.Get(), white, cells, bits);
        const float test[] = {float(id & 1), 1.f, float(1 - (id & 1)), 1.f};
        const D3D11_RECT probes[] = {{1216, 32, 1344, 160},
                                     {secretX, secretY, secretX + secretW, secretY + secretH}};
        context->ClearView(target.Get(), test, probes, 2);
        for (int row = 0; row < 24; ++row) {
            const int x = (row * 167 + id * (4 + row % 9)) % 1240;
            const int y = 224 + 34 * row;
            const D3D11_RECT bar{x, y, x + 600, y + 20};
            const float color[] = {.18f + row * .025f, .57f, .94f, 1.f};
            context->ClearView(target.Get(), color, &bar, 1);
        }
    }

    struct Reading { int id; bool covered; bool control; };
    Reading read(ID3D11Texture2D* decoded) {
        const D3D11_BOX box{0, 0, 0, secretX + secretW, secretY + secretH, 1};
        context->CopySubresourceRegion(strip.Get(), 0, 0, 0, 0, decoded, 0, &box);
        D3D11_MAPPED_SUBRESOURCE data{};
        check(context->Map(strip.Get(), 0, D3D11_MAP_READ, 0, &data), "Read decoded verification strip");
        auto pixel = [&](int x, int y) {
            return static_cast<const BYTE*>(data.pData) + y * data.RowPitch + x * 4;
        };
        int id = 0;
        for (int bit = 0; bit < bits; ++bit) {
            const int x = 56 + bit * 56;
            const auto top = pixel(x, 56)[1], bottom = pixel(x, 136)[1];
            if (top > 192 && bottom < 64) id |= (1 << bit);
            else if (!(top < 64 && bottom > 192)) { id = -1; break; }
        }
        const auto* control = pixel(1280, 96);
        const bool visible = control[1] > 180 && (id < 0 ||
            ((id & 1) ? control[2] > 165 && control[0] < 95 : control[0] > 165 && control[2] < 95));
        bool covered = true;
        for (int y = secretY + 8; covered && y < secretY + secretH - 8; ++y) {
            for (int x = secretX + 8; x < secretX + secretW - 8; ++x) {
                const auto* p = pixel(x, y);
                if (p[0] > 96 || p[1] > 80 || p[2] > 80) { covered = false; break; }
            }
        }
        context->Unmap(strip.Get(), 0);
        return {id, covered, visible};
    }
};

struct Usage {
    int64_t at;
    uint64_t ticks;
    SIZE_T bytes;
};

Usage usage() {
    FILETIME created{}, exited{}, kernel{}, user{};
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) ||
        !GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                              sizeof(memory)))
        throw std::runtime_error("Cannot sample process resources.");
    auto ticks = [](FILETIME value) {
        return (uint64_t(value.dwHighDateTime) << 32) | value.dwLowDateTime;
    };
    return {clockUs(), ticks(kernel) + ticks(user), memory.PrivateUsage};
}

void waitUntil(int64_t deadline) {
    for (;;) {
        const auto left = deadline - clockUs();
        if (left <= 0) return;
        Sleep(static_cast<DWORD>((std::max)(1LL, left / 1000)));
    }
}

bool exercise(Session& session, int seconds, std::ostream& log) {
    auto device = graphics();
    Renderer renderer;
    renderer.init(device.Get());
    Pattern pattern(device.Get());
    const std::vector<Mask> masks{{float(secretX) / width, float(secretY) / height,
                                  float(secretW) / width, float(secretH) / height, false}};
    pattern.draw(0);
    renderer.protect(pattern.texture.Get(), masks, width, height);
    session.begin(device.Get(), width, height, rate, masks);
    const int wanted = seconds * rate;
    const auto processors = (std::max)(1UL, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    log << "Requested seconds: " << seconds << "\nExpected frames: " << wanted
        << "\nLogical processors: " << processors
        << "\nRecording samples\nelapsed_s,submitted,cpu_percent,private_MiB,peak_lag_ms,late_frames"
        << std::endl;
    auto first = usage(), previous = first;
    auto peak = first.bytes;
    auto cpu = [processors](Usage a, Usage b) {
        return 10.0 * double(b.ticks - a.ticks) /
               (double((std::max)(1LL, b.at - a.at)) * processors);
    };
    int late = 0;
    int64_t maxLag = 0;
    auto sample = [&] {
        const auto now = usage();
        peak = (std::max)(peak, now.bytes);
        log << double(now.at - first.at) / second << ',' << session.frames << ','
            << cpu(previous, now) << ',' << double(now.bytes) / 1048576.0 << ','
            << double(maxLag) / 1000.0 << ',' << late << std::endl;
        previous = now;
    };
    // Keep each scheduled frame unique even after a transient stall. Measure
    // lateness separately from lost, repeated or corrupted encoded frames.
    for (int i = 0; i < wanted; ++i) {
        const auto due = first.at + session.timeAt(i);
        waitUntil(due);
        const auto lag = clockUs() - due;
        maxLag = (std::max)(maxLag, lag);
        if (lag * rate >= second) ++late;
        if (lag > 1'500'000) break;
        pattern.draw(i);
        const auto safe = renderer.protect(pattern.texture.Get(), masks, width, height);
        session.append(safe.Get());
        if (clockUs() - previous.at >= second && i + 1 < wanted) sample();
    }
    if (session.frames == wanted) waitUntil(first.at + seconds * second);
    sample();
    log << "Hardware encoder confirmed by Media Foundation: "
        << (session.writer->hardware() ? "yes" : "no or unreported")
        << "\nRecording CPU average (% of machine): " << cpu(first, previous)
        << "\nPeak sampled private MiB: " << double(peak) / 1048576.0
        << "\nMaximum start lag (ms): " << double(maxLag) / 1000.0
        << "\nStarts late by at least one frame: " << late
        << "\nUnsubmitted frames: " << wanted - session.frames << std::endl;
    const auto finalizeStart = clockUs();
    session.finish();
    log << "Finalize (ms): " << double(clockUs() - finalizeStart) / 1000.0
        << "\nDraft bytes: " << fs::file_size(session.movie()) << std::endl;

    VideoReader reader;
    reader.open(device.Get(), session.movie().wstring());
    if (reader.width() != width || reader.height() != height)
        throw std::runtime_error("Decoded dimensions differ from 1920 x 1080.");
    std::vector<bool> seen(static_cast<size_t>(session.frames));
    int decoded = 0, unique = 0, repeated = 0, wrongIndex = 0, invalid = 0, leaks = 0, controls = 0;
    ComPtr<ID3D11Texture2D> frame;
    const auto decodeStart = clockUs();
    while (reader.next(frame)) {
        const auto result = pattern.read(frame.Get());
        if (result.id < 0 || result.id >= session.frames) ++invalid;
        else if (seen[result.id]) ++repeated;
        else { seen[result.id] = true; ++unique; }
        if (result.id != decoded) ++wrongIndex;
        if (!result.covered) ++leaks;
        if (!result.control) ++controls;
        ++decoded;
        if (decoded % (60 * rate) == 0) log << "Verified frames so far: " << decoded << std::endl;
    }
    const auto missing = session.frames - unique;
    const auto duration = reader.durationUs();
    log << "Decode verification (s): " << double(clockUs() - decodeStart) / second
        << "\nReported duration (us, 0 if unavailable): " << duration
        << "\nDecoded frames: " << decoded << "\nMissing submitted frame IDs: " << missing
        << "\nRepeated IDs: " << repeated << "\nInvalid IDs: " << invalid
        << "\nPosition mismatches: " << wrongIndex << "\nSolid mask failures: " << leaks
        << "\nVisible control failures: " << controls << std::endl;
    return session.frames == wanted && decoded == wanted && !missing && !repeated && !invalid &&
           !wrongIndex && !leaks && !controls &&
           (!duration || std::abs(duration - session.timeAt(session.frames)) <= second / rate);
}
} // namespace

int soak(const fs::path& folder, int seconds) {
    if (seconds < 1 || seconds > 1800) return 2;
    std::ofstream report;
    try {
        fs::create_directories(folder);
        const auto file = folder / L"soak.txt";
        if (fs::exists(file)) {
            std::ifstream prior(file);
            std::string marker;
            std::getline(prior, marker);
            if (marker != title) return 2;
        }
        report.open(file);
        if (!report) return 2;
        report.imbue(std::locale::classic());
        report << title << "\nSynthetic GPU input only. No WGC input frame rate is measured.\n"
               << std::fixed << std::setprecision(3);
    } catch (...) { return 2; }

    Session session;
    bool passed = false;
    try {
        passed = exercise(session, seconds, report);
    } catch (const std::exception& e) {
        report << "Recording or verification failed: " << e.what() << std::endl;
    } catch (...) {
        report << "Unexpected recording or verification failure." << std::endl;
    }
    try {
        const auto path = session.dir;
        session.discard();
        if (!path.empty() && fs::exists(path)) throw std::runtime_error("Draft directory remains.");
        report << "Temporary draft cleanup: complete\n";
    } catch (...) {
        report << "Temporary draft cleanup: failed\n";
        passed = false;
    }
    report << (passed ? "PASS" : "FAIL") << std::endl;
    report.close();
    return passed && report ? 0 : 1;
}

// Exercise WGC with a synthetic window. Only an eight-pixel corner is on
// a real monitor, so the test can run without covering another application.
namespace {
struct Display { RECT area; DWORD hz; };
BOOL CALLBACK listDisplay(HMONITOR monitor,HDC,LPRECT,LPARAM arg) {
    MONITORINFOEXW info{}; info.cbSize=sizeof(info);
    DEVMODEW m{}; m.dmSize=sizeof(m);
    if(GetMonitorInfoW(monitor,&info)&&EnumDisplaySettingsW(info.szDevice,ENUM_CURRENT_SETTINGS,&m))
        reinterpret_cast<std::vector<Display>*>(arg)->push_back({info.rcMonitor,m.dmDisplayFrequency});
    return TRUE;
}
Display corner() {
    std::vector<Display> screens;
    EnumDisplayMonitors(nullptr,nullptr,listDisplay,reinterpret_cast<LPARAM>(&screens));
    std::sort(screens.begin(),screens.end(),[](const Display& a,const Display& b){return a.hz>b.hz;});
    for(auto& d:screens) {
        for(LONG x:{d.area.left-width+8,d.area.right-8}) for(LONG y:{d.area.top-height+8,d.area.bottom-8}){
            RECT candidate{x,y,x+width,y+height},intersection{};
            bool ok=true;
            for(auto& s:screens) if(IntersectRect(&intersection,&candidate,&s.area) &&
                (intersection.right-intersection.left)*(intersection.bottom-intersection.top)>64) ok=false;
            if(ok) return {candidate,d.hz};
        }
    }
    throw std::runtime_error("No free test corner.");
}
struct LiveSource {
    HWND window{};
    ComPtr<IDXGISwapChain1> swap;
    ComPtr<ID3D11Texture2D> surface;
    ~LiveSource() { if(window) DestroyWindow(window); }
    void open(ID3D11Device* device,RECT r) {
        window=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT,
            L"STATIC",L"",WS_POPUP|SS_BLACKRECT,r.left,r.top,width,height,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!window) throw std::runtime_error("Cannot allocate controlled source.");
        ComPtr<IDXGIDevice> gpu;ComPtr<IDXGIAdapter> adapter;ComPtr<IDXGIFactory2> factory;
        check(device->QueryInterface(IID_PPV_ARGS(&gpu)),"Query DXGI");
        check(gpu->GetAdapter(&adapter),"Open display adapter");
        check(adapter->GetParent(IID_PPV_ARGS(&factory)),"Open swap factory");
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width=width; desc.Height=height; desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count=1;desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount=2;desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        check(factory->CreateSwapChainForHwnd(device,window,&desc,nullptr,nullptr,&swap),"Open controlled source");
        check(swap->GetBuffer(0,IID_PPV_ARGS(&surface)),"Get controlled buffer");
        SetWindowPos(window,HWND_BOTTOM,r.left,r.top,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        UpdateWindow(window);
    }
    void submit(Pattern& pattern,int frame) {
        MSG m;
        while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&m);
        pattern.draw(frame);
        pattern.context->CopyResource(surface.Get(),pattern.texture.Get());
        check(swap->Present(0,0),"Present numbered frame");
    }
};
void runLive(int seconds,Session& session,std::ostream& log) {
    auto display=corner();log<<"Display refresh (Hz): "<<display.hz<<std::endl;
    auto device=graphics();Pattern pattern(device.Get());
    Renderer renderer;renderer.init(device.Get());
    LiveSource source;source.open(device.Get(),display.area);
    source.submit(pattern,0);
    Capture cap;
    cap.start(device.Get(),{source.window,nullptr,L"Controlled test"});
    const std::vector<Mask> regions{{float(secretX)/width,float(secretY)/height,
        float(secretW)/width,float(secretH)/height,false}};
    int64_t qpc=0,previous=0;
    ComPtr<ID3D11Texture2D> frame;
    auto until=clockUs()+2000000;
    while(clockUs()<until) {
        source.submit(pattern,0);
        if(cap.poll(frame,qpc)) break;
        Sleep(8);
    }
    if(!frame || cap.width()!=width || cap.height()!=height) throw std::runtime_error("WGC did not capture the test window.");
    ComPtr<ID3D11Texture2D> safe;
    session.begin(device.Get(),width,height,rate,regions);
    int wanted=seconds*rate,received=0;
    int64_t origin=0,first=0;
    cap.restart();
    const auto start=clockUs();
    int submitted=0;
    while(session.frames<wanted) {
        const auto now=clockUs();
        if(now-start>session.timeAt(wanted)+3000000) throw std::runtime_error("Source timed out.");
        if(submitted<wanted && (!submitted || (first && now>=first+session.timeAt(submitted)))) {
            source.submit(pattern,submitted++);
            if(submitted%600==0) log<<"Submitted "<<submitted<<"  fresh WGC updates "<<received<<std::endl;
        }
        if(cap.poll(frame,qpc,false)) {
            if(qpc<previous) throw std::runtime_error("Non-monotonic capture timestamp.");
            previous=qpc; ++received;
            if(!origin) {origin=qpc;first=now;}
            FrameClock::accept(session,renderer,safe,frame.Get(),qpc-origin);
        } else {
            if(!cap.problem().empty()) throw std::runtime_error("WGC source invalidated.");
            if(origin) FrameClock::idle(session,safe.Get(),now-origin);
        }
        Sleep(2);
    }
    cap.stop();
    log<<"Source frames: "<<submitted<<"  WGC updates: "<<received<<"  recording seconds: "
        <<(clockUs()-origin)*1e-6<<std::endl;
    session.finish();
    int decoded=0,unique=0,repeats=0,bad=0,leaks=0,prior=-1;
    VideoReader reader;reader.open(device.Get(),session.movie().wstring());
    while(reader.next(frame)) {
        const auto p=pattern.read(frame.Get());
        if(!p.covered) ++leaks;
        if(!p.control || p.id<0 || p.id<prior || p.id>=wanted) ++bad;
        else if(p.id==prior) ++repeats;
        else ++unique;
        prior=p.id;++decoded;
    }
    log<<"Decoded: "<<decoded<<"  unique IDs: "<<unique<<"  repeated: "<<repeats
        <<"  bad IDs: "<<bad<<"  mask failures: "<<leaks<<std::endl
        <<"Distinct source frame loss (%): "<<100.0*(wanted-unique)/wanted<<std::endl;
    if(decoded!=wanted || bad || leaks || (wanted-unique)*100>=wanted)
        throw std::runtime_error("Integrity check or <1% source loss target not met.");
}
}
int liveTest(const fs::path& output,int seconds) {
    if(seconds<1 || seconds>1800) return 2;
    fs::create_directories(output);
    if(fs::exists(output/L"live.txt")) return 2;
    std::ofstream log(output/L"live.txt");
    if(!log) return 2;
    Session session;
    bool ok=false;
    try {runLive(seconds,session,log);ok=true;}
    catch(const std::exception& e){log<<e.what()<<std::endl;}
    catch(...) {log<<"Windows capture failure"<<std::endl;}
    session.discard();log<<(ok?"PASS":"FAIL")<<std::endl;
    return ok?0:1;
}
} // namespace df
