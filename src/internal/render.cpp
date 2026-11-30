#include "render.h"

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_dx12.h>

#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>

namespace rnd {
namespace {

constexpr UINT SRV_COUNT = 64;   // дескрипторов под шрифты и картинки ImGui

std::string err_;
HWND hwnd_ = nullptr;
int api_ = 0;                    // 0 не определён, 11, 12
IDXGISwapChain* sc_ = nullptr;
bool backend_ = false;
double last_t_ = 0;

// ---- D3D11 ----
ID3D11Device* d11_ = nullptr;
ID3D11DeviceContext* ctx11_ = nullptr;
ID3D11RenderTargetView* rtv11_ = nullptr;

// ---- D3D12 ----
ID3D12Device* d12_ = nullptr;
IDXGISwapChain3* sc3_ = nullptr;
ID3D12CommandQueue* queue_ = nullptr;   // пойман хуком ExecuteCommandLists
ID3D12DescriptorHeap *rtv_heap_ = nullptr, *srv_heap_ = nullptr;
DXGI_FORMAT fmt12_ = DXGI_FORMAT_UNKNOWN;   // под какой формат и число буферов создан бэкенд ImGui
int nfr12_ = 0;
ID3D12GraphicsCommandList* cmd_ = nullptr;
ID3D12Fence* fence_ = nullptr;
HANDLE fence_ev_ = nullptr;
UINT64 fence_val_ = 0;
UINT srv_step_ = 0;
std::vector<UINT> srv_free_;
struct Frame {
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12Resource* buf = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
    UINT64 fence = 0;
};
std::vector<Frame> frames_;

template <class T>
void rel(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

// ---- дескрипторы SRV для ImGui (с 1.92 их может понадобиться несколько) ----
void srv_alloc(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE* cpu, D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
    if (srv_free_.empty()) {
        cpu->ptr = 0;
        gpu->ptr = 0;
        return;
    }
    const UINT i = srv_free_.back();
    srv_free_.pop_back();
    cpu->ptr = srv_heap_->GetCPUDescriptorHandleForHeapStart().ptr + SIZE_T(i) * srv_step_;
    gpu->ptr = srv_heap_->GetGPUDescriptorHandleForHeapStart().ptr + UINT64(i) * srv_step_;
}

void srv_release(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE) {
    if (!srv_heap_ || !srv_step_ || !cpu.ptr) return;
    const SIZE_T base = srv_heap_->GetCPUDescriptorHandleForHeapStart().ptr;
    if (cpu.ptr >= base) srv_free_.push_back(UINT((cpu.ptr - base) / srv_step_));
}

void drop_targets() {   // цели рендера привязаны к буферам свопчейна
    rel(rtv11_);
    if (!frames_.empty() && fence_ && fence_ev_) {   // дождаться GPU, иначе освободим занятое
        const UINT64 v = ++fence_val_;
        if (queue_ && SUCCEEDED(queue_->Signal(fence_, v)) && fence_->GetCompletedValue() < v) {
            fence_->SetEventOnCompletion(v, fence_ev_);
            WaitForSingleObject(fence_ev_, 1000);
        }
    }
    for (auto& f : frames_) {
        rel(f.alloc);
        rel(f.buf);
    }
    frames_.clear();
    rel(cmd_);
    rel(rtv_heap_);
    rel(sc3_);
}

void detect(IDXGISwapChain* sc) {
    if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d12_)))) {
        api_ = 12;
        return;
    }
    if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d11_)))) {
        d11_->GetImmediateContext(&ctx11_);
        api_ = 11;
        return;
    }
    err_ = "не удалось определить устройство свопчейна";
}

bool begin11(const DXGI_SWAP_CHAIN_DESC& d) {
    if (!rtv11_) {
        ID3D11Texture2D* back = nullptr;
        if (FAILED(sc_->GetBuffer(0, IID_PPV_ARGS(&back))) || !back) {
            err_ = "нет заднего буфера";
            return false;
        }
        if (FAILED(d11_->CreateRenderTargetView(back, nullptr, &rtv11_))) {
            D3D11_RENDER_TARGET_VIEW_DESC rd{};   // буфер типизирован не явно
            rd.Format = d.BufferDesc.Format;
            rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            d11_->CreateRenderTargetView(back, &rd, &rtv11_);
        }
        back->Release();
        if (!rtv11_) {
            err_ = "не создать цель рендера D3D11";
            return false;
        }
    }
    if (!backend_) {
        if (!ImGui_ImplDX11_Init(d11_, ctx11_)) {
            err_ = "ImGui D3D11 не запустился";
            return false;
        }
        backend_ = true;
    }
    ImGui_ImplDX11_NewFrame();
    return true;
}

bool create12(const DXGI_SWAP_CHAIN_DESC& d) {
    if (FAILED(sc_->QueryInterface(IID_PPV_ARGS(&sc3_)))) {
        err_ = "свопчейн без IDXGISwapChain3";
        return false;
    }
    const UINT n = std::max<UINT>(d.BufferCount, 2);
    D3D12_DESCRIPTOR_HEAP_DESC rh{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, n, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    if (FAILED(d12_->CreateDescriptorHeap(&rh, IID_PPV_ARGS(&rtv_heap_)))) {
        err_ = "не создать кучу RTV";
        return false;
    }
    if (!srv_heap_) {
        D3D12_DESCRIPTOR_HEAP_DESC sh{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SRV_COUNT,
                                      D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        if (FAILED(d12_->CreateDescriptorHeap(&sh, IID_PPV_ARGS(&srv_heap_)))) {
            err_ = "не создать кучу SRV";
            return false;
        }
        srv_step_ = d12_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        srv_free_.clear();
        for (UINT i = SRV_COUNT; i-- > 0;) srv_free_.push_back(i);
    }
    const UINT step = d12_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    frames_.resize(n);
    for (UINT i = 0; i < n; ++i) {
        Frame& f = frames_[i];
        if (FAILED(sc_->GetBuffer(i, IID_PPV_ARGS(&f.buf))) ||
            FAILED(d12_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&f.alloc)))) {
            err_ = "не создать буферы кадра D3D12";
            return false;
        }
        f.rtv = h;
        d12_->CreateRenderTargetView(f.buf, nullptr, f.rtv);
        h.ptr += step;
    }
    if (FAILED(d12_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, frames_[0].alloc, nullptr, IID_PPV_ARGS(&cmd_)))) {
        err_ = "не создать список команд";
        return false;
    }
    cmd_->Close();
    if (!fence_ && FAILED(d12_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)))) {
        err_ = "не создать барьер синхронизации";
        return false;
    }
    if (!fence_ev_) fence_ev_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    return true;
}

bool begin12(const DXGI_SWAP_CHAIN_DESC& d) {
    if (!queue_) {
        err_ = "очередь команд D3D12 ещё не поймана";
        return false;
    }
    if (frames_.empty() && !create12(d)) {
        drop_targets();
        return false;
    }
    // После смены разрешения игра могла сменить формат или число буферов (HDR и т. п.): бэкенд
    // ImGui создан под старые — пересоздаём (GPU уже дождались в drop_targets).
    if (backend_ && (d.BufferDesc.Format != fmt12_ || int(frames_.size()) != nfr12_)) {
        ImGui_ImplDX12_Shutdown();
        backend_ = false;
    }
    if (!backend_) {
        ImGui_ImplDX12_InitInfo ii;
        ii.Device = d12_;
        ii.CommandQueue = queue_;
        ii.NumFramesInFlight = int(frames_.size());
        ii.RTVFormat = d.BufferDesc.Format;
        ii.DSVFormat = DXGI_FORMAT_UNKNOWN;
        ii.SrvDescriptorHeap = srv_heap_;
        ii.SrvDescriptorAllocFn = srv_alloc;
        ii.SrvDescriptorFreeFn = srv_release;
        if (!ImGui_ImplDX12_Init(&ii)) {
            err_ = "ImGui D3D12 не запустился";
            return false;
        }
        backend_ = true;
        fmt12_ = d.BufferDesc.Format;
        nfr12_ = int(frames_.size());
    }
    ImGui_ImplDX12_NewFrame();
    return true;
}

void end11() {
    ID3D11RenderTargetView* old_rtv = nullptr;
    ID3D11DepthStencilView* old_dsv = nullptr;
    ctx11_->OMGetRenderTargets(1, &old_rtv, &old_dsv);   // вернём игре её цели
    ctx11_->OMSetRenderTargets(1, &rtv11_, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    ctx11_->OMSetRenderTargets(1, &old_rtv, old_dsv);
    rel(old_rtv);
    rel(old_dsv);
}

void end12() {
    const UINT i = sc3_->GetCurrentBackBufferIndex();
    if (i >= frames_.size()) return;
    Frame& f = frames_[i];
    if (f.fence && fence_->GetCompletedValue() < f.fence) {   // GPU ещё рисует этим аллокатором
        fence_->SetEventOnCompletion(f.fence, fence_ev_);
        WaitForSingleObject(fence_ev_, 1000);
    }
    if (FAILED(f.alloc->Reset()) || FAILED(cmd_->Reset(f.alloc, nullptr))) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = f.buf;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cmd_->ResourceBarrier(1, &b);
    cmd_->OMSetRenderTargets(1, &f.rtv, FALSE, nullptr);
    cmd_->SetDescriptorHeaps(1, &srv_heap_);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), cmd_);
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    cmd_->ResourceBarrier(1, &b);
    if (FAILED(cmd_->Close())) return;
    ID3D12CommandList* lists[] = {cmd_};
    queue_->ExecuteCommandLists(1, lists);
    f.fence = ++fence_val_;
    queue_->Signal(fence_, f.fence);
}

}  // namespace

void set_queue(ID3D12CommandQueue* q) {
    if (!queue_ && q) queue_ = q;
}
bool has_queue() { return queue_ != nullptr; }

bool begin_frame(IDXGISwapChain* sc, float& W, float& H) {
    if (!sc) return false;
    if (sc_ && sc_ != sc) {   // игра пересоздала свопчейн
        drop_targets();
        sc_ = nullptr;
    }
    DXGI_SWAP_CHAIN_DESC d{};
    if (FAILED(sc->GetDesc(&d)) || !d.BufferDesc.Width || !d.BufferDesc.Height) return false;
    sc_ = sc;
    hwnd_ = d.OutputWindow;
    W = float(d.BufferDesc.Width);
    H = float(d.BufferDesc.Height);
    if (api_ == 0) detect(sc);
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(W, H);
    const double now = now_s();
    io.DeltaTime = float(std::clamp(last_t_ > 0 ? now - last_t_ : 1.0 / 60, 1e-4, 0.5));
    last_t_ = now;
    const bool ok = api_ == 11 ? begin11(d) : api_ == 12 ? begin12(d) : false;
    if (ok) {
        err_.clear();
        ImGui::NewFrame();
    }
    return ok;
}

void end_frame() {
    ImGui::Render();
    if (api_ == 11 && rtv11_)
        end11();
    else if (api_ == 12 && !frames_.empty())
        end12();
}

void on_resize() {
    drop_targets();
    sc_ = nullptr;
}

void shutdown() {
    if (backend_) {
        if (api_ == 11)
            ImGui_ImplDX11_Shutdown();
        else if (api_ == 12)
            ImGui_ImplDX12_Shutdown();
        backend_ = false;
    }
    drop_targets();
    rel(srv_heap_);
    rel(fence_);
    if (fence_ev_) {
        CloseHandle(fence_ev_);
        fence_ev_ = nullptr;
    }
    rel(ctx11_);
    rel(d11_);
    rel(d12_);
    queue_ = nullptr;
    sc_ = nullptr;
    api_ = 0;
}

const char* api_name() { return api_ == 12 ? "D3D12" : api_ == 11 ? "D3D11" : "—"; }
const std::string& error() { return err_; }
HWND window() { return hwnd_; }

}  // namespace rnd
