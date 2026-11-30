#include "gfx.h"

#include <wincodec.h>

#define SAFE_RELEASE(p) \
    do {                \
        if (p) {        \
            (p)->Release(); \
            (p) = nullptr;  \
        }               \
    } while (0)

bool Gfx::create_device(std::string& err) {
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                   3, D3D11_SDK_VERSION, &dev, &got, &ctx);
    if (FAILED(hr))
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 3,
                               D3D11_SDK_VERSION, &dev, &got, &ctx);
    if (FAILED(hr)) {
        err = std::format("D3D11CreateDevice: 0x{:08x}", uint32_t(hr));
        return false;
    }
    return true;
}

bool Gfx::init_window(HWND hwnd, int width, int height, std::string& err) {
    w = std::max(1, width);
    h = std::max(1, height);
    if (!create_device(err)) return false;
    IDXGIDevice* dxgi = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory2* factory = nullptr;
    dev->QueryInterface(IID_PPV_ARGS(&dxgi));
    dxgi->GetAdapter(&adapter);
    adapter->GetParent(IID_PPV_ARGS(&factory));
    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width = UINT(w);
    d.Height = UINT(h);
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.Scaling = DXGI_SCALING_STRETCH;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    d.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    d.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    HRESULT hr = factory->CreateSwapChainForComposition(dev, &d, nullptr, &sc_);
    if (SUCCEEDED(hr)) {   // очередь кадров = 1: подписи не отстают от камеры
        IDXGISwapChain2* sc2 = nullptr;
        if (SUCCEEDED(sc_->QueryInterface(IID_PPV_ARGS(&sc2)))) {
            sc2->SetMaximumFrameLatency(1);
            wait_ = sc2->GetFrameLatencyWaitableObject();
            sc2->Release();
        }
    }
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice(dxgi, IID_PPV_ARGS(&dcomp_));
    if (SUCCEEDED(hr)) hr = dcomp_->CreateTargetForHwnd(hwnd, TRUE, &target_);
    if (SUCCEEDED(hr)) hr = dcomp_->CreateVisual(&visual_);
    if (SUCCEEDED(hr)) hr = visual_->SetContent(sc_);
    if (SUCCEEDED(hr)) hr = target_->SetRoot(visual_);
    if (SUCCEEDED(hr)) hr = dcomp_->Commit();
    SAFE_RELEASE(factory);
    SAFE_RELEASE(adapter);
    SAFE_RELEASE(dxgi);
    if (FAILED(hr)) {
        err = std::format("DirectComposition: 0x{:08x}", uint32_t(hr));
        return false;
    }
    create_rtv();
    return true;
}

bool Gfx::init_offscreen(int width, int height, std::string& err) {
    w = width;
    h = height;
    if (!create_device(err)) return false;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = UINT(w);
    td.Height = UINT(h);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, &off_))) {
        err = "не создать текстуру";
        return false;
    }
    dev->CreateRenderTargetView(off_, nullptr, &rtv_);
    return true;
}

void Gfx::create_rtv() {
    ID3D11Texture2D* back = nullptr;
    if (sc_ && SUCCEEDED(sc_->GetBuffer(0, IID_PPV_ARGS(&back)))) {
        dev->CreateRenderTargetView(back, nullptr, &rtv_);
        back->Release();
    }
}

void Gfx::resize(int width, int height) {
    width = std::max(1, width);
    height = std::max(1, height);
    if (!sc_ || (width == w && height == h)) return;
    SAFE_RELEASE(rtv_);
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    ctx->Flush();
    if (SUCCEEDED(sc_->ResizeBuffers(0, UINT(width), UINT(height), DXGI_FORMAT_UNKNOWN,
                                     DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT))) {
        w = width;
        h = height;
    }
    create_rtv();
}

void Gfx::begin(const float clear[4]) {
    ctx->OMSetRenderTargets(1, &rtv_, nullptr);
    ctx->ClearRenderTargetView(rtv_, clear);
    D3D11_VIEWPORT vp{0, 0, float(w), float(h), 0, 1};
    ctx->RSSetViewports(1, &vp);
}

void Gfx::wait_frame() {
    if (wait_) WaitForSingleObjectEx(wait_, 100, TRUE);
}

void Gfx::present(bool vsync) {
    if (sc_) sc_->Present(vsync ? 1 : 0, 0);
}

bool save_rgba_png(const uint8_t* data, int w, int h, const std::wstring& path) {
    std::vector<uint8_t> px(data, data + size_t(w) * h * 4);
    IWICImagingFactory* f = nullptr;
    IWICStream* s = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* fr = nullptr;
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)));
    ok = ok && SUCCEEDED(f->CreateStream(&s)) && SUCCEEDED(s->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
    ok = ok && SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
         SUCCEEDED(enc->Initialize(s, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) &&
         SUCCEEDED(fr->Initialize(nullptr)) && SUCCEEDED(fr->SetSize(UINT(w), UINT(h)));
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppRGBA;
    ok = ok && SUCCEEDED(fr->SetPixelFormat(&fmt));
    if (ok && IsEqualGUID(fmt, GUID_WICPixelFormat32bppBGRA))   // кодер PNG сам выбрал BGRA
        for (size_t i = 0; i < px.size(); i += 4) std::swap(px[i], px[i + 2]);
    ok = ok && SUCCEEDED(fr->WritePixels(UINT(h), UINT(w * 4), UINT(px.size()), px.data())) &&
         SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit());
    if (fr) fr->Release();
    if (enc) enc->Release();
    if (s) s->Release();
    if (f) f->Release();
    return ok;
}

bool Gfx::save_png(const std::wstring& path) { return off_ && save_texture_png(dev, ctx, off_, path); }

bool save_texture_png(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, const std::wstring& path) {
    D3D11_TEXTURE2D_DESC td;
    tex->GetDesc(&td);
    const int w = int(td.Width), h = int(td.Height);
    const bool bgra = td.Format == DXGI_FORMAT_B8G8R8A8_UNORM;
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.MiscFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, &st))) return false;
    ctx->CopyResource(st, tex);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
        st->Release();
        return false;
    }
    std::vector<uint8_t> px(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        const uint8_t* src = static_cast<const uint8_t*>(m.pData) + size_t(y) * m.RowPitch;
        uint8_t* dst = px.data() + size_t(y) * w * 4;
        memcpy(dst, src, size_t(w) * 4);
        for (int x = 0; x < w; ++x) {
            if (bgra) std::swap(dst[x * 4], dst[x * 4 + 2]);
            dst[x * 4 + 3] = 255;   // поверх непрозрачного фона
        }
    }
    ctx->Unmap(st, 0);
    st->Release();
    return save_rgba_png(px.data(), w, h, path);
}

void Gfx::release() {
    if (wait_) CloseHandle(wait_);
    wait_ = nullptr;
    SAFE_RELEASE(rtv_);
    SAFE_RELEASE(off_);
    SAFE_RELEASE(visual_);
    SAFE_RELEASE(target_);
    SAFE_RELEASE(dcomp_);
    SAFE_RELEASE(sc_);
    SAFE_RELEASE(ctx);
    SAFE_RELEASE(dev);
}

bool load_image_rgba(const std::wstring& path, std::vector<uint8_t>& px, int& w, int& h) {
    IWICImagingFactory* f = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICFormatConverter* cv = nullptr;
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)));
    ok = ok && SUCCEEDED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec));
    ok = ok && SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(f->CreateFormatConverter(&cv));
    ok = ok && SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                        WICBitmapPaletteTypeCustom));
    UINT uw = 0, uh = 0;
    ok = ok && SUCCEEDED(cv->GetSize(&uw, &uh));
    if (ok) {
        w = int(uw);
        h = int(uh);
        px.resize(size_t(w) * h * 4);
        ok = SUCCEEDED(cv->CopyPixels(nullptr, UINT(w * 4), UINT(px.size()), px.data()));
    }
    SAFE_RELEASE(cv);
    SAFE_RELEASE(fr);
    SAFE_RELEASE(dec);
    SAFE_RELEASE(f);
    return ok;
}
