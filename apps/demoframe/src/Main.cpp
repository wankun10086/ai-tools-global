#include "Studio.h"
#include <mfapi.h>
#include <shellapi.h>
#include <roapi.h>
#include <timeapi.h>
#include <dwmapi.h>

#ifdef DEMOFRAME_TESTS
namespace df {
// Diagnostic mode captures a controlled test window only. No display or other app is recorded.
int verifyWindow(const fs::path& output) {
    fs::create_directories(output);
    std::ofstream log(output/L"window.txt");
    HWND source=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,L"STATIC",L"",WS_POPUP|SS_BLACKRECT,
        24,24,640,360,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!source) return 2;
    ShowWindow(source,SW_SHOWNOACTIVATE); UpdateWindow(source);
    int result=1;
    try {
        auto device=graphics();
        Capture cap;
        cap.start(device.Get(),{source,nullptr,L"Internal QA"});
        Renderer renderer; renderer.init(device.Get());
        int64_t started=clockUs(),stamp=0,last=0;
        int received=0;
        ComPtr<ID3D11Texture2D> frame;
        while(clockUs()-started<4000000 && received<8) {
            MSG message;
            while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&message);
            HDC dc=GetDC(source);
            RECT r{0,0,640,360};
            FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject((GetTickCount64()/40)%2 ? WHITE_BRUSH:BLACK_BRUSH)));
            ReleaseDC(source,dc);
            if(cap.poll(frame,stamp)) {
                if(stamp<last || !renderer.protect(frame.Get(),{{.1f,.1f,.4f,.5f,false}},640,360))
                    throw std::runtime_error("Frame clock or privacy filter failed.");
                last=stamp; ++received;
            }
            if(!cap.problem().empty()) break;
            Sleep(15);
        }
        log<<"WGC frames: "<<received<<"; resolution: "<<cap.width()<<"x"<<cap.height()<<"\n";
        if(received<2) throw std::runtime_error("No live WGC stream.");
        SetWindowPos(source,nullptr,24,24,500,320,SWP_NOACTIVATE|SWP_NOZORDER);
        DwmFlush();
        if(cap.poll(frame,stamp) || cap.problem().empty()) throw std::runtime_error("Size change was not blocked.");
        cap.stop();
        log<<"PASS: resize blocked before next output frame\n";
        result=0;
    }catch(const std::exception& e){log<<e.what()<<'\n';}
    DestroyWindow(source);
    return result;
}
}
#endif
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
#ifdef DEMOFRAME_TESTS
    int argc=0;
    auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    const std::wstring flag=argc>1?argv[1]:L"",folder=argc>2?argv[2]:L"verification";
    const int seconds=argc>3?_wtoi(argv[3]):10;
    LocalFree(argv);
    const bool diagnostic=flag==L"--verify"||flag==L"--verify-window"||flag==L"--verify-studio"||flag==L"--soak"||flag==L"--live";
#else
    constexpr bool diagnostic=false;
#endif
    HRESULT ro=RoInitialize(RO_INIT_MULTITHREADED);
    HRESULT mf=MFStartup(MF_VERSION);
    int result=1;
    timeBeginPeriod(1);
    try {
        df::check(ro,"Initialize Windows Runtime");
        df::check(mf,"Initialize Media Foundation");
#ifdef DEMOFRAME_TESTS
        if(flag==L"--verify") result=df::verify(df::fs::absolute(folder));
        else if(flag==L"--verify-window") result=df::verifyWindow(df::fs::absolute(folder));
        else if(flag==L"--verify-studio") result=df::verifyStudio(df::fs::absolute(folder));
        else if(flag==L"--soak") result=df::soak(df::fs::absolute(folder),seconds);
        else if(flag==L"--live") result=df::liveTest(df::fs::absolute(folder),seconds);
        else
#endif
        {
            df::Studio studio;
            studio.init(instance);
            result=studio.run();
        }
    }catch(const std::exception& error) {
        if(diagnostic) std::ofstream(L"verification-error.txt")<<error.what();
        else MessageBoxW(nullptr,df::explain(error).c_str(),L"DemoFrame",MB_ICONERROR);
    }catch(...) {
        if(!diagnostic) MessageBoxW(nullptr,L"Windows could not initialize the recorder.",L"DemoFrame",MB_ICONERROR);
    }
    timeEndPeriod(1);
    if(SUCCEEDED(mf)) MFShutdown();
    if(SUCCEEDED(ro)) RoUninitialize();
    return result;
}
