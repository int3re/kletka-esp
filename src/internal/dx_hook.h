// Перехват вывода кадра игры: Present/Present1 у свопчейна DXGI (общий и для D3D11, и для D3D12),
// ResizeBuffers (смена разрешения) и ExecuteCommandLists (ловим очередь команд D3D12).
// Адреса функций берутся у временного свопчейна на скрытом окне — у DXGI они общие.
#pragma once
#include "common.h"

struct IDXGISwapChain;

namespace dxh {

using PresentCb = void (*)(IDXGISwapChain* sc);

bool install(PresentCb on_present, std::string& err);
void remove();
bool installed();
int present_hooks();    // сколько разных адресов Present перехвачено (1 или 2)
uint64_t frames();      // сколько кадров игры прошло через хук

}  // namespace dxh
