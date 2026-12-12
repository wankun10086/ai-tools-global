#include "Renderer.h"
#include "Motion.h"
#include "Shaders.h"
#include <d3dcompiler.h>
#include <stdexcept>
#include <string>

namespace df {
using Microsoft::WRL::ComPtr;
namespace {
void check(HRESULT hr, const char* operation) {
    if (FAILED(hr))
        throw std::runtime_error(std::string(operation) + " failed, HRESULT " + std::to_string(hr));
}
struct V4 { float x, y, z, w; };
struct Params {
    V4 canvas, solids[3], blurs[3], axis, card, visible, arrow, click, label;
};
static_assert(sizeof(Params) == 13 * 16);
constexpr auto bgra = DXGI_FORMAT_B8G8R8A8_UNORM;
constexpr auto binds = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

ComPtr<ID3DBlob> compile(const char* entry, const char* profile) {
    ComPtr<ID3DBlob> code, errors;
    auto hr = D3DCompile(detail::shaders, sizeof(detail::shaders)-1, "DemoFrame",
                         nullptr, nullptr, entry, profile, D3DCOMPILE_ENABLE_STRICTNESS,
                         0, &code, &errors);
    if (FAILED(hr) && errors)
        throw std::runtime_error(std::string(entry) + " " +
            std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()));
    check(hr, entry);
    return code;
}
struct Surface {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> pixels;
    UINT width{}, height{};
    void ensure(ID3D11Device* device, UINT w, UINT h) {
        if (texture && w == width && h == height) return;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w; desc.Height = h; desc.MipLevels = 1; desc.ArraySize = 1;
        desc.Format = bgra; desc.SampleDesc.Count = 1; desc.BindFlags = binds;
        Surface next;
        check(device->CreateTexture2D(&desc,nullptr,&next.texture),"Create render texture");
        check(device->CreateRenderTargetView(next.texture.Get(),nullptr,&next.target),"Create target view");
        check(device->CreateShaderResourceView(next.texture.Get(),nullptr,&next.pixels),"Create source view");
        next.width = w; next.height = h;
        *this = std::move(next);
    }
};

// Render grayscale coverage once at high resolution, then scale in the GPU.
// The bitmap stays in memory. The font is provided by Windows.
struct Watermark {
    ComPtr<ID3D11ShaderResourceView> view;
    float aspect{};
    void init(ID3D11Device* device) {
        constexpr wchar_t caption[] = L"Recorded with DemoFrame";
        constexpr int n = static_cast<int>(sizeof(caption)/sizeof(wchar_t))-1;
        struct Dib {
            HDC dc = CreateCompatibleDC(nullptr);
            HFONT font = CreateFontW(-64,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,
                DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,
                DEFAULT_PITCH,L"Segoe UI");
            HBITMAP bitmap{};
            ~Dib() {
                if (dc) DeleteDC(dc);
                if (font) DeleteObject(font);
                if (bitmap) DeleteObject(bitmap);
            }
        } dib;
        if (!dib.dc || !dib.font || !SelectObject(dib.dc,dib.font))
            throw std::runtime_error("Watermark font unavailable");
        SIZE size{};
        if (!GetTextExtentPoint32W(dib.dc, caption, n, &size) || size.cx <= 0 || size.cy <= 0)
            throw std::runtime_error("Could not measure watermark");
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = size.cx; info.bmiHeader.biHeight = -size.cy;
        info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bitmapPixels = nullptr;
        dib.bitmap = CreateDIBSection(dib.dc,&info,DIB_RGB_COLORS,&bitmapPixels,nullptr,0);
        if (!dib.bitmap || !bitmapPixels || !SelectObject(dib.dc,dib.bitmap))
            throw std::runtime_error("Could not create watermark bitmap");
        SetBkColor(dib.dc,RGB(0,0,0));
        SetTextColor(dib.dc,RGB(255,255,255));
        if (!TextOutW(dib.dc,0,0,caption,n) || !GdiFlush())
            throw std::runtime_error("Could not draw watermark");
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = size.cx; desc.Height = size.cy; desc.Format = bgra;
        desc.MipLevels = 1; desc.ArraySize = 1; desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE; desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{bitmapPixels,desc.Width*4,0};
        ComPtr<ID3D11Texture2D> tex;
        check(device->CreateTexture2D(&desc,&data,&tex),"Create watermark");
        check(device->CreateShaderResourceView(tex.Get(),nullptr,&view),"Create watermark view");
        aspect = float(size.cx) / float(size.cy);
    }
};

D3D11_TEXTURE2D_DESC describe(ID3D11Texture2D* src, int width, int height) {
    if (!src || width <= 0 || height <= 0)
        throw std::runtime_error("Invalid input or output size");
    D3D11_TEXTURE2D_DESC desc{};
    src->GetDesc(&desc);
    if (desc.Format != bgra || desc.SampleDesc.Count != 1 ||
        desc.MipLevels != 1 || desc.ArraySize != 1)
        throw std::runtime_error("Renderer expects single-sample BGRA8 frames");
    return desc;
}
V4 extent(UINT w, UINT h) {
    return {float(w),float(h),float((std::min)(w,h))/1080.f,0.f};
}
}

struct Renderer::Impl {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> resize, solid, blur, finish;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11SamplerState> sampler;
    Surface stage[2], protectedImage, finalImage, inputCopy;
    Watermark watermark;
    MotionTrack motion;

    explicit Impl(ID3D11Device* d) : device(d) {
        if (!d) throw std::runtime_error("Renderer needs a D3D11 device");
        device->GetImmediateContext(&context);
        auto code = compile("fullScreenVertex","vs_4_0");
        check(device->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),
                                         nullptr,&vertex),"Create vertex shader");
        auto pixel = [&](const char* name, ComPtr<ID3D11PixelShader>& shader) {
            auto ps = compile(name,"ps_4_0");
            check(device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),
                                            nullptr,&shader),name);
        };
        pixel("resizeImage",resize);
        pixel("solidMask",solid);
        pixel("strongBlur",blur);
        pixel("composeImage",finish);
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(Params);
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(device->CreateBuffer(&desc,nullptr,&constants),"Create shader constants");
        D3D11_SAMPLER_DESC ss{};
        ss.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        ss.AddressU = ss.AddressV = ss.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        ss.ComparisonFunc = D3D11_COMPARISON_NEVER;
        ss.MaxAnisotropy = 1;
        check(device->CreateSamplerState(&ss,&sampler),"Create texture sampler");
        watermark.init(device.Get());
    }
    ComPtr<ID3D11ShaderResourceView> input(ID3D11Texture2D* src, const D3D11_TEXTURE2D_DESC& desc) {
        if ((desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) == 0) {
            inputCopy.ensure(device.Get(),desc.Width,desc.Height);
            context->CopyResource(inputCopy.texture.Get(),src);
            return inputCopy.pixels;
        }
        ComPtr<ID3D11ShaderResourceView> result;
        check(device->CreateShaderResourceView(src,nullptr,&result),"Open frame view");
        return result;
    }
    void render(Surface& dest, ID3D11ShaderResourceView* inputView, ID3D11PixelShader* shader,
                const Params& params) {
        auto* c = context.Get();
        c->UpdateSubresource(constants.Get(),0,nullptr,&params,0,0);
        D3D11_VIEWPORT vp{0,0,float(dest.width),float(dest.height),0.f,1.f};
        c->RSSetViewports(1,&vp);
        c->RSSetState(nullptr);
        c->OMSetBlendState(nullptr,nullptr,0xffffffff);
        c->OMSetDepthStencilState(nullptr,0);
        c->OMSetRenderTargets(1,dest.target.GetAddressOf(),nullptr);
        c->IASetInputLayout(nullptr);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(vertex.Get(),nullptr,0);
        c->GSSetShader(nullptr,nullptr,0);
        c->PSSetShader(shader,nullptr,0);
        c->PSSetConstantBuffers(0,1,constants.GetAddressOf());
        c->PSSetSamplers(0,1,sampler.GetAddressOf());
        ID3D11ShaderResourceView* views[] = {inputView,watermark.view.Get()};
        c->PSSetShaderResources(0,2,views);
        c->Draw(3,0);
        ID3D11ShaderResourceView* none[] = {nullptr,nullptr};
        c->PSSetShaderResources(0,2,none);
        c->OMSetRenderTargets(0,nullptr,nullptr);
    }
};

Renderer::Renderer() = default;
Renderer::~Renderer() = default;
void Renderer::init(ID3D11Device* device) {
    impl_ = std::make_unique<Impl>(device);
}

ComPtr<ID3D11Texture2D> Renderer::protect(ID3D11Texture2D* source, const std::vector<Mask>& masks,
                                         int width, int height) {
    if (!impl_) throw std::runtime_error("Renderer not initialized");
    auto& gpu = *impl_;
    const auto desc = describe(source,width,height);
    const UINT w = desc.Width, h = desc.Height;
    const bool scale = w != UINT(width) || h != UINT(height);
    if (masks.size() > 3) throw std::runtime_error("At most three masks per recording");
    Params p{};
    p.canvas = extent(w,h);
    int solids = 0, blurs = 0;
    for (const auto& mask : masks) {
        const float right = mask.x + mask.w, bottom = mask.y + mask.h;
        if (!(mask.x >= 0 && mask.y >= 0 && mask.x < 1 && mask.y < 1 &&
              mask.w > 0 && mask.h > 0 && right <= 1.0001f && bottom <= 1.0001f))
            throw std::runtime_error("Invalid privacy mask. Please reselect the area.");
        // Round OUT, then cover two additional pixels for fractional DPI
        // edges. The unprotected texture is never sampled by a resize pass.
        V4 bounds{(std::max)(0.f,std::floor(mask.x*w)-2.f),
                  (std::max)(0.f,std::floor(mask.y*h)-2.f),
                  (std::min)(float(w),std::ceil(right*w)+2.f),
                  (std::min)(float(h),std::ceil(bottom*h)+2.f)};
        if (mask.blur) p.blurs[blurs++] = bounds;
        else p.solids[solids++] = bounds;
    }
    auto& out = gpu.protectedImage;
    out.ensure(gpu.device.Get(),width,height);
    if (!scale && masks.empty()) {
        gpu.context->CopyResource(out.texture.Get(),source);
    } else {
        auto current = gpu.input(source,desc);
        int step = 0;
        auto pass = [&](ID3D11PixelShader* ps, bool last) {
            auto& dest = last ? out : gpu.stage[step++ % 2];
            if (!last) dest.ensure(gpu.device.Get(),w,h);
            gpu.render(dest,current.Get(),ps,p);
            current = dest.pixels;
        };
        if (solids) pass(gpu.solid.Get(),!scale && !blurs);
        if (blurs) {
            float radius = std::clamp(p.canvas.z * 2.5f,1.5f,5.f);
            p.axis = {radius,0,0,0}; pass(gpu.blur.Get(),false);
            p.axis = {0,radius,0,0}; pass(gpu.blur.Get(),!scale);
        }
        if (scale) {
            p.canvas = extent(width,height);
            pass(gpu.resize.Get(),true);
        }
    }
    check(gpu.device->GetDeviceRemovedReason(),"Protect frame");
    return out.texture;
}

ComPtr<ID3D11Texture2D> Renderer::compose(ID3D11Texture2D* safe, const std::vector<Pointer>& events,
                                         int64_t us, const Style& style, int width, int height) {
    if (!impl_) throw std::runtime_error("Renderer not initialized");
    auto& gpu = *impl_;
    const auto desc = describe(safe,width,height);
    const float w = float(width), h = float(height);
    const float aspect = float(desc.Width) / float(desc.Height);
    auto m = gpu.motion.sample(events,us,style,aspect,w/h);
    Params p{};
    p.canvas = extent(width,height);
    p.canvas.w = float(std::clamp(style.theme,0,4));
    const float k = p.canvas.z;
    float cw = w*.9f, ch = h*.9f;
    if (!style.fill) {
        cw = (std::min)(cw,ch*aspect);
        ch = cw / aspect;
    }
    p.card = {(w-cw)*.5f,(h-ch)*.5f,cw,ch};
    p.visible = {m.centerX-m.width*.5f,m.centerY-m.height*.5f,m.width,m.height};
    auto x = [&](float u) { return p.card.x + cw*(u-p.visible.x)/m.width; };
    auto y = [&](float v) { return p.card.y + ch*(v-p.visible.y)/m.height; };
    p.arrow = {x(m.cursorX),y(m.cursorY),std::clamp(style.cursorScale,.5f,3.f)*k,
               m.cursorX >= 0.f ? 1.f : 0.f};
    p.click = {x(m.clickX),y(m.clickY),m.clickAge,float(m.button)};
    if (style.watermark) {
        const float lh = 24.f*k, lw = lh*gpu.watermark.aspect;
        p.label = {w-lw-29.f*k,h-lh-15.f*k,lw,lh};
    }
    auto view = gpu.input(safe,desc);
    gpu.finalImage.ensure(gpu.device.Get(),width,height);
    gpu.render(gpu.finalImage,view.Get(),gpu.finish.Get(),p);
    check(gpu.device->GetDeviceRemovedReason(),"Compose frame");
    return gpu.finalImage.texture;
}
}
