#pragma once
#include "Session.h"
#include <d2d1_1.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <map>
namespace df {
struct Box {
    float x{},y{},w{},h{};
    bool has(float px,float py) const { return px>=x && py>=y && px<x+w && py<y+h; }
    D2D1_RECT_F rect() const {return D2D1::RectF(x,y,x+w,y+h);}
    Box inset(float n) const {return {x+n,y+n,w-2*n,h-2*n};}
    Box fit(float ratio) const;
};
using Color=unsigned;
inline constexpr Color page=0x111216,panel=0x1a1b21,control=0x272830,border=0x34353d,
    ink=0xf5f4fb,muted=0xa6a7b4,accent=0xc1acff,purple=0x9472ef;
struct Canvas {
    HWND hwnd{};
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<ID2D1RenderTarget> dc;
    ComPtr<ID2D1HwndRenderTarget> idle;
    ComPtr<ID2D1DeviceContext> gpu;
    ComPtr<ID2D1Bitmap1> target;
    ComPtr<IDWriteFactory> fonts;
    ComPtr<ID2D1SolidColorBrush> brush;
    std::map<int,ComPtr<IDWriteTextFormat>> formats;
    int width{},height{};
    float scale=1;
    void init(HWND window,ID3D11Device* device);
    void begin(float designWidth);
    void present();
    void fill(Box r,Color c,float radius=0,float alpha=1);
    void stroke(Box r,Color c,float radius=0,float weight=1);
    void gradient(Box r,Color a,Color b,float radius);
    void line(float x,float y,float xx,float yy,Color c,float weight=1);
    void dot(float x,float y,float radius,Color c,float alpha=1);
    void text(Box r,const std::wstring& s,float size,Color c=ink,bool bold=false,int align=0,bool glyph=false);
    void icon(Box r,const wchar_t* s,float size,Color c=ink) {text(r,s,size,c,false,1,true);}
    void image(Box r,ID3D11Texture2D* frame);
};
}
