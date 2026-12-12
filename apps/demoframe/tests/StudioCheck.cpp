#include "Studio.h"
#include <dwmapi.h>
#include <wtsapi32.h>
#include <array>
#include <algorithm>
#include <iostream>

namespace df {
namespace {
void require(bool ok,const char* what) { if(!ok) throw std::runtime_error(what); }

struct Pixels {
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11Texture2D> staging;
    D3D11_MAPPED_SUBRESOURCE pixels{};
    D3D11_TEXTURE2D_DESC desc{};
    Pixels(ID3D11Device* device,ID3D11Texture2D* source) {
        device->GetImmediateContext(&ctx);
        source->GetDesc(&desc);
        desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=desc.MiscFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        check(device->CreateTexture2D(&desc,nullptr,&staging),"Create verification surface");
        ctx->CopyResource(staging.Get(),source);
        check(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&pixels),"Read verification frame");
    }
    ~Pixels(){ctx->Unmap(staging.Get(),0);}
    const BYTE* row(int y) const {return static_cast<BYTE*>(pixels.pData)+y*pixels.RowPitch;}
    void write(const fs::path& path) const {
        BITMAPINFOHEADER info{};
        info.biSize=sizeof(info);info.biWidth=LONG(desc.Width);info.biHeight=-LONG(desc.Height);
        info.biPlanes=1;info.biBitCount=32;info.biCompression=BI_RGB;
        BITMAPFILEHEADER file{};
        file.bfType=0x4d42;file.bfOffBits=sizeof(info)+sizeof(file);file.bfSize=file.bfOffBits+desc.Width*desc.Height*4;
        std::ofstream out(path,std::ios::binary);
        out.write(reinterpret_cast<const char*>(&file),sizeof(file));
        out.write(reinterpret_cast<const char*>(&info),sizeof(info));
        for(UINT y=0;y<desc.Height;++y) out.write(reinterpret_cast<const char*>(row(y)),desc.Width*4);
        require(bool(out),"Cannot save the UI snapshot");
    }
};
// Only this process's own top-level frame, never the monitor.
void snapshot(HWND window, ID3D11Device* device, const fs::path& name) {
    Capture camera;
    camera.start(device,{window,nullptr,L"DemoFrame QA"});
    int64_t until=clockUs()+2000000,qpc=0;
    ComPtr<ID3D11Texture2D> tex;
    while(clockUs()<until) {
        if(camera.poll(tex,qpc)) {Pixels(device,tex.Get()).write(name);return;}
        Sleep(10);
    }
    throw std::runtime_error("Cannot inspect the preview window");
}
}
int verifyStudio(const fs::path& folder) {
    fs::create_directories(folder);
    std::ofstream log(folder/L"studio.txt");
    HWND fake=nullptr;
    Studio app;
    bool ownsSession=false;
    try {
        app.init(GetModuleHandleW(nullptr));
        UnregisterHotKey(app.hwnd,1);UnregisterHotKey(app.hwnd,2);
        auto pump=[&](int ms) {
            const int64_t end=clockUs()+ms*1000LL;
            while(clockUs()<end) {
                MSG msg{};
                while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
                    if(msg.message==WM_CLOSE||msg.message==WM_QUIT) throw std::runtime_error("Verification interrupted.");
                    if(msg.message!=WM_LBUTTONDOWN && msg.message!=WM_KEYDOWN && msg.message!=WM_HOTKEY)
                        DispatchMessageW(&msg);
                }
                app.tick();Sleep(2);
            }
        };
        pump(120);
        snapshot(app.hwnd,graphics().Get(),folder/L"studio.bmp");
        fake=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"",WS_POPUP|SS_BLACKRECT,
            24,24,960,540,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        require(fake!=nullptr,"Create test window");
        ShowWindow(fake,SW_SHOWNOACTIVATE);UpdateWindow(fake);
        auto paint=[&](COLORREF c) {
            auto dc=GetDC(fake);RECT rect{0,0,960,540};HBRUSH b=CreateSolidBrush(c);
            FillRect(dc,&rect,b);DeleteObject(b);ReleaseDC(fake,dc);DwmFlush();
        };
        paint(RGB(230,20,20)); // Never allow pre-roll or pause red in a draft.
        app.source={fake,nullptr,L"QA sample"};app.setupSource();
        log<<"Default fps: "<<app.fps<<std::endl;
        pump(400);require(app.safe.Get()!=nullptr,"No source preview");
        app.doAction(Studio::Add);
        auto r=app.video;
        app.input(r.x+r.w*.1f,r.y+r.h*.1f,true);app.input(r.x+r.w*.3f,r.y+r.h*.3f,false);
        app.message(WM_LBUTTONUP,0,0);
        require(app.masks.size()==1 && !app.masks[0].blur,"Mask edit failed");
        app.doAction(Studio::StartStop);require(app.phase==Studio::Countdown,"Countdown did not start");
        app.tickAt=clockUs()+230000;
        paint(RGB(25,195,25));pump(900);
        require(app.phase==Studio::Recording&&app.session&&app.session->frames>3,"No fresh frames after countdown");
        ownsSession=true;
        app.message(WM_WTSSESSION_CHANGE,WTS_SESSION_LOCK,0);
        require(app.phase==Studio::Paused,"Lock did not pause recording");
        auto before=app.session->frames;
        paint(RGB(230,20,20));pump(250);
        require(app.session->frames==before,"Video advanced during pause");
        paint(RGB(25,25,205));pump(120);
        app.doAction(Studio::Pause);pump(650);
        require(app.session->frames>before+3,"No new frames after pause");
        app.doAction(Studio::StartStop);pump(100);
        require(app.phase==Studio::Review && app.output.Get()!=nullptr,"Review did not open");
        log<<"Frames before pause: "<<before<<"  total: "<<app.session->frames<<std::endl;
        int green=0,blue=0;
        {
            VideoReader video;video.open(app.device.Get(),app.session->movie().wstring());
            ComPtr<ID3D11Texture2D> frame;
            while(video.next(frame)) {
                Pixels p(app.device.Get(),frame.Get());
                auto pixel=p.row(270)+480*4;
                require(pixel[2]<110,"Pre-roll or paused image leaked");
                auto masked=p.row(108)+192*4;
                require(*std::max_element(masked,masked+3)<90,"Unmasked ROI in the draft");
                if(pixel[1]>130) ++green;
                if(pixel[0]>130) ++blue;
            }
        }
        log<<"Green: "<<green<<"  blue: "<<blue<<std::endl;
        require(green==before && green+blue==app.session->frames,"Wrong boundaries at pause or restart");
        app.doAction(Studio::Tall);app.seek(before);
        require(app.style.fill && !app.style.zoom && app.style.portrait,"Wrong portrait defaults");
        app.doAction(Studio::Fit);app.doAction(Studio::Mark);
        app.doAction(Studio::Play);pump(100);app.playing=false;
        require(app.index>before && !app.style.watermark && !app.style.fill,"Playback or style controls failed");
        app.reader.reset();app.session->discard();ownsSession=false;
        log<<"PASS  Pause on Windows session lock notification"<<std::endl;
        app.session.reset();app.phase=Studio::Setup;app.safe.Reset();app.output.Reset();
        app.source={fake,nullptr,L"QA second take"};
        app.fps=30;app.setupSource();pump(300);
        require(app.safe.Get()!=nullptr,"No frame after selecting source again");
        app.doAction(Studio::StartStop);app.start();app.stop();
        require(app.phase==Studio::Setup && !app.session,"Empty take was left in Drafts");
        log<<"PASS  Immediate stop discards an empty take"<<std::endl;
        app.source={fake,nullptr,L"QA 30 fps"};
        app.setupSource();pump(300);
        app.doAction(Studio::Taskbar);app.doAction(Studio::Notification);
        app.doAction(Studio::Taskbar);app.doAction(Studio::Notification);
        require(app.masks.size()==3,"Mask count not limited to three");
        app.doAction(Studio::Remove);
        require(app.masks.size()==2,"Remove mask failed");
        app.doAction(Studio::StartStop);app.start();ownsSession=true;pump(750);
        require(app.phase==Studio::Recording && app.session && app.session->frames>5 &&
                app.session->fps==30,"30 fps take failed");
        DestroyWindow(fake);fake=nullptr;pump(250);
        require(app.phase==Studio::Review && app.safe && app.session && app.reader,"Source close lost the take");
        auto delta=app.reader->durationUs()-app.session->timeAt(app.session->frames);
        require(delta>=-33334 && delta<=33334,"Incorrect 30 fps draft duration");
        app.doAction(Studio::Tall);
        app.reader.reset();app.session->discard();ownsSession=false;
        log<<"PASS  Mask limit, 30 fps take and automatic stop on source close"<<std::endl;
        log<<"PASS  Preview, mask editing, pre-roll, pause, restart, draft, playback and styling"<<std::endl;
        return 0;
    } catch(const std::exception& e) {log<<"FAIL  "<<e.what()<<std::endl;}
      catch(...) {log<<"FAIL  Unknown exception"<<std::endl;}
    app.reader.reset();
    if((ownsSession || app.phase==Studio::Recording) && app.session) {
        try {app.session->discard();}catch(...){}
    }
    if(fake) DestroyWindow(fake);
    return 1;
}
}
