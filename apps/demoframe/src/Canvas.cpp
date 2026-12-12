#include "Canvas.h"
#include <algorithm>
#include <cmath>
namespace df {
Box Box::fit(float ratio) const {
    float fw=std::min(w,h*ratio),fh=fw/ratio;
    return {x+(w-fw)*0.5f,y+(h-fh)*0.5f,fw,fh};
}
void Canvas::init(HWND window,ID3D11Device* device) {
    hwnd=window;
    ComPtr<ID2D1Factory1> f;
    check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,f.GetAddressOf()),"Create drawing factory");
    check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(fonts.GetAddressOf())),"Load fonts");
    // The source picker has no video. Leave the GPU and the encoder asleep
    // until someone actually selects a source or opens a local recording.
    if(!device) {
        RECT r{};GetClientRect(window,&r);
        auto opts=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE);
        auto view=D2D1::HwndRenderTargetProperties(window,D2D1::SizeU(r.right,r.bottom));
        check(f->CreateHwndRenderTarget(opts,view,&idle),"Create lightweight picker");
        dc=idle;
        dc->SetDpi(96,96);
        check(dc->CreateSolidColorBrush(D2D1::ColorF(ink),&brush),"Create picker brush");
        return;
    }
    ComPtr<IDXGIDevice> gd; check(device->QueryInterface(IID_PPV_ARGS(&gd)),"Access graphics device");
    ComPtr<IDXGIAdapter> adapter; check(gd->GetAdapter(&adapter),"Access adapter");
    ComPtr<IDXGIFactory2> factory; check(adapter->GetParent(IID_PPV_ARGS(&factory)),"Create surface factory");
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count=1;
    desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount=2; desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    check(factory->CreateSwapChainForHwnd(device,hwnd,&desc,nullptr,nullptr,&chain),"Create preview window");
    factory->MakeWindowAssociation(hwnd,DXGI_MWA_NO_ALT_ENTER);
    ComPtr<ID2D1Device> dd;
    check(f->CreateDevice(gd.Get(),&dd),"Create drawing device");
    check(dd->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&gpu),"Create drawing context");
    dc=gpu;
    check(dc->CreateSolidColorBrush(D2D1::ColorF(ink),&brush),"Create brush");
}
void Canvas::begin(float designWidth) {
    RECT r{}; GetClientRect(hwnd,&r);
    if(idle) {
        if(width!=r.right || height!=r.bottom) {
            width=std::max(1L,r.right);height=std::max(1L,r.bottom);
            check(idle->Resize({UINT(width),UINT(height)}),"Resize picker");
        }
    } else if(!target || width!=r.right || height!=r.bottom){
        width=std::max(1L,r.right); height=std::max(1L,r.bottom);
        gpu->SetTarget(nullptr);target.Reset();
        check(chain->ResizeBuffers(0,width,height,DXGI_FORMAT_UNKNOWN,0),"Resize window");
        ComPtr<IDXGISurface> surface;
        check(chain->GetBuffer(0,IID_PPV_ARGS(&surface)),"Access preview surface");
        auto prop=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE));
        check(gpu->CreateBitmapFromDxgiSurface(surface.Get(),&prop,&target),"Create preview target");
        gpu->SetTarget(target.Get());
    }
    scale=width/designWidth;
    dc->BeginDraw();
    dc->SetTransform(D2D1::Matrix3x2F::Scale(scale,scale));
    dc->Clear(D2D1::ColorF(page));
}
void Canvas::present(){
    check(dc->EndDraw(),"Draw preview");
    if(chain) check(chain->Present(0,0),"Present preview");
}
void Canvas::fill(Box r,Color c,float radius,float alpha) {
    brush->SetColor(D2D1::ColorF(c,alpha));
    dc->FillRoundedRectangle(D2D1::RoundedRect(r.rect(),radius,radius),brush.Get());
}
void Canvas::stroke(Box r,Color c,float radius,float weight) {
    brush->SetColor(D2D1::ColorF(c));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(r.rect(),radius,radius),brush.Get(),weight);
}
void Canvas::line(float x,float y,float xx,float yy,Color c,float weight){
    brush->SetColor(D2D1::ColorF(c));
    dc->DrawLine({x,y},{xx,yy},brush.Get(),weight);
}
void Canvas::dot(float x,float y,float radius,Color c,float alpha) {
    brush->SetColor(D2D1::ColorF(c,alpha)); dc->FillEllipse({{x,y},radius,radius},brush.Get());
}
void Canvas::gradient(Box r,Color a,Color b,float radius) {
    D2D1_GRADIENT_STOP stops[]={{0,D2D1::ColorF(a)},{1,D2D1::ColorF(b)}};
    ComPtr<ID2D1GradientStopCollection> colors;
    check(dc->CreateGradientStopCollection(stops,2,&colors),"Gradient colors");
    ComPtr<ID2D1LinearGradientBrush> grad;
    check(dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({r.x,r.y},{r.x+r.w,r.y+r.h}),colors.Get(),&grad),"Gradient");
    dc->FillRoundedRectangle(D2D1::RoundedRect(r.rect(),radius,radius),grad.Get());
}
void Canvas::text(Box r,const std::wstring& s,float size,Color c,bool bold,int align,bool glyph){
    int id=int(size*10)*8+int(bold)+int(glyph)*2;
    auto& f=formats[id];
    if(!f) {
        check(fonts->CreateTextFormat(glyph?L"Segoe Fluent Icons":L"Segoe UI Variable Text",nullptr,
              bold?DWRITE_FONT_WEIGHT_SEMI_BOLD:DWRITE_FONT_WEIGHT_REGULAR,DWRITE_FONT_STYLE_NORMAL,
              DWRITE_FONT_STRETCH_NORMAL,size,L"en-US",&f),"Create text format");
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
        ComPtr<IDWriteInlineObject> ellipsis;
        if(SUCCEEDED(fonts->CreateEllipsisTrimmingSign(f.Get(),&ellipsis))) f->SetTrimming(&trim,ellipsis.Get());
    }
    f->SetTextAlignment(align==1?DWRITE_TEXT_ALIGNMENT_CENTER:(align==2?DWRITE_TEXT_ALIGNMENT_TRAILING:DWRITE_TEXT_ALIGNMENT_LEADING));
    brush->SetColor(D2D1::ColorF(c));
    dc->DrawText(s.c_str(),static_cast<UINT32>(s.size()),f.Get(),r.rect(),brush.Get(),D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
void Canvas::image(Box r,ID3D11Texture2D* frame) {
    ComPtr<IDXGISurface> surface;check(frame->QueryInterface(IID_PPV_ARGS(&surface)),"Access video texture");
    auto prop=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE));
    ComPtr<ID2D1Bitmap1> bitmap;
    check(gpu->CreateBitmapFromDxgiSurface(surface.Get(),&prop,&bitmap),"Show frame");
    auto box=r.rect();
    gpu->DrawBitmap(bitmap.Get(),&box,1.f,D2D1_INTERPOLATION_MODE_LINEAR,nullptr);
}
}
