#include "dx_hook.h"

#include "render.h"

#include <MinHook.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <atomic>

namespace dxh {
namespace {

// индексы в таблице виртуальных функций
constexpr int VT_PRESENT = 8, VT_RESIZE = 13, VT_PRESENT1 = 22;   // IDXGISwapChain / …1
constexpr int VT_EXEC_LISTS = 10;                                 // ID3D12CommandQueue

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using ResizeFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ExecFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);

PresentCb cb_ = nullptr;
bool installed_ = false;
int present_hooks_ = 0;
std::atomic<uint64_t> frames_{0};
std::vector<void*> hooked_;
PresentFn o_present_ = nullptr, o_present_b_ = nullptr;
Present1Fn o_present1_ = nullptr;
ResizeFn o_resize_ = nullptr;
ExecFn o_exec_ = nullptr;
thread_local bool inside_ = false;   // защита от повторного входа

void draw(IDXGISwapChain* sc, UINT flags) {
    if (inside_ || (flags & DXGI_PRESENT_TEST) || !cb_) return;
    inside_ = true;
    frames_.fetch_add(1, std::memory_order_relaxed);
    cb_(sc);
    inside_ = false;
}

HRESULT STDMETHODCALLTYPE hk_present(IDXGISwapChain* sc, UINT sync, UINT flags) {
    draw(sc, flags);
    return o_present_(sc, sync, flags);
}

HRESULT STDMETHODCALLTYPE hk_present_b(IDXGISwapChain* sc, UINT sync, UINT flags) {
    draw(sc, flags);
    return o_present_b_(sc, sync, flags);
}

HRESULT STDMETHODCALLTYPE hk_present1(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p) {
    draw(reinterpret_cast<IDXGISwapChain*>(sc), flags);
    return o_present1_(sc, sync, flags, p);
}

HRESULT STDMETHODCALLTYPE hk_resize(IDXGISwapChain* sc, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT flags) {
    rnd::on_resize();   // наши цели рендера держат старые буферы — иначе игра не сможет их освободить
    return o_resize_(sc, n, w, h, f, flags);
}

// ExecuteCommandLists игра зовёт много раз за кадр: очередь нужна один раз, дальше — сразу в игру
void STDMETHODCALLTYPE hk_exec(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* lists) {
    if (!inside_ && q && !rnd::has_queue()) {   // очередь самой игры (наши вызовы пропускаем)
        D3D12_COMMAND_QUEUE_DESC d = q->GetDesc();
        if (d.Type == D3D12_COMMAND_LIST_TYPE_DIRECT) rnd::set_queue(q);
    }
    o_exec_(q, n, lists);
}

void** vtable(void* obj) { return obj ? *reinterpret_cast<void***>(obj) : nullptr; }

bool add_hook(void* target, void* detour, void** orig) {
    if (!target) return false;
    for (void* h : hooked_)
        if (h == target) return false;   // этот адрес уже перехвачен
    if (MH_CreateHook(target, detour, orig) != MH_OK || MH_EnableHook(target) != MH_OK) return false;
    hooked_.push_back(target);
    return true;
}

HWND make_dummy_window() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"KletkaDxProbe";
    RegisterClassExW(&wc);
    return CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 8, 8, nullptr, nullptr, wc.hInstance,
                           nullptr);
}

// Временный свопчейн D3D11: у DXGI таблица виртуальных функций общая, адреса оттуда подходят и игре.
void probe_d3d11(HWND wnd, void*& present, void*& present1, void*& resize) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 8;
    sd.BufferDesc.Height = 8;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = wnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    const D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    for (D3D_DRIVER_TYPE dt : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        if (SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, dt, nullptr, 0, fl, 2, D3D11_SDK_VERSION, &sd, &sc, &dev,
                                                    nullptr, &ctx)))
            break;
    }
    if (void** vt = vtable(sc)) {
        present = vt[VT_PRESENT];
        resize = vt[VT_RESIZE];
        present1 = vt[VT_PRESENT1];
    }
    if (sc) sc->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
}

// Временные устройство и очередь D3D12: нужны адреса ExecuteCommandLists и (на случай отличий) Present.
void probe_d3d12(HWND wnd, void*& present, void*& present1, void*& exec) {
    ID3D12Device* dev = nullptr;
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev))) || !dev) return;
    ID3D12CommandQueue* q = nullptr;
    D3D12_COMMAND_QUEUE_DESC qd{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0};
    if (SUCCEEDED(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&q))) && q) {
        if (void** vt = vtable(q)) exec = vt[VT_EXEC_LISTS];
        IDXGIFactory4* fac = nullptr;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&fac))) && fac) {
            DXGI_SWAP_CHAIN_DESC1 sd{};
            sd.Width = 8;
            sd.Height = 8;
            sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sd.BufferCount = 2;
            sd.SampleDesc.Count = 1;
            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            IDXGISwapChain1* sc = nullptr;
            if (SUCCEEDED(fac->CreateSwapChainForHwnd(q, wnd, &sd, nullptr, nullptr, &sc)) && sc) {
                if (void** vt = vtable(sc)) {
                    present = vt[VT_PRESENT];
                    present1 = vt[VT_PRESENT1];
                }
                sc->Release();
            }
            fac->Release();
        }
        q->Release();
    }
    dev->Release();
}

}  // namespace

bool install(PresentCb on_present, std::string& err) {
    if (installed_) return true;
    cb_ = on_present;
    if (MH_Initialize() != MH_OK) {
        err = "MinHook не запустился";
        return false;
    }
    HWND wnd = make_dummy_window();
    if (!wnd) {
        err = "не создать служебное окно";
        return false;
    }
    void *p11 = nullptr, *p1_11 = nullptr, *resize = nullptr;
    void *p12 = nullptr, *p1_12 = nullptr, *exec = nullptr;
    probe_d3d11(wnd, p11, p1_11, resize);
    probe_d3d12(wnd, p12, p1_12, exec);
    DestroyWindow(wnd);

    if (add_hook(p11, hk_present, reinterpret_cast<void**>(&o_present_))) ++present_hooks_;
    // у D3D12 адрес обычно тот же (реализация в dxgi.dll); если другой — перехватываем оба
    if (p12 && p12 != p11 && add_hook(p12, hk_present_b, reinterpret_cast<void**>(&o_present_b_))) ++present_hooks_;
    add_hook(p1_11 ? p1_11 : p1_12, hk_present1, reinterpret_cast<void**>(&o_present1_));
    add_hook(resize, hk_resize, reinterpret_cast<void**>(&o_resize_));
    add_hook(exec, hk_exec, reinterpret_cast<void**>(&o_exec_));
    if (!present_hooks_) {
        err = "не найден Present у свопчейна";
        MH_Uninitialize();
        return false;
    }
    installed_ = true;
    return true;
}

void remove() {
    if (!installed_) return;
    cb_ = nullptr;
    MH_DisableHook(MH_ALL_HOOKS);
    Sleep(60);   // дать чужим потокам выйти из наших переходников
    MH_RemoveHook(MH_ALL_HOOKS);
    MH_Uninitialize();
    hooked_.clear();
    present_hooks_ = 0;
    installed_ = false;
}

bool installed() { return installed_; }
int present_hooks() { return present_hooks_; }
uint64_t frames() { return frames_.load(std::memory_order_relaxed); }

}  // namespace dxh
