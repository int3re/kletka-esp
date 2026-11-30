// Отрисовка ImGui поверх свопчейна САМОЙ ИГРЫ (мы внутри её процесса).
// D3D11 или D3D12 определяется по свопчейну на первом кадре.
#pragma once
#include "common.h"

struct IDXGISwapChain;
struct ID3D12CommandQueue;

namespace rnd {

// Очередь команд D3D12 ловится хуком ExecuteCommandLists — без неё рисовать нечем.
void set_queue(ID3D12CommandQueue* q);
bool has_queue();            // очередь уже поймана — хуку ExecuteCommandLists больше нечего делать

// Начало кадра: при первом вызове создаёт всё нужное. false — рисовать нечем.
// W/H — размер заднего буфера игры.
bool begin_frame(IDXGISwapChain* sc, float& W, float& H);
void end_frame();            // вывод на экран поверх картинки игры

void on_resize();            // игра пересоздаёт буферы — выбросить цели рендера
void shutdown();             // снять всё (перед выгрузкой DLL)

const char* api_name();      // «D3D12» / «D3D11» / «—»
const std::string& error();  // почему не удалось начать рисовать
HWND window();               // окно игры (из свопчейна)

}  // namespace rnd
