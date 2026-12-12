#include "Studio.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <commdlg.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace df {
namespace {
constexpr int W=1040,H=656,miniW=330,miniH=62;
constexpr DWORD mainStyle=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;
constexpr int keyPairs[][2]={{'R','P'},{'S','H'},{VK_F9,VK_F10}};
const wchar_t* shortcuts[]={L"Ctrl + Alt + R / P",L"Ctrl + Alt + S / H",L"Ctrl + Alt + F9 / F10"};
const wchar_t* themes[]={L"Aurora",L"Ocean",L"Sunset",L"Mint",L"Midnight"};
constexpr Color colors[5][2]={{0x6366f1,0xa855f7},{0x0369a1,0x22d3ee},{0xf97316,0xec4899},{0x059669,0x5eead4},{0x111827,0x334155}};
std::wstring duration(int64_t us) {
    wchar_t buf[48];
    auto sec=std::max<int64_t>(0,us/1000000);
    swprintf_s(buf,L"%02lld:%02lld",sec/60,sec%60);
    return buf;
}
struct Popup {
    HMENU handle=CreatePopupMenu();
    ~Popup(){DestroyMenu(handle);}
    void add(UINT id,std::wstring s,bool selected=false) {
        for(size_t p=0;(p=s.find(L'&',p))!=std::wstring::npos;p+=2) s.insert(p,1,L'&');
        AppendMenuW(handle,MF_STRING|(selected?MF_CHECKED:0),id,s.c_str());
    }
    void separator(){AppendMenuW(handle,MF_SEPARATOR,0,nullptr);}
    int pick(HWND hwnd){
        POINT p;GetCursorPos(&p);
        return TrackPopupMenuEx(handle,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTBUTTON,p.x,p.y,hwnd,nullptr);
    }
};
struct DialogGuard {
    bool& busy;
    explicit DialogGuard(bool& state):busy(state){busy=true;}
    ~DialogGuard(){busy=false;}
};
RECT mainSize(UINT dpi,const RECT& work) {
    double scale=std::min({dpi/96.,(work.right-work.left-28.)/W,(work.bottom-work.top-85.)/H});
    RECT r{0,0,LONG(W*scale),LONG(H*scale)};
    AdjustWindowRectExForDpi(&r,mainStyle,FALSE,0,dpi);
    return {0,0,r.right-r.left,r.bottom-r.top};
}
RECT area(HWND hwnd) {
    MONITORINFO i{sizeof(i)};GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTOPRIMARY),&i);
    return i.rcWork;
}
}
void Studio::init(HINSTANCE instance) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance=instance;wc.lpfnWndProc=dispatch;wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.lpszClassName=L"DemoFrameStudio";
    wc.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(101));
    wc.hIconSm=static_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(101),IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_SHARED));
    if(!RegisterClassExW(&wc)) throw std::runtime_error("Unable to register window.");
    auto work=area(nullptr); auto size=mainSize(GetDpiForSystem(),work);
    hwnd=CreateWindowExW(0,wc.lpszClassName,L"DemoFrame",mainStyle,
        (work.right+work.left-size.right)/2,(work.bottom+work.top-size.bottom)/2,
        size.right,size.bottom,nullptr,nullptr,instance,this);
    if(!hwnd) throw std::runtime_error("Unable to create window.");
    BOOL dark=TRUE;DwmSetWindowAttribute(hwnd,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
    COLORREF bar=RGB(17,18,22);DwmSetWindowAttribute(hwnd,DWMWA_CAPTION_COLOR,&bar,sizeof(bar));
    ui.init(hwnd,nullptr);
    WTSRegisterSessionNotification(hwnd,NOTIFY_FOR_THIS_SESSION);
    for(int i=0;i<int(std::size(keyPairs));++i) {
        shortcut=i;
        hotkeys();
        if(shortcutOk) break;
    }
    ready=true;
    ShowWindow(hwnd,SW_SHOWNORMAL);
    if(!shortcutOk) notice=L"Shortcuts in use. Use the recording controls.";
    dirty=true;
}
void Studio::prepare(bool recording) {
    if(!device) {
        auto graphicsDevice=graphics();
        renderer.init(graphicsDevice.Get());
        Canvas preview;
        preview.init(hwnd,graphicsDevice.Get());
        ui=std::move(preview);
        device=std::move(graphicsDevice);
    }
    if(recording && !rateSelected) {
        notice=L"Checking 1080p encoding speed…";draw();
        fps=benchmark(device.Get(),60)?60:30;
        rateSelected=true;
    }
}
Studio::~Studio() {
    if(job) job->cancel=true;
    if(worker.joinable()) worker.join();
    if(hwnd && IsWindow(hwnd)) DestroyWindow(hwnd);
}
void Studio::hotkeys() {
    UnregisterHotKey(hwnd,1);UnregisterHotKey(hwnd,2);
    shortcutOk=RegisterHotKey(hwnd,1,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,keyPairs[shortcut][0]) &&
        RegisterHotKey(hwnd,2,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,keyPairs[shortcut][1]);
    if(!shortcutOk){UnregisterHotKey(hwnd,1);UnregisterHotKey(hwnd,2);}
}
void Studio::settings() {
    Popup menu;
    for(int i=0;i<3;++i) menu.add(i+1,shortcuts[i],i==shortcut);
    menu.separator();menu.add(4,L"Open local drafts folder");
    int choice=menu.pick(hwnd);
    if(choice==4) ShellExecuteW(hwnd,L"open",Session::root().c_str(),nullptr,nullptr,SW_SHOWNORMAL);
    if(choice>=1&&choice<=3) {
        int previous=shortcut;
        shortcut=choice-1; hotkeys();
        if(!shortcutOk) {
            shortcut=previous;hotkeys();
            notice=L"Shortcut in use. Choose a different pair.";
        } else notice=L"Record / pause   ·   "+std::wstring(shortcuts[shortcut]);
    }
}
void Studio::showCompact(bool compactMode) {
    if(compactMode) {
        GetWindowRect(hwnd,&placement);
        RECT work=area(hwnd);
        float s=GetDpiForWindow(hwnd)/96.f;
        int w=int(miniW*s),h=int(miniH*s);
        SetWindowLongPtrW(hwnd,GWL_STYLE,WS_POPUP|WS_VISIBLE);
        SetWindowPos(hwnd,HWND_TOPMOST,(work.left+work.right-w)/2,work.bottom-h-int(24*s),w,h,SWP_FRAMECHANGED|SWP_NOACTIVATE);
    } else {
        SetWindowLongPtrW(hwnd,GWL_STYLE,mainStyle|WS_VISIBLE);
        SetWindowPos(hwnd,HWND_NOTOPMOST,placement.left,placement.top,placement.right-placement.left,
            placement.bottom-placement.top,SWP_FRAMECHANGED|SWP_SHOWWINDOW);
        ShowWindow(hwnd,SW_RESTORE);
    }
    hits.clear(); dirty=true;
}
void Studio::closeSource() {
    capture.stop(); raw.Reset();safe.Reset(); validSource=false;
    source={};masks.clear();selected=-1;armed=false;drag=NoDrag;
    if(canExclude) SetWindowDisplayAffinity(hwnd,WDA_NONE);
    canExclude=false;
}
void Studio::setupSource() {
    prepare(true);
    if(source.monitor) {
        canExclude=SetWindowDisplayAffinity(hwnd,WDA_EXCLUDEFROMCAPTURE)!=0;
        if(!canExclude) throw std::runtime_error("Cannot exclude the controls. Choose Window instead.");
    }
    capture.start(device.Get(),source);
    const double k=std::min(1.,1920./std::max(capture.width(),capture.height()));
    sourceW=std::max(2,int(capture.width()*k)&~1);
    sourceH=std::max(2,int(capture.height()*k)&~1);
    validSource=true; lastCapture=0;
    pollAt=0; tickAt=clockUs(); notice=L"Waiting for the first frame…";
}
void Studio::choose() {
    auto items=sources(hwnd);
    Popup menu;
    bool found=false;
    for(size_t i=0;i<items.size();++i) {
        if(full!=bool(items[i].monitor)) continue;
        found=true;menu.add(UINT(i+1),items[i].name.substr(0,90));
    }
    if(!found) {notice=L"No available windows. Open or restore the app first.";return;}
    int n=menu.pick(hwnd);
    if(n>0) {
        closeSource();source=items.at(n-1);
        setupSource();
    }
}
void Studio::renderSafe() {
    if(drag==NewMask && selected>=0 && (masks[selected].w<=0 || masks[selected].h<=0)) return;
    if(raw) safe=renderer.protect(raw.Get(),masks,sourceW,sourceH);
    dirty=true;
}
void Studio::countdown() {
    if(!validSource || !safe || armed || drag!=NoDrag) return;
    if(fs::space(Session::root()).available<512ull*1024*1024)
        throw std::runtime_error("Free at least 512 MB before recording.");
    notice.clear();phase=Countdown;
    showCompact(true);
    if(source.window) SetForegroundWindow(source.window);
    tickAt=clockUs()+3000000;
}
void Studio::start() {
    session=std::make_unique<Session>();
    session->begin(device.Get(),sourceW,sourceH,fps,masks);
    startSegment();
}
void Studio::startSegment() {
    raw.Reset();safe.Reset();lastCapture=0;
    segmentBoundary=clockUs();
    capture.restart();
    phase=Recording; origin=0;sampleAt=pollAt=0;
    dirty=true;
}
void Studio::pause() {
    if(phase==Recording) {
        phase=Paused;mouse.stop();raw.Reset();safe.Reset();
        session->pointer({session->timeAt(session->frames),0,0,-1});
    }else if(phase==Paused) {
        startSegment();
    }
    dirty=true;
}
void Studio::stop() {
    if(!compact()) return;
    bool abort=phase==Countdown;
    phase=Setup;
    showCompact(false);
    if(abort) {notice=L"Countdown cancelled.";return;}
    closeSource();mouse.stop();
    if(!session) return;
    if(!session->frames) {session->discard();session.reset();return;}
    session->finish();
    openReview();
}
void Studio::chooseDraft() {
    auto list=Session::list();
    if(list.empty()) {notice=L"No drafts yet. A recording stays local until you delete it.";return;}
    Popup menu;
    for(size_t i=0;i<list.size();++i){
        WIN32_FILE_ATTRIBUTE_DATA a{};
        GetFileAttributesExW((list[i]/L"recording.mp4").c_str(),GetFileExInfoStandard,&a);
        FILETIME t{}; SYSTEMTIME s{};
        FileTimeToLocalFileTime(&a.ftLastWriteTime,&t);FileTimeToSystemTime(&t,&s);
        wchar_t name[96]{};
        swprintf_s(name,L"%04d-%02d-%02d   %02d:%02d:%02d    ·    %.1f MB",s.wYear,s.wMonth,s.wDay,
            s.wHour,s.wMinute,s.wSecond,double(fs::file_size(list[i]/L"recording.mp4"))/1e6);
        menu.add(UINT(i+1),name);
    }
    int n=menu.pick(hwnd);
    if(n>0){
        closeSource();
        prepare(false);
        session=std::make_unique<Session>();session->restore(list.at(n-1),device.Get()); openReview();
        keepDraft=true;
    }
}
bool Studio::releaseDraft() {
    if(!session) return true;
    bool keep=keepDraft;
    if(!exported && !keepDraft) {
        DialogGuard modal(inDialog);
        int choice=MessageBoxW(hwnd,L"Keep this local draft for later?\n\nChoose No to permanently delete this draft.",L"DemoFrame",MB_YESNOCANCEL|MB_ICONQUESTION);
        if(choice!=IDYES && choice!=IDNO) return false;
        keep=choice==IDYES;
    }
    playing=false;reader.reset();safe.Reset();output.Reset();
    if(!keep) session->discard();
    session.reset();phase=Setup;
    notice=keep?L"Saved on this PC. Open Drafts to resume.":L"";
    return true;
}
void Studio::openReview() {
    style=Style{}; style.fill=false;
    reader=std::make_unique<VideoReader>(); reader->open(device.Get(),session->movie().wstring());
    index=0;playing=false;exported=false;keepDraft=false;
    if(!reader->next(safe)) throw std::runtime_error("This draft has no readable frames.");
    phase=Review; notice=L"";
    renderOutput();
    SetForegroundWindow(hwnd);
}
void Studio::renderOutput() {
    if(!safe || !session) return;
    output=renderer.compose(safe.Get(),session->events,session->timeAt(index),style,
        style.portrait?1080:1920,style.portrait?1920:1080);
    dirty=true;
}
void Studio::seek(int64_t frame) {
    frame=std::clamp<int64_t>(frame,0,session->frames-1);
    if(frame==index) return;
    if(frame<index || frame>index+5) {
        reader->seek(session->timeAt(frame));
        index=frame-1;
    }
    while(index<frame) {
        if(!reader->next(safe)) {playing=false; return;}
        ++index;
    }
    renderOutput();
}
void Studio::save() {
    playing=false;
    DialogGuard modal(inDialog);
    wchar_t name[4096]{};
    SYSTEMTIME s;GetLocalTime(&s);
    swprintf_s(name,L"DemoFrame-%04d%02d%02d-%02d%02d%02d-%s.mp4",s.wYear,s.wMonth,s.wDay,s.wHour,s.wMinute,s.wSecond,
        style.portrait?L"portrait":L"landscape");
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner=hwnd;dialog.lpstrFile=name;dialog.nMaxFile=DWORD(std::size(name));dialog.lpstrDefExt=L"mp4";
    dialog.lpstrFilter=L"MPEG-4 video (*.mp4)\0*.mp4\0";
    dialog.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    if(!GetSaveFileNameW(&dialog)) return;
    destination=name;
    if(destination.extension()!=L".mp4" && destination.extension()!=L".MP4")
        throw std::runtime_error("Choose an MP4 destination.");
    for(auto p=destination.parent_path();!p.empty();p=p.parent_path()) {
        if(fs::equivalent(p,Session::root())) throw std::runtime_error("Choose a destination outside the drafts folder.");
        if(p==p.root_path()) break;
    }
    exported=false;job=std::make_unique<ExportJob>();notice.clear();
    worker=std::jthread([this,options=style]{job->run(*session,options,destination);});
    phase=Exporting;
}

void Studio::button(Box b,Action a,const std::wstring& name,bool primary,bool enabled,const wchar_t* symbol){
    const bool hot=b.has(mx,my)&&enabled;
    ui.fill(b,!enabled?0x292a31:primary?(hot?0xd1bfff:accent):(hot?0x3b3c47:control),9);
    const Color fg=!enabled?0x797984:primary?0x21163e:ink;
    if(symbol) {
        ui.icon({b.x+8,b.y,24,b.h},symbol,15,fg);
        b.x+=20;b.w-=20;
    }
    ui.text(b,name,14,fg,true,1);
    if(symbol){b.x-=20;b.w+=20;}
    if(enabled) hits.push_back({b,a});
}
void Studio::segment(Box b,Action a,const std::wstring& name,bool active){
    if(active || b.has(mx,my)) ui.fill(b,active?0x413753:control,7);
    ui.text(b,name,14,active?0xe1d1ff:muted,true,1);
    hits.push_back({b,a});
}
void Studio::toggle(float y,Action a,const std::wstring& label,bool active,bool enabled) {
    Box b{730,y,262,34};
    ui.text(b,label,14,enabled?ink:muted,true);
    ui.fill({954,y+7,38,20},active?accent:0x42434c,10);
    ui.dot(active?982.f:964.f,y+17,7,active?0x2c1a47:muted);
    if(enabled) hits.push_back({b,a});
}
void Studio::emptyState() {
    ui.gradient({26,120,660,381},0x252238,0x181922,16);
    for(int i=0;i<28;++i) for(int j=0;j<15;++j){
        float dx=i-13.5f,dy=j-7.f;
        ui.dot(45+i*23.f,145+j*23.f,1,0xb0a0f0,std::min(.23f,.0015f*(dx*dx+dy*dy)));
    }
    auto transform=D2D1::Matrix3x2F::Scale(ui.scale,ui.scale);
    ui.dc->SetTransform(D2D1::Matrix3x2F::Rotation(-9,{354,231})*transform);
    ui.gradient({279,188,148,94},0x6554ad,0x9f74eb,11);
    ui.dc->SetTransform(D2D1::Matrix3x2F::Rotation(7,{366,240})*transform);
    ui.fill({302,200,144,88},0x0d0e14,11,.22f);
    ui.gradient({300,194,144,88},0xe1ceff,0x9584f1,11);
    ui.fill({305,199,134,78},0x302948,8);
    for(int i=0;i<3;i++) ui.dot(316.f+8*i,209,2.3f,0xd1c2f3);
    ui.line(305,217,439,217,0x5d507e);
    ui.gradient({313,224,53,44},0x7c62db,0xe8b2ed,5);
    ui.fill({374,227,52,5},0xe2ceff,2);
    ui.fill({374,239,38,4},0x9382bf,2);
    ui.fill({374,250,44,4},0x9382bf,2);
    ui.dc->SetTransform(transform);
    ui.dot(416,272,24,0x29213d,.4f);ui.dot(416,269,23,0xf1e9ff);
    ui.icon({395,248,42,42},L"\uE768",21,0x493473);
    ui.text({36,310,640,42},validSource?L"Waiting for a frame…":L"Choose what to record",25,ink,true,1);
    ui.text({36,352,640,29},full?L"Record one display, including visible notifications.":L"Keep the rest of your desktop out of the recording.",15,muted,false,1);
    button({260,406,192,44},Pick,full?L"Choose display":L"Choose window",true,true,full?L"\uE7F4":L"\uE737");
}
void Studio::preview() {
    bool review=phase==Review||phase==Exporting;
    ui.text({26,73,400,34},review?L"Your recording":L"Capture preview",20,ink,true);
    if(review || safe) {
        ui.dot(589,91,4,review?accent:0x6fdab4);
        ui.text({600,76,87,30},review?L"On this PC":L"Live preview",13,muted,true);
    }
    Box viewport{26,120,660,381};
    ui.fill(viewport,0x0b0c0f,14);
    if(review){
        if(output) ui.image(viewport.inset(5).fit(style.portrait?9.f/16:16.f/9),output.Get());
        Box play{26,517,42,42};
        ui.fill(play,control,10);
        ui.icon(play,playing?L"\uE769":L"\uE768",15,ink);
        timeline={83,520,451,35};
        const float pct=float(index)/std::max<int64_t>(1,session->frames-1);
        ui.fill({83,536,451,4},border,2);
        ui.fill({83,536,451*pct,4},accent,2);ui.dot(83+451*pct,538,6,accent);
        if(phase==Review) {hits.push_back({play,Play});hits.push_back({timeline,Seek});}
        ui.text({542,518,144,40},duration(session->timeAt(index))+L"  /  "+duration(session->timeAt(session->frames)),14,muted,false,2);
    } else {
        if(safe){
            video=viewport.inset(5).fit(float(sourceW)/sourceH);
            ui.image(video,safe.Get());
            for(int i=0;i<int(masks.size());++i) {
                auto& m=masks[i];Box b{video.x+m.x*video.w,video.y+m.y*video.h,m.w*video.w,m.h*video.h};
                ui.stroke(b,i==selected?0xe1d2ff:0xb0a6db,1,1.5f);
                if(i==selected) ui.fill({b.x+b.w-5,b.y+b.h-5,10,10},accent,2);
                if(b.w>24 && b.h>24){
                    ui.fill({b.x+3,b.y+3,18,18},accent,4);
                    ui.text({b.x+3,b.y+2,18,18},std::to_wstring(i+1),12,0x291945,true,1);
                }
            }
        } else emptyState();
        ui.icon({26,517,22,38},L"\uE72E",15,accent);
        ui.text({56,515,625,39},armed?L"Drag over the preview to draw a mask. Press Esc to cancel.":
            selected>=0?L"Drag to move the mask. Drag its bottom-right handle to resize.":
            full?L"Visible notifications are recorded unless covered by a fixed mask.":L"Only the selected window is captured. Masks stay fixed as you scroll.",
            14,muted);
    }
}
void Studio::setupPanel(){
    ui.text({730,88,265,30},L"Recording source",16,ink,true);
    ui.fill({730,127,262,41},page,9);
    segment({734,131,127,33},PickWindow,L"Window",!full);
    segment({861,131,127,33},PickDisplay,L"Full screen",full);
    Box src{730,181,262,42};
    ui.fill(src,control,8);ui.icon({738,181,25,42},full?L"\uE7F4":L"\uE737",16,muted);
    ui.text({769,181,188,42},validSource?source.name:(full?L"Select a display":L"Select a window"),14);
    ui.icon({960,181,27,42},L"\uE70D",12,muted);hits.push_back({src,Pick});
    ui.text({730,234,127,38},L"Frame rate",14,muted);
    button({871,236,121,34},Rate,std::to_wstring(fps)+L" fps   ▾");
    ui.line(730,289,992,289,border);
    ui.text({730,303,182,32},L"Privacy masks",16,ink,true);
    ui.text({928,303,64,32},std::to_wstring(masks.size())+L" / 3",14,muted,true,2);
    if(masks.empty()) {
        ui.text({730,342,260,22},L"Cover private areas before recording.",14,muted);
        ui.text({730,365,260,22},L"Solid masks hide the original pixels.",14,muted);
    } else {
        for(int i=0;i<int(masks.size());++i) segment({730+float(i)*47,346,40,33},Action(MaskOne+i),std::to_wstring(i+1),selected==i);
        if(selected>=0){
            button({872,345,78,35},Type,masks[selected].blur?L"Blur ▾":L"Solid ▾");
            Box remove{956,345,36,35};ui.fill(remove,control,8);
            ui.icon(remove,L"\uE74D",15,0xf4a9b8);hits.push_back({remove,Remove});
        }
    }
    bool can=safe && masks.size()<3;
    button({730,400,262,38},Add,armed?L"Cancel drawing":L"Add mask",false,can,L"\uE710");
    button({730,450,123,34},Taskbar,L"Taskbar",false,can);
    button({861,450,131,34},Notification,L"Notification",false,can);
    bool blur=std::any_of(masks.begin(),masks.end(),[](auto& m){return m.blur;});
    ui.text({730,504,265,22},blur?L"Blur can leave details readable.":L"Processed before saving.",13,blur?0xfbb985:muted,true);
    ui.text({730,526,265,22},blur?L"Use Solid for sensitive information.":L"No audio or cloud uploads.",13,muted);
}
void Studio::reviewPanel(){
    ui.text({730,87,265,30},L"Aspect ratio",16,ink,true);
    ui.fill({730,124,262,41},page,9);
    segment({734,128,127,33},Wide,L"16:9   Wide",!style.portrait);
    segment({861,128,127,33},Tall,L"9:16   Vertical",style.portrait);
    toggle(179,Fit,L"Fill & follow",style.fill,style.portrait);
    toggle(218,Zoom,L"Auto zoom",style.zoom,!style.fill);
    ui.text({730,259,130,35},L"Zoom level",14,muted);
    button({873,259,119,35},Magnify,style.zoomScale==1.65f?L"1.65×   ▾":(style.zoomScale<1.6f?L"1.5×   ▾":L"2.0×   ▾"),false,style.zoom);
    ui.text({730,304,130,35},L"Cursor size",14,muted);
    button({873,304,119,35},PointerSize,style.cursorScale==1.f?L"1.0×   ▾":(style.cursorScale==1.5f?L"1.5×   ▾":L"2.0×   ▾"));
    ui.line(730,360,992,360,border);
    ui.text({730,372,150,30},L"Background",15,ink,true);
    ui.text({867,372,125,30},themes[style.theme],14,muted,false,2);
    for(int i=0;i<5;++i) {
        Box b{732.f+i*54,416,42,38};ui.gradient(b,colors[i][0],colors[i][1],8);
        if(style.theme==i)ui.stroke(b.inset(-3),ink,10,1.5f);
        hits.push_back({b,Action(ThemeOne+i)});
    }
    ui.line(730,475,992,475,border);
    toggle(490,Mark,L"Watermark",style.watermark);
    ui.text({730,527,265,22},L"Optional during the private beta.",13,muted);
}
void Studio::mini(){
    ui.fill({0,0,miniW,miniH},panel,0);
    ui.dot(24,31,6,phase==Recording?0xff657c:accent);
    if(phase==Countdown) {
        auto seconds=std::max<int64_t>(1,(tickAt-clockUs()+999999)/1000000);
        ui.text({43,8,170,46},L"Starting in "+std::to_wstring(seconds),17,ink,true);
        button({217,11,101,40},StartStop,L"Cancel");
    } else {
        const bool stale=phase==Recording && lastCapture && clockUs()-lastCapture>5000000;
        ui.text({43,8,102,46},stale?L"No updates":duration(session->timeAt(session->frames)),stale?14.f:18.f,stale?0xffcb8a:ink,true);
        button({133,11,88,40},Pause,phase==Paused?L"Resume":L"Pause");
        button({230,11,88,40},StartStop,L"Stop",true);
    }
}
void Studio::draw() {
    if(!ready || IsIconic(hwnd)) return;
    dirty=false;hits.clear();
    ui.begin(compact()?float(miniW):float(W));
    if(compact()){mini();ui.present();return;}
    ui.gradient({26,16,32,32},0xd3b9ff,0x986bfa,9);
    ui.icon({27,16,32,32},L"\uE768",17,0x1c122b);
    ui.text({69,10,128,44},L"DemoFrame",21,ink,true);
    ui.fill({198,21,48,22},0x332b44,6);ui.text({198,20,48,22},L"BETA",11,accent,true,1);
    bool review=phase==Review || phase==Exporting;
    if(!review) {
        button({839,14,116,36},Drafts,L"Drafts",false,true,L"\uE8B7");
        Box settingsBox{966,14,47,36};ui.fill(settingsBox,settingsBox.has(mx,my)?border:control,9);
        ui.icon(settingsBox,L"\uE713",17);hits.push_back({settingsBox,Settings});
    }else if(phase==Review) button({822,14,191,36},Back,L"New recording",false,true,L"\uE72B");
    ui.line(26,63,1014,63,0x28292f);
    ui.fill({708,72,306,495},panel,16);ui.stroke({708,72,306,495},0x2a2b32,16);
    preview();
    if(review) reviewPanel(); else setupPanel();
    ui.line(26,583,1014,583,0x28292f);
    if(phase==Exporting) {
        hits.clear();
        ui.text({27,596,210,43},L"Exporting   "+std::to_wstring(job->progress.load())+L"%",15,ink,true);
        ui.fill({222,614,540,6},border,3);
        ui.fill({222,614,job->progress.load()*5.4f,6},accent,3);
        button({815,596,198,46},Cancel,job->cancel?L"Cancelling…":L"Cancel",false,!job->cancel);
    }else{
        std::wstring details=review?(style.portrait?L"1080 × 1920":L"1920 × 1080"):L"1080p";
        details+=L"    ·    "+std::to_wstring(review?session->fps:fps)+L" fps    ·    MP4";
        if(!review) details+=L"    ·    ~14.4 GB / hour";
        else if(exported) details+=keepDraft?L"    ·    Draft kept":L"    ·    Draft clears on close";
        ui.text({27,589,737,31},notice.empty()?details:notice,14,notice.empty()?ink:accent,true);
        std::wstring lower=review?(exported?(keepDraft?L"Your local draft will be kept.":L"Export again or choose Keep draft before closing."):L"Export multiple versions from this recording."):
            shortcutOk?L"Record / pause    "+std::wstring(shortcuts[shortcut]):L"Set shortcuts using the settings menu.";
        ui.text({27,616,530,25},lower,13,muted);
        if(exported && review) button({607,603,164,35},Drafts,keepDraft?L"Draft kept":L"Keep draft",false,!keepDraft);
        button({790,596,224,46},review?Save:StartStop,review?L"Export MP4":L"Start recording",
                true,review||(safe&&!armed),review?L"\uE74E":L"\uE7C8");
    }
    ui.present();
}

void Studio::doAction(Action a) {
    if(inDialog || (phase==Exporting && a!=Cancel)) return;
    dirty=true;
    if(a!=Cancel) notice.clear();
    switch(a) {
    case PickWindow: case PickDisplay:
        if(full!=(a==PickDisplay)) {closeSource();full=a==PickDisplay;}
        if(!validSource) choose();
        return;
    case Pick: choose();return;
    case StartStop:
        if(compact()) stop();
        else if(phase==Setup) countdown();
        return;
    case Pause: pause();return;
    case Settings: settings();return;
    case Drafts:
        if(phase==Review) {keepDraft=true;notice=L"Draft will be kept on this PC.";}
        else chooseDraft();
        return;
    case Rate: {
        Popup m;m.add(1,L"60 fps",fps==60);m.add(2,L"30 fps",fps==30);
        int n=m.pick(hwnd); if(n) {fps=n==1?60:30;rateSelected=true;}
        return;
    }
    case Add: armed=!armed;return;
    case Taskbar:case Notification:
        if(masks.size()<3) {
            masks.push_back(a==Taskbar?Mask{0,.935f,1,.065f,false}:Mask{.72f,.70f,.28f,.30f,false});
            selected=int(masks.size())-1;armed=false;renderSafe();
        }
        return;
    case MaskOne:case MaskTwo:case MaskThree:selected=a-MaskOne;armed=false;return;
    case Type: {
        if(selected<0) return;
        Popup menu;menu.add(1,L"Solid",!masks.at(selected).blur);menu.add(2,L"Strong blur",masks.at(selected).blur);
        int n=menu.pick(hwnd);if(n) {masks.at(selected).blur=n==2;renderSafe();}return;
    }
    case Remove:
        if(selected>=0 && selected<int(masks.size())){
            masks.erase(masks.begin()+selected);selected=int(masks.size())-1;
            armed=false;renderSafe();
        }
        return;
    case Back:releaseDraft();return;
    case Play:
        if(index>=session->frames-1) seek(0);
        playing=!playing;playStart=clockUs()-session->timeAt(index);return;
    case Seek:playing=false;drag=Scrub;SetCapture(hwnd);input(mx,my,false);return;
    case Save:save();return;
    case Cancel:job->cancel=true;return;
    case Wide:case Tall:
        style.portrait=a==Tall;style.fill=style.portrait;style.zoom=!style.fill;break;
    case Fit: style.fill=!style.fill;style.zoom=!style.fill;break;
    case Zoom: style.zoom=!style.zoom;break;
    case Magnify:case PointerSize:{
        Popup menu;
        bool zoom=a==Magnify;
        float& value=zoom?style.zoomScale:style.cursorScale;
        const float levels[]={zoom?1.5f:1.f,zoom?1.65f:1.5f,2.f};
        menu.add(1,zoom?L"1.5×":L"1.0×",value==levels[0]);
        menu.add(2,zoom?L"1.65×":L"1.5×",value==levels[1]);
        menu.add(3,L"2.0×",value==levels[2]);
        int n=menu.pick(hwnd);if(n) value=levels[n-1];break;
    }
    case Mark:style.watermark=!style.watermark;break;
    case ThemeOne:case ThemeTwo:case ThemeThree:case ThemeFour:case ThemeFive:
        style.theme=a-ThemeOne;break;
    default:return;
    }
    renderOutput();
}
void Studio::input(float x,float y,bool down) {
    mx=x;my=y;dirty=true;
    Action action=None;
    for(const auto& hit:hits) if(hit.box.has(x,y)) action=hit.action;
    if(down && action!=None && drag==NoDrag) {doAction(action);return;}
    if(drag==Scrub){
        if(phase==Review) seek(int64_t(std::clamp((x-timeline.x)/timeline.w,0.f,1.f)*(session->frames-1)));
        return;
    }
    bool onFrame=phase==Setup && safe && video.has(x,y);
    LPCWSTR cursor=action==None?IDC_ARROW:IDC_HAND;
    if(onFrame || drag!=NoDrag) {
        float px=std::clamp((x-video.x)/video.w,0.f,1.f);
        float py=std::clamp((y-video.y)/video.h,0.f,1.f);
        if(drag==NoDrag) {
            int hit=-1;bool resize=false;
            if(armed) cursor=IDC_CROSS;
            else for(int i=int(masks.size())-1;i>=0;--i){
                auto m=masks[i];
                resize=std::abs((px-m.x-m.w)*video.w)<9 && std::abs((py-m.y-m.h)*video.h)<9;
                if(resize || (px>=m.x && px<=m.x+m.w && py>=m.y && py<=m.y+m.h)) {
                    cursor=resize?IDC_SIZENWSE:IDC_SIZEALL;hit=i;break;
                }
            }
            if(down){
                ax=px;ay=py;
                if(armed && masks.size()<3) {
                    drag=NewMask;armed=false;
                    selected=int(masks.size());masks.push_back({px,py,0,0,false});
                }else if(hit>=0) {
                    drag=resize?ResizeMask:MoveMask;selected=hit;original=masks[hit];
                }
                if(drag!=NoDrag) SetCapture(hwnd);
            }
        } else {
            auto& m=masks.at(selected);
            if(drag==NewMask) {
                if(px==ax || py==ay) return;
                m={std::min(px,ax),std::min(py,ay),std::abs(px-ax),std::abs(py-ay),false};
                cursor=IDC_CROSS;
            }else if(drag==MoveMask) {
                m.x=std::clamp(original.x+px-ax,0.f,1.f-m.w);
                m.y=std::clamp(original.y+py-ay,0.f,1.f-m.h);
                cursor=IDC_SIZEALL;
            }else if(drag==ResizeMask) {
                m.w=std::min(1.f-m.x,std::max(.01f,px-m.x));
                m.h=std::min(1.f-m.y,std::max(.01f,py-m.y));
                cursor=IDC_SIZENWSE;
            }
            renderSafe();
        }
    }
    SetCursor(LoadCursorW(nullptr,cursor));
}
void Studio::tick() {
    const auto now=clockUs();
    if(phase==Exporting) {
        if(job->done) {
            worker.join();
            phase=Review;
            if(!job->error.empty()) notice=job->error;
            else if(job->progress==100) {exported=true;notice=L"Saved  ·  "+destination.filename().wstring()+(keepDraft?L"":L"   ·   Draft clears on close");}
            else notice=L"Export cancelled. Your draft is intact.";
            job.reset();dirty=true;
        }else if(now>=paintAt) {paintAt=now+80000;dirty=true;}
    }else if(phase==Review && playing){
        auto target=(now-playStart)*session->fps/1000000;
        if(target>=session->frames) {target=session->frames-1;playing=false;dirty=true;}
        seek(target);
    }else if(validSource) {
        bool recording=phase==Recording;
        if(recording && origin && now>=sampleAt) {
            if(now-lastCapture>5000000) session->pointer({now-origin,0,0,-1});
            else session->pointer(mouse.sample(source,masks,now-origin));
            sampleAt=now+8000;
        }
        const bool due=recording && (!origin || now-origin>=session->timeAt(session->frames));
        if(due || (!recording && now>=pollAt)) {
            pollAt=now+33333;
            int64_t qpc=0;
            bool fresh=false;
            if(phase==Countdown || phase==Paused) capture.validate();
            else fresh=capture.poll(raw,qpc);
            if(fresh && !recording) {
                if(!lastCapture) notice=fps==30?L"30 fps selected. You can change it under Frame rate.":L"";
                lastCapture=qpc;
                renderSafe();
            }
            if(!capture.problem().empty()) {
                auto reason=capture.problem();
                if(compact()) stop();
                if(phase==Setup) closeSource();
                notice=reason;dirty=true;return;
            }
            if(phase==Setup && !safe && now-tickAt>5000000) throw std::runtime_error("No readable frames. Check permissions or select a different window.");
            if(due) {
                // A new capture pool and a QPC fence keep pre-roll and paused images
                // out of both the video and the input track, even on a static desktop.
                if(!origin) {
                    if(!fresh || qpc<segmentBoundary) {
                        raw.Reset();
                        if(now-segmentBoundary>3000000) throw std::runtime_error("No fresh frame after starting capture.");
                        return;
                    }
                    origin=std::min(now,qpc)-session->timeAt(session->frames);
                    mouse.start(hwnd);
                }
                if(now-origin-session->timeAt(session->frames)>1500000) {
                    stop();notice=L"Encoder fell behind. Saved the completed portion. Try 30 fps.";return;
                }
                // Keep old presentation slots on the previous protected frame.
                // protect() reuses its target, so catch up before replacing it.
                if(fresh) {
                    const auto boundary=std::min(qpc,now)-origin-500000/fps;
                    while(safe && session->timeAt(session->frames)<boundary)
                        session->append(safe.Get());
                    safe=renderer.protect(raw.Get(),masks,sourceW,sourceH);
                    raw.Reset();
                    lastCapture=qpc;
                }
                if(session->timeAt(session->frames)<=now-origin) session->append(safe.Get());
            }
        }
        if(phase==Countdown && now>=tickAt) start();
        if(compact() && now>=paintAt) {dirty=true;paintAt=now+100000;}
    }
    if(dirty&&!IsIconic(hwnd)) draw();
}
void Studio::fail(const std::wstring& message) {
    playing=false;dirty=true;
    if(phase==Exporting) {job->cancel=true;return;}
    if(compact()) {
        try{stop();}catch(...){}
    }
    if(phase==Setup) {
        try{mouse.stop();closeSource();}catch(...){}
        if(session) {try {if(!session->frames && session->writer) session->discard(); else session->finish();} catch(...) {} session.reset();}
    }
    notice=message;
}
LRESULT Studio::message(UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_ERASEBKGND:return 1;
    case WM_PAINT:{PAINTSTRUCT ps;BeginPaint(hwnd,&ps);EndPaint(hwnd,&ps);dirty=true;return 0;}
    case WM_SIZE:dirty=true;return 0;
    case WM_DPICHANGED:{
        if(!ready) break;
        auto r=*reinterpret_cast<RECT*>(lp);
        auto s=mainSize(LOWORD(wp),area(hwnd));
        SetWindowPos(hwnd,nullptr,r.left,r.top,compact()?MulDiv(miniW,LOWORD(wp),96):s.right,
            compact()?MulDiv(miniH,LOWORD(wp),96):s.bottom,SWP_NOZORDER|SWP_NOACTIVATE);
        return 0;
    }
    case WM_HOTKEY:
        if(!inDialog && drag==NoDrag) doAction(wp==1?StartStop:Pause);
        return 0;
    case WM_WTSSESSION_CHANGE:
        if(wp==WTS_SESSION_LOCK || wp==WTS_CONSOLE_DISCONNECT || wp==WTS_REMOTE_DISCONNECT) {
            if(phase==Recording) pause();
            else if(phase==Countdown) stop();
        }
        return 0;
    case WM_POWERBROADCAST:
        if(wp==PBT_APMSUSPEND) {
            if(phase==Recording) pause();
            else if(phase==Countdown) stop();
        }
        return TRUE;
    case WM_INPUT:
        if(phase==Recording && origin){
            int action=mouse.onInput(lp);
            if(action>0){
                // Check both the queued physical point and the current position.
                // Never relocate an old private click to a later public cursor position.
                auto now=clockUs();
                DWORD lag=GetTickCount()-DWORD(GetMessageTime());
                auto at=now-int64_t(lag)*1000;
                if(lag<=33 && at>=segmentBoundary && now-lastCapture<=5000000) {
                    auto pos=GetMessagePos();
                    auto click=mouse.sampleAt(source,masks,at-origin,action,{GET_X_LPARAM(pos),GET_Y_LPARAM(pos)});
                    if(mouse.sample(source,masks,now-origin).buttons<0) click={at-origin,0,0,-1};
                    session->pointer(click);
                }
            }
        }
        break;
    case WM_KEYDOWN:
        if(inDialog || phase==Exporting) break;
        if(wp==VK_ESCAPE){
            if(phase==Countdown) stop();
            if(drag==NewMask && selected>=0) {masks.pop_back();selected=int(masks.size())-1;}
            if(drag==MoveMask || drag==ResizeMask) masks.at(selected)=original;
            drag=NoDrag;armed=false;ReleaseCapture();
            if(phase==Setup) renderSafe();
            dirty=true;
        }else if(wp==VK_SPACE && phase==Review)doAction(Play);
        else if(wp==VK_DELETE && phase==Setup && drag==NoDrag) doAction(Remove);
        return 0;
    case WM_MOUSEMOVE:case WM_LBUTTONDOWN:
        if(!ready || inDialog) break;
        if(compact() && msg==WM_LBUTTONDOWN && GET_X_LPARAM(lp)/ui.scale<127) {
            barOffset={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};drag=MoveBar;SetCapture(hwnd);return 0;
        }
        if(drag==MoveBar) {
            POINT p{};GetCursorPos(&p);
            SetWindowPos(hwnd,nullptr,p.x-barOffset.x,p.y-barOffset.y,0,0,SWP_NOACTIVATE|SWP_NOSIZE|SWP_NOZORDER);return 0;
        }
        input(GET_X_LPARAM(lp)/ui.scale,GET_Y_LPARAM(lp)/ui.scale,msg==WM_LBUTTONDOWN);
        return 0;
    case WM_LBUTTONUP:case WM_CAPTURECHANGED:
        if(drag==NewMask && selected>=0) {
            auto m=masks.at(selected);
            if(m.w*video.w<4 || m.h*video.h<4){
                masks.pop_back();selected=int(masks.size())-1;renderSafe();notice=L"Drag a larger mask on the preview.";
            }
        }
        drag=NoDrag;
        if(msg==WM_LBUTTONUP && GetCapture()==hwnd) ReleaseCapture();
        return 0;
    case WM_CLOSE:
        if(inDialog) return 0;
        if(compact()) {stop();return 0;}
        if(phase==Exporting) {job->cancel=true;return 0;}
        if(phase==Review && !releaseDraft()) return 0;
        DestroyWindow(hwnd);return 0;
    case WM_DESTROY:
        WTSUnRegisterSessionNotification(hwnd);
        UnregisterHotKey(hwnd,1);UnregisterHotKey(hwnd,2);PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
LRESULT CALLBACK Studio::dispatch(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    auto app=reinterpret_cast<Studio*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_NCCREATE){
        app=static_cast<Studio*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        app->hwnd=hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(app));
    }
    if(!app) return DefWindowProcW(hwnd,msg,wp,lp);
    try{return app->message(msg,wp,lp);}
    catch(const std::exception& e){app->fail(explain(e));}
    catch(...){app->fail(L"Windows could not complete this action.");}
    return 0;
}
int Studio::run() {
    MSG message{};
    for(;;) {
        while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
            if(message.message==WM_QUIT) return static_cast<int>(message.wParam);
            TranslateMessage(&message);DispatchMessageW(&message);
        }
        try{tick();}
        catch(const std::exception& e){fail(explain(e));}
        catch(...){fail(L"Recording interrupted. Check available storage and capture permissions.");}
        const DWORD wait=phase==Recording||playing?2:(compact()||validSource||phase==Exporting?12:INFINITE);
        MsgWaitForMultipleObjectsEx(0,nullptr,dirty && !IsIconic(hwnd)?1:wait,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
    }
}
}
