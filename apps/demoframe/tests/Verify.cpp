#include "Session.h"
#include "render/Motion.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <random>
#include <filesystem>
#include <objidl.h>
// Some Windows SDK versions use unqualified min/max in GDI+ headers.
using std::max;
using std::min;
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")

namespace df {
namespace {
constexpr int width = 1920, height = 1080, fps = 60, frameCount = 6*fps;
using Pixels = std::vector<uint32_t>;

void expect(bool pass, const char* what) {
    if (!pass) throw std::runtime_error(what);
}
float ease(float x) {
    x = std::clamp(x,0.f,1.f);
    return x*x*(3.f-2.f*x);
}

void verifyMotion() {
    const std::vector<Pointer> events{
        {0,.5f,.6f,0},{100'000,.95f,.25f,1},{350'000,.95f,.25f,0},
        {500'000,.99f,.3f,0},{1'000'000,.99f,.3f,0},{3'400'000,.01f,.02f,2},
        {3'450'000,0,0,-1},{3'455'000,.8f,.8f,0}};
    Style style;
    MotionTrack track;
    auto at = [&](int64_t t) { return track.sample(events,t,style,16.f/9,9.f/16); };
    expect(at(0).zoom == 1.f && at(100'000).button == 1,"Click timestamp mismatch");
    expect(at(50'000).zoom > 1.f && at(50'000).button == 0 &&
           at(260'000).zoom < style.zoomScale && at(420'000).zoom == style.zoomScale,
           "Missing 100 ms anticipation or 420 ms zoom ramp");
    expect(at(419'999).button == 1 && at(420'000).button == 0,"Wrong click ripple lifetime");
    expect(std::abs(at(2'500'000).zoom - style.zoomScale) < .001f,"Zoom released too early");
    expect(at(2'700'000).zoom > at(2'950'000).zoom && at(2'950'000).zoom > 1 &&
           at(3'100'000).zoom == 1,"Idle zoom did not ease out over 600 ms");
    expect(at(3'400'000).button == 2 && at(3'450'000).cursorX < 0 &&
           at(3'455'000).button == 0 && at(3'755'000).cursorX == .8f &&
           std::abs(at(3'455'000).centerX-at(3'450'000).centerX) < .01f,
           "Hidden path was bridged or caused a camera jump");
    for (int64_t t = 0; t < 4'000'000; t += 10'000) {
        auto m = at(t);
        expect(m.centerX-.5f*m.width >= -.001f && m.centerX+.5f*m.width <= 1.001f &&
               m.centerY-.5f*m.height >= -.001f && m.centerY+.5f*m.height <= 1.001f,
               "Crop outside source bounds");
        expect(m.cursorX < 0 || (std::abs(m.centerX-m.cursorX) <= .5f*m.width+.001f &&
                                 std::abs(m.centerY-m.cursorY) <= .5f*m.height+.001f),
               "Cursor outside portrait crop");
    }
    style.portrait = true;
    expect(at(600'000).zoom == 1.f && at(600'000).width < .33f,"Portrait applied a second zoom");
    style.zoom = style.fill = false;
    expect(at(600'000).width == 1.f && at(600'000).height == 1.f,"Fit mode cropped content");
    const std::vector<Pointer> sequence{{0,.5f,.5f,0},{500'000,.5f,.5f,1},
        {1'000'000,.58f,.6f,0},{1'250'000,.43f,.6f,1},{1'750'000,.705f,.6f,0}};
    style.portrait = false;
    style.zoom = true;
    auto shot = [&](int64_t t) { return track.sample(sequence,t,style,16.f/9,16.f/9); };
    expect(shot(400'000).zoom == 1.f && shot(450'000).zoom > 1.f,
           "Zoom anticipation not aligned to the next click");
    expect(shot(1'000'000).centerX == .5f && shot(1'400'000).centerX == .5f &&
           shot(1'400'000).centerY == .5f && shot(1'400'000).zoom == style.zoomScale,
           "Repeated actions moved the camera inside the safe area");
    const auto mid = shot(1'830'000);
    expect(mid.centerX > shot(1'750'000).centerX && mid.centerX < shot(2'100'000).centerX &&
           std::abs(mid.cursorX-mid.centerX) <= .30f*mid.width+.001f &&
           mid.centerX == shot(1'830'000).centerX,"Damped pan or reverse seek mismatch");
}

struct Frames {
    ID3D11Device* device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> input;
    int w, h;
    Frames(ID3D11Device* d, int x, int y) : device(d), w(x), h(y) {
        d->GetImmediateContext(&context);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = x; desc.Height = y; desc.SampleDesc.Count = 1;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        check(d->CreateTexture2D(&desc,nullptr,&input),"Create synthetic input");
    }
    void upload(const Pixels& pixels) {
        expect(pixels.size() == size_t(w)*h,"Unexpected test image size");
        context->UpdateSubresource(input.Get(),0,nullptr,pixels.data(),w*4,0);
    }
    Pixels read(ID3D11Texture2D* surface) {
        D3D11_TEXTURE2D_DESC desc{};
        surface->GetDesc(&desc);
        desc.BindFlags = 0;
        desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        desc.Usage = D3D11_USAGE_STAGING;
        ComPtr<ID3D11Texture2D> staging;
        check(device->CreateTexture2D(&desc,nullptr,&staging),"Create readback");
        context->CopyResource(staging.Get(),surface);
        Pixels out(size_t(desc.Width)*desc.Height);
        D3D11_MAPPED_SUBRESOURCE map{};
        check(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&map),"Map test frame");
        for (UINT row = 0; row < desc.Height; ++row)
            std::memcpy(out.data()+size_t(row)*desc.Width,
                        static_cast<const BYTE*>(map.pData)+size_t(row)*map.RowPitch,desc.Width*4);
        context->Unmap(staging.Get(),0);
        return out;
    }
};

void verifyPrivacy(ID3D11Device* d, Renderer& renderer) {
    constexpr int w = 263, h = 137;
    Frames gpu(d,w,h);
    const std::vector<Mask> masks{
        {31.25f/w,26.5f/h,82.5f/w,75.75f/h,false},
        {95.f/w,41.f/h,70.f/w,80.f/h,true},
        {240.f/w,110.f/h,23.f/w,27.f/h,false}};
    constexpr uint32_t clear = 0xffdbead5u;
    Pixels pixels(w*h,clear);
    std::mt19937 random(5321);
    // Only masked pixels change. Any output difference at any coordinate
    // proves a leak, including bilinear edges and the overlapping blur.
    for (auto [ow,oh] : {std::pair{w,h},std::pair{146,82},std::pair{382,218}}) {
        Pixels reference;
        for (int round = 0; round < 5; ++round) {
            for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x)
                if ((x >= 31 && x <= 113 && y >= 26 && y <= 102) || (x >= 240 && y >= 110))
                    pixels[y*w+x] = random() | 0xff000000u;
            gpu.upload(pixels);
            auto protectedFrame = renderer.protect(gpu.input.Get(),masks,ow,oh);
            auto result = gpu.read(protectedFrame.Get());
            expect(result.front() == clear && result.back() != clear,"Mask/control pixels missing");
            if (!round) reference = result;
            else expect(reference == result,"Random pixels escaped the solid privacy mask");
        }
    }
    std::vector<Mask> invalid = masks;
    invalid[0].w = -1.f;
    bool rejected = false;
    try { renderer.protect(gpu.input.Get(),invalid,w,h); }
    catch (const std::runtime_error&) { rejected = true; }
    expect(rejected,"Invalid mask passed validation");

    for (int i = 0; i < w*h; ++i) pixels[i] = i%2 ? 0xffffffffu : 0xff000000u;
    gpu.upload(pixels);
    auto blurred = renderer.protect(gpu.input.Get(),{{0,0,1,1,true}},w,h);
    auto data = gpu.read(blurred.Get());
    for (int y = 40; y < 90; ++y) for (int x = 40; x < 180; ++x) {
        auto v = data[y*w+x] & 255;
        expect(v > 30 && v < 220,"Blur retained high-frequency detail");
    }
    Pixels baseline;
    Style style;
    style.watermark = false;
    for (int theme = 0; theme < 5; ++theme) {
        style.theme = theme;
        auto output = renderer.compose(blurred.Get(),{},0,style,480,270);
        auto result = gpu.read(output.Get());
        expect(baseline.empty() || baseline.front() != result.front(),"Missing gradient theme");
        baseline = std::move(result);
    }
    style.watermark = true;
    auto watermarked = renderer.compose(blurred.Get(),{},0,style,480,270);
    expect(baseline != gpu.read(watermarked.Get()),"Missing watermark");
}

namespace gd = Gdiplus;
struct DrawingRuntime {
    ULONG_PTR token{};
    DrawingRuntime() {
        gd::GdiplusStartupInput startup;
        expect(gd::GdiplusStartup(&token,&startup,nullptr) == gd::Ok,"Cannot start GDI+");
    }
    ~DrawingRuntime() { gd::GdiplusShutdown(token); }
};

// A local, fictional analytics workspace. Rasterize the stills once and
// animate the data change and the selected chart point without a browser.
struct Dashboard {
    Pixels pixels = Pixels(width*height);
    gd::Bitmap bitmap{width,height,width*4,PixelFormat32bppARGB,reinterpret_cast<BYTE*>(pixels.data())};
    gd::Graphics g{&bitmap};
    static constexpr uint32_t ink=0x19233c, dim=0x68748d, line=0xe5eaf3, violet=0x654ae9, teal=0x079b81;
    static gd::Color rgb(uint32_t v) { return gd::Color(0xff000000u | v); }
    void box(int x,int y,int w,int h,int r,uint32_t c) {
        gd::SolidBrush brush(rgb(c));
        if (!r) { g.FillRectangle(&brush,x,y,w,h); return; }
        gd::GraphicsPath path;
        const int d = r*2;
        path.AddArc(x,y,d,d,180.f,90.f); path.AddArc(x+w-d,y,d,d,270.f,90.f);
        path.AddArc(x+w-d,y+h-d,d,d,0.f,90.f); path.AddArc(x,y+h-d,d,d,90.f,90.f);
        path.CloseFigure();
        g.FillPath(&brush,&path);
    }
    void circle(int x,int y,int r,uint32_t color) {
        gd::SolidBrush brush(rgb(color));
        g.FillEllipse(&brush,x-r,y-r,2*r,2*r);
    }
    void text(int x,int y,const wchar_t* s,int size,uint32_t color,bool bold=false) {
        gd::Font font(L"Segoe UI",float(size),bold?gd::FontStyleBold:gd::FontStyleRegular,gd::UnitPixel);
        gd::SolidBrush brush(rgb(color));
        g.DrawString(s,-1,&font,gd::PointF(float(x),float(y)),&brush);
    }
    void card(int x,int y,int w,int h) {
        box(x-1,y-1,w+2,h+5,23,0xe6eaf3);
        box(x,y,w,h,22,0xffffff);
    }
    void plot(bool month, bool hover) {
        constexpr int x=334,y=416;
        card(x,y,986,604);
        text(x+36,y+28,L"Visitor activity",32,ink,true);
        text(x+36,y+82,L"Unique visitors",22,dim);
        box(1014,448,268,58,13,0xf0f2f8);
        box(month ? 1106 : 1019,453,84,48,10,0xffffff);
        text(1043,461,L"7D",21,month?dim:violet,true);
        text(1125,461,L"30D",21,month?violet:dim,true);
        text(1211,461,L"90D",21,dim,true);
        const wchar_t* ticks[] = {L"6k",L"4k",L"2k",L"0"};
        for (int i=0;i<4;++i) {
            box(444,575+109*i,831,2,0,0xeff1f7);
            text(374,557+109*i,ticks[i],21,dim);
        }
        const wchar_t* week[] = {L"Jun 24",L"Jun 25",L"Jun 26",L"Jun 27",L"Jun 28",L"Jun 29",L"Jun 30"};
        const wchar_t* whole[] = {L"Jun 1",L"Jun 5",L"Jun 10",L"Jun 15",L"Jun 20",L"Jun 25",L"Jun 30"};
        for (int i=0;i<7;++i) text(416+136*i,936,month?whole[i]:week[i],21,dim);
        constexpr int a[] = {821,802,733,758,728,743,696,741,771,728,659,688,668};
        constexpr int b[] = {857,806,811,764,777,701,724,654,680,631,672,645,580};
        std::array<gd::Point,13> pts;
        for (int i = 0; i < 13; ++i) pts[i] = gd::Point(444+i*69,month?b[i]:a[i]);
        gd::GraphicsPath curve;
        curve.AddCurve(pts.data(),13,.42f);
        gd::GraphicsPath area;
        area.AddPath(&curve,FALSE);
        area.AddLine(1272,902,444,902);
        area.CloseFigure();
        gd::LinearGradientBrush tint(gd::Point(0,550),gd::Point(0,925),rgb(0xd0c6ff),rgb(0xfdfcff));
        g.FillPath(&tint,&area);
        gd::Pen pen(rgb(violet),6.f);
        g.DrawPath(&pen,&curve);
        circle(1272,pts.back().Y,10,0xffffff);
        circle(1272,pts.back().Y,8,violet);
        if (hover) {
            box(995,575,2,326,0,0xb6b0df);
            circle(996,680,15,0xffffff);
            circle(996,680,10,violet);
            box(877,534,238,111,16,ink);
            text(899,546,L"Jun 20",21,0xc9d3ed);
            text(899,578,L"4,074 visitors",26,0xffffff,true);
        }
    }
    void draw(bool month, bool hover) {
        g.SetSmoothingMode(gd::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(gd::TextRenderingHintAntiAliasGridFit);
        g.Clear(rgb(0xf5f7fb));
        box(0,0,276,height,0,0x192138);
        box(36,43,54,54,17,0x7764fa);
        circle(63,70,16,0xffffff); circle(63,70,10,0x7764fa);
        circle(76,58,6,0x72f1cd);
        text(104,41,L"Orbit",38,0xffffff,true);
        text(36,178,L"WORKSPACE",17,0x9ba8c8,true);
        const wchar_t* nav[] = {L"Overview",L"Audience",L"Acquisition",L"Funnels",L"Reports",L"Settings"};
        box(20,228,236,64,14,0x373564);
        for (int i=0;i<6;++i) {
            uint32_t color = i ? 0xbdc8df : 0xffffff;
            const int top = 244 + 79*i;
            text(84,top,nav[i],23,color,i==0);
            if (!i) {
                for (int j=0;j<4;++j) box(41+14*(j%2),249+14*(j/2),10,10,3,0xb9b0ff);
            } else if (i%2) {
                circle(53,top+16,11,color);
                circle(53,top+16,7,0x192138);
            } else {
                for (int j=0;j<3;++j) box(42+9*j,top+13-5*j,5,12+5*j,2,color);
            }
        }
        box(29,944,218,1,0,0x3c4560);
        circle(55,1009,25,0x7ef0d1);
        text(43,992,L"A",22,ink,true);
        text(93,976,L"Alex Chen",21,0xffffff,true);
        text(93,1012,L"alex@orbit.test",17,0xc1cce3);
        text(330,47,L"Workspace   /   Analytics",22,dim);
        box(1657,36,203,58,13,ink);
        text(1687,48,L"Share report",22,0xffffff,true);
        text(325,104,L"Audience overview",48,ink,true);
        const wchar_t* names[] = {L"Unique visitors",L"Sign-ups",L"Conversion"};
        const wchar_t* current[] = {L"84,620",L"4,021",L"4.75%"};
        const wchar_t* previous[] = {L"21,048",L"964",L"4.58%"};
        const wchar_t* gains[] = {L"+18.4%",L"+9.6%",L"+2.1%"};
        for (int i=0;i<3;++i) {
            int x = 334+i*515;
            card(x,203,484,179);
            text(x+28,229,names[i],24,dim);
            text(x+24,271,month?current[i]:previous[i],50,ink,true);
            box(x+337,287,116,44,22,0xe0f8ef);
            text(x+353,294,gains[i],20,teal,true);
        }
        plot(month,hover);
        card(1364,416,484,604);
        text(1397,445,L"Top channels",32,ink,true);
        const wchar_t* channels[] = {L"Organic search",L"Direct",L"Referrals",L"Social",L"Other"};
        const wchar_t* ratio[] = {L"42%",L"26%",L"16%",L"10%",L"6%"};
        int lengths[] = {384,239,146,91,55};
        uint32_t colors[] = {violet,0x39b9a0,0xff9f62,0x7299ef,0xacb4cc};
        for (int i=0;i<5;++i) {
            const int y=530+93*i;
            text(1399,y,channels[i],23,ink);
            text(1745,y,ratio[i],23,ink,true);
            box(1404,y+47,402,12,6,0xf1f3f7);
            box(1404,y+47,lengths[i],12,6,colors[i]);
        }
        g.Flush(gd::FlushIntentionSync);
    }
};

void recordDemo(ID3D11Device* device,Renderer& renderer,Session& session,std::ostream& report) {
    DrawingRuntime runtime;
    Dashboard scene;
    Frames gpu(device,width,height);
    const std::vector<Mask> masks{{90.f/width,1009.f/height,164.f/width,32.f/height,false}};
    session.begin(device,width,height,fps,masks);
    session.pointer({0,110.f/width,1020.f/height,2});
    expect(session.events.size() == 1 && session.events.front().buttons == -1 &&
           session.events.front().x == 0 && session.events.front().y == 0,
           "A click on a private area was recorded");
    for (int i=0; i<frameCount; ++i) {
        constexpr int select = 67, hover = 172, inspect = 194;
        const float a=ease((i-14.f)/53.f), b=ease((i-104.f)/72.f);
        const float x=818.f + 330.f*a - 152.f*b;
        const float y=623.f - 146.f*a + 203.f*b - 34.f*std::sin(a*3.14159265f);
        session.pointer({session.timeAt(i),x/width,y/height,(i==select || i==inspect) ? 1 : 0});
        if (i==0 || i==select || i==hover) {
            scene.draw(i>=select,i>=hover);
            gpu.upload(scene.pixels);
        }
        auto safe = renderer.protect(gpu.input.Get(),session.masks,width,height);
        session.append(safe.Get());
    }
    report << "Draft hardware encoder identified by Media Foundation: "
           << (session.writer->hardware() ? "yes" : "no") << std::endl;
    session.finish();
}

void inspectMovie(ID3D11Device* device,const fs::path& file,int w,int h,bool draft,std::ostream& report) {
    VideoReader reader;
    reader.open(device,file.wstring());
    expect(reader.width()==w && reader.height()==h,"Wrong MP4 dimensions");
    const auto duration=reader.durationUs();
    expect((draft && !duration) || std::abs(duration-6'000'000LL)<35'000,
           "MP4 duration differs from six seconds");
    Frames gpu(device,2,2);
    ComPtr<ID3D11Texture2D> frame;
    int n = 0;
    Pixels first;
    while (reader.next(frame)) {
        if (n==0 || n==220) {
            auto pixels = gpu.read(frame.Get());
            if (draft) {
                const auto avatar = pixels[990*w+55];
                expect(((avatar>>8)&255) > 165 && (avatar & 255) > 130,
                       "Draft image inverted or wrong colors");
                for (int y=1019; y<=1031; ++y) for (int x=106; x<=232; ++x) {
                    const auto color = pixels[y*w+x];
                    expect(((color>>16)&255)<75 && ((color>>8)&255)<75 && (color&255)<85,
                           "Masked text visible in decoded draft");
                }
            }
            size_t bright=0;
            for (size_t j=0; j<pixels.size(); j+=151)
                if (((pixels[j]>>8)&255)>195) ++bright;
            expect(bright > pixels.size()/151/4,"Unexpectedly dark or empty output");
            if (!n) first = std::move(pixels);
            else expect(first != pixels,"Output appears to be a frozen frame");
        }
        ++n;
        expect(n <= frameCount,"Unexpected extra video frames");
    }
    report << file.filename().string() << "  " << w << " x " << h << "  "
           << n << " decoded frames  " << duration << " us  " << fs::file_size(file)
           << " bytes" << std::endl;
    expect(n == frameCount,"Missing decoded video frames");
    if (!draft) {
        reader.seek(3'000'000);
        expect(reader.next(frame),"Cannot seek within exported MP4");
    }
}

void verifyInterruption(ID3D11Device* device, Session& test, std::ostream& log) {
    // Simulate power loss in the last media fragment of our own synthetic
    // take. Leave the provisional index that begin() would have written.
    std::ifstream stream(test.movie(),std::ios::binary);
    const auto size=fs::file_size(test.movie());
    uint64_t offset=0,cut=0;
    int fragments=0;
    while(offset+8<size) {
        stream.seekg(offset);
        unsigned char box[8]{};
        if(!stream.read(reinterpret_cast<char*>(box),sizeof(box))) break;
        uint64_t length=uint64_t(box[0])<<24|uint64_t(box[1])<<16|uint64_t(box[2])<<8|box[3];
        if(length<8 || length>size-offset) break;
        if(!memcmp(box+4,"moof",4)) ++fragments;
        if(fragments>=3 && !memcmp(box+4,"mdat",4) && length>1024) cut=offset+length/2;
        offset+=length;
    }
    stream.close();
    if(!cut) {
        log<<"SKIP  No fragmented draft available for truncation test"<<std::endl;
        return;
    }
    fs::resize_file(test.movie(),cut);
    test.frames=0;
    test.saveInfo();
    Session recovered;
    recovered.restore(test.dir,device);
    expect(recovered.frames>0 && recovered.frames<frameCount,"Incomplete draft recovery returned an invalid length");
    expect(fs::file_size(test.movie())==cut,"Recovery altered the source file");
    const auto recoveryFile=test.dir.parent_path()/(test.dir.filename().wstring()+L"-recovered.mp4");
    expect(!fs::exists(recoveryFile),"Unexpected pre-existing recovery test artifact");
    ExportJob recoveryExport;
    recoveryExport.run(recovered,Style{},recoveryFile);
    const bool exported=recoveryExport.progress==100 && fs::is_regular_file(recoveryFile);
    if(exported) fs::remove(recoveryFile);
    expect(exported,"Recovered frames could not be re-exported");
    log<<"PASS  Recovered and exported "<<recovered.frames<<" readable frames after a partial fragment"<<std::endl;
}

std::string utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8,0,text.c_str(),-1,nullptr,0,nullptr,nullptr);
    if (size <= 1) return "Unknown export error";
    std::string result(size,'\0');
    WideCharToMultiByte(CP_UTF8,0,text.c_str(),-1,result.data(),size,nullptr,nullptr);
    result.pop_back();
    return result;
}
} // namespace

int verify(const fs::path& output) {
    Session session;
    std::ofstream report;
    try {
        fs::create_directories(output);
        const auto log = output / L"report.txt";
        constexpr char title[] = "DemoFrame synthetic video verification";
        if (fs::exists(log)) {
            std::ifstream prior(log);
            std::string marker;
            std::getline(prior,marker);
            expect(marker==title,"Use a dedicated verification folder");
        } else {
            expect(!fs::exists(output/L"landscape.mp4") && !fs::exists(output/L"portrait.mp4"),
                   "Use a dedicated verification folder");
        }
        report.open(log);
        expect(bool(report),"Cannot write verification report");
        report << title << std::endl;
        verifyMotion();
        report << "PASS  Motion, both buttons, hidden cursor, portrait bounds and idle return" << std::endl;
        auto device = graphics();
        Renderer renderer;
        renderer.init(device.Get());
        verifyPrivacy(device.Get(),renderer);
        report << "PASS  Masked random pixels, edges, overlapping blur, invalid mask, "
                  "resizing, five themes and watermark" << std::endl;
        recordDemo(device.Get(),renderer,session,report);
        inspectMovie(device.Get(),session.movie(),width,height,true,report);
        Session restored;
        restored.restore(session.dir,device.Get());
        expect(restored.frames==frameCount && restored.fps==fps && restored.masks.size()==1 &&
               restored.events.size()==session.events.size() && restored.events.front().buttons==-1,
               "Session metadata or cursor track did not survive reload");
        report << "PASS  Draft pixels, cursor privacy and restored session" << std::endl;
        for (bool portrait : {false,true}) {
            const auto target = fs::absolute(output/(portrait ? L"portrait.mp4" : L"landscape.mp4"));
            Style style;
            style.theme = portrait ? 1 : 0;
            style.portrait = style.fill = portrait;
            style.zoom = !portrait;
            ExportJob job;
            job.run(restored,style,target);
            if (!job.error.empty()) throw std::runtime_error(utf8(job.error));
            expect(job.done.load() && fs::is_regular_file(target),"Export did not finish");
            inspectMovie(device.Get(),target,portrait ? height : width,portrait ? width : height,false,report);
        }
        const auto firstMovie=output/L"landscape.mp4";
        auto originalSize=fs::file_size(firstMovie);
        auto originalTime=fs::last_write_time(firstMovie);
        ExportJob cancelled;
        cancelled.cancel=true;
        cancelled.run(restored,Style{},firstMovie);
        expect(cancelled.done && !cancelled.progress && fs::file_size(firstMovie)==originalSize &&
               fs::last_write_time(firstMovie)==originalTime,"Cancelled export replaced the destination");
        report<<"PASS  Cancel preserves an existing destination"<<std::endl;
        verifyInterruption(device.Get(),session,report);
        const auto temporary = session.dir;
        session.discard();
        expect(!fs::exists(temporary),"Test draft was not removed");
        report << "PASS  Landscape and portrait MP4 decode, seek and cleanup" << std::endl;
        return 0;
    } catch (const std::exception& e) {
        report << "FAIL  " << e.what() << std::endl;
    } catch (...) {
        report << "FAIL  Unexpected error" << std::endl;
    }
    try { session.discard(); }
    catch (...) { report << "FAIL  Test draft cleanup" << std::endl; }
    return 1;
}
}
