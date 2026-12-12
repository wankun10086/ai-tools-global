#pragma once
#include "Canvas.h"
#include "capture/Capture.h"
#include <thread>

namespace df {
class Studio {
    enum Phase { Setup, Countdown, Recording, Paused, Review, Exporting };
    enum Action {
        None, PickWindow, PickDisplay, Pick, StartStop, Pause, Settings, Drafts, Rate,
        Add, Taskbar, Notification, Type, Remove, MaskOne, MaskTwo, MaskThree,
        Back, Play, Seek, Wide, Tall, Fit, Zoom, Magnify, PointerSize, Mark,
        Save, Cancel, ThemeOne, ThemeTwo, ThemeThree, ThemeFour, ThemeFive
    };
    enum Drag { NoDrag, NewMask, MoveMask, ResizeMask, Scrub, MoveBar };
    struct Hit { Box box; Action action; };
    HWND hwnd{};
    Canvas ui;
    ComPtr<ID3D11Device> device;
    Renderer renderer;
    Capture capture;
    Mouse mouse;
    Source source;
    bool full=false,armed=false,dirty=true,ready=false,inDialog=false,playing=false,exported=false;
    bool validSource=false,canExclude=false,keepDraft=false;
    POINT barOffset{};
    int64_t segmentBoundary=0;
    int fps=60,selected=-1,shortcut=0;
    bool shortcutOk=false,rateSelected=false;
    Phase phase=Setup;
    Drag drag=NoDrag;
    Style style;
    std::vector<Hit> hits;
    std::vector<Mask> masks;
    Mask original{};
    Box video{},timeline{};
    float mx=-1,my=-1,ax=0,ay=0;
    ComPtr<ID3D11Texture2D> raw,safe,output;
    int64_t origin=0,tickAt=0,pollAt=0,sampleAt=0,paintAt=0,index=0,playStart=0,lastCapture=0;
    int sourceW{},sourceH{};
    std::unique_ptr<Session> session;
    std::unique_ptr<VideoReader> reader;
    std::unique_ptr<ExportJob> job;
    std::jthread worker;
    RECT placement{};
    std::wstring notice;
    fs::path destination;
    bool compact() const {return phase==Recording || phase==Paused || phase==Countdown;}
    void showCompact(bool compactMode);
    void setupSource();
    void prepare(bool recording);
    void renderSafe();
    void closeSource();
    void choose();
    void chooseDraft();
    void countdown();
    void start();
    void startSegment();
    void pause();
    void stop();
    void openReview();
    bool releaseDraft();
    void renderOutput();
    void seek(int64_t frame);
    void save();
    void hotkeys();
    void settings();
    void draw();
    void preview();
    void setupPanel();
    void reviewPanel();
    void mini();
    void emptyState();
    void button(Box,Action,const std::wstring&,bool primary=false,bool enabled=true,const wchar_t* symbol=nullptr);
    void segment(Box,Action,const std::wstring&,bool active);
    void toggle(float,Action,const std::wstring&,bool active,bool enabled=true);
    void input(float x,float y,bool down);
    void doAction(Action action);
    void fail(const std::wstring&);
    LRESULT message(UINT,WPARAM,LPARAM);
    static LRESULT CALLBACK dispatch(HWND,UINT,WPARAM,LPARAM);
public:
    friend int verifyStudio(const fs::path&);
    ~Studio();
    void init(HINSTANCE);
    void tick();
    int run();
};
int verifyWindow(const fs::path& output);
int verifyStudio(const fs::path& output);
int soak(const fs::path& output,int seconds);
int liveTest(const fs::path& output,int seconds);
}
