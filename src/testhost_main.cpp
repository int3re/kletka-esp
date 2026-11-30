// Тестовое окно: маленькая программа с настоящим свопчейном D3D12 (или D3D11),
// чтобы проверять внедряемую DLL БЕЗ игры. Закрывается само.
//   kletka_testhost.exe [--d3d11] [--seconds N] [--shot файл.png]
#include "gfx.h"

#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <shellapi.h>

namespace {

int g_w = 900, g_h = 620;

LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

HWND make_window() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"KletkaTestHost";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    RECT r{0, 0, g_w, g_h};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND h = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"KLETKA — тестовое окно (закроется само)",
                             WS_OVERLAPPEDWINDOW, 60, 60, r.right - r.left, r.bottom - r.top, nullptr, nullptr,
                             wc.hInstance, nullptr);
    ShowWindow(h, SW_SHOW);
    UpdateWindow(h);
    return h;
}

bool pump() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) return false;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}

// снимок области окна — чтобы проверить, что оверлей нарисовался
bool shot_window(HWND wnd, const std::wstring& path) {
    RECT r;
    GetClientRect(wnd, &r);
    POINT p{0, 0};
    ClientToScreen(wnd, &p);
    const int w = r.right, h = r.bottom;
    HDC scr = GetDC(nullptr), mem = CreateCompatibleDC(scr);
    HBITMAP bmp = CreateCompatibleBitmap(scr, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    const bool ok = BitBlt(mem, 0, 0, w, h, scr, p.x, p.y, SRCCOPY | CAPTUREBLT);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    std::vector<uint8_t> px(size_t(w) * h * 4);
    GetDIBits(mem, bmp, 0, UINT(h), px.data(), &bi, DIB_RGB_COLORS);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, scr);
    for (size_t i = 0; i < px.size(); i += 4) {
        std::swap(px[i], px[i + 2]);
        px[i + 3] = 255;
    }
    return ok && save_rgba_png(px.data(), w, h, path);
}

int run_d3d11(HWND wnd, double seconds, const std::wstring& shot) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = g_w;
    sd.BufferDesc.Height = g_h;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = wnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    const D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_11_0};
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fl, 1, D3D11_SDK_VERSION,
                                             &sd, &sc, &dev, nullptr, &ctx)))
        return 1;
    ID3D11Texture2D* back = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    sc->GetBuffer(0, IID_PPV_ARGS(&back));
    dev->CreateRenderTargetView(back, nullptr, &rtv);
    const double t_end = now_s() + seconds;
    bool shot_done = shot.empty();
    while (pump() && now_s() < t_end) {
        const float c[4] = {0.07f, 0.09f, 0.13f, 1};
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->ClearRenderTargetView(rtv, c);
        sc->Present(1, 0);
        if (!shot_done && now_s() > t_end - seconds / 3) shot_done = shot_window(wnd, shot);
    }
    if (rtv) rtv->Release();
    if (back) back->Release();
    if (sc) sc->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    return 0;
}

int run_d3d12(HWND wnd, double seconds, const std::wstring& shot) {
    ID3D12Device* dev = nullptr;
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev)))) return 1;
    ID3D12CommandQueue* queue = nullptr;
    D3D12_COMMAND_QUEUE_DESC qd{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0};
    dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue));
    IDXGIFactory4* fac = nullptr;
    CreateDXGIFactory1(IID_PPV_ARGS(&fac));
    constexpr UINT N = 3;
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = g_w;
    sd.Height = g_h;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = N;
    sd.SampleDesc.Count = 1;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain1* sc1 = nullptr;
    if (!queue || !fac || FAILED(fac->CreateSwapChainForHwnd(queue, wnd, &sd, nullptr, nullptr, &sc1))) return 1;
    IDXGISwapChain3* sc = nullptr;
    sc1->QueryInterface(IID_PPV_ARGS(&sc));
    ID3D12DescriptorHeap* heap = nullptr;
    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, N, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap));
    const UINT step = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    ID3D12Resource* buf[N]{};
    D3D12_CPU_DESCRIPTOR_HANDLE rtv[N]{};
    ID3D12CommandAllocator* alloc[N]{};
    UINT64 fv[N]{};
    D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < N; ++i) {
        sc->GetBuffer(i, IID_PPV_ARGS(&buf[i]));
        rtv[i] = h;
        dev->CreateRenderTargetView(buf[i], nullptr, rtv[i]);
        h.ptr += step;
        dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc[i]));
    }
    ID3D12GraphicsCommandList* cmd = nullptr;
    dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc[0], nullptr, IID_PPV_ARGS(&cmd));
    cmd->Close();
    ID3D12Fence* fence = nullptr;
    dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    UINT64 val = 0;
    const double t_end = now_s() + seconds;
    bool shot_done = shot.empty();
    while (pump() && now_s() < t_end) {
        const UINT i = sc->GetCurrentBackBufferIndex();
        if (fv[i] && fence->GetCompletedValue() < fv[i]) {
            fence->SetEventOnCompletion(fv[i], ev);
            WaitForSingleObject(ev, 1000);
        }
        alloc[i]->Reset();
        cmd->Reset(alloc[i], nullptr);
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = buf[i];
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        cmd->ResourceBarrier(1, &b);
        const float c[4] = {0.07f, 0.09f, 0.13f, 1};
        cmd->ClearRenderTargetView(rtv[i], c, 0, nullptr);
        cmd->OMSetRenderTargets(1, &rtv[i], FALSE, nullptr);
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        cmd->ResourceBarrier(1, &b);
        cmd->Close();
        ID3D12CommandList* lists[] = {cmd};
        queue->ExecuteCommandLists(1, lists);
        sc->Present(1, 0);
        fv[i] = ++val;
        queue->Signal(fence, fv[i]);
        if (!shot_done && now_s() > t_end - seconds / 3) shot_done = shot_window(wnd, shot);
    }
    if (fence && queue) {   // дождаться GPU перед освобождением
        queue->Signal(fence, ++val);
        if (fence->GetCompletedValue() < val) {
            fence->SetEventOnCompletion(val, ev);
            WaitForSingleObject(ev, 1000);
        }
    }
    if (ev) CloseHandle(ev);
    if (fence) fence->Release();
    if (cmd) cmd->Release();
    for (UINT i = 0; i < N; ++i) {
        if (alloc[i]) alloc[i]->Release();
        if (buf[i]) buf[i]->Release();
    }
    if (heap) heap->Release();
    if (sc) sc->Release();
    if (sc1) sc1->Release();
    if (fac) fac->Release();
    if (queue) queue->Release();
    if (dev) dev->Release();
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> a(argv, argv + argc);
    LocalFree(argv);
    auto after = [&](const wchar_t* k) -> std::wstring {
        for (size_t i = 1; i + 1 < a.size(); ++i)
            if (a[i] == k) return a[i + 1];
        return L"";
    };
    const bool d11 = std::find(a.begin(), a.end(), L"--d3d11") != a.end();
    const std::wstring sec = after(L"--seconds");
    const double seconds = sec.empty() ? 12.0 : std::max(2, _wtoi(sec.c_str()));
    HWND wnd = make_window();
    const int rc = d11 ? run_d3d11(wnd, seconds, after(L"--shot")) : run_d3d12(wnd, seconds, after(L"--shot"));
    DestroyWindow(wnd);
    return rc;
}
