// D3D11 + DirectComposition: прозрачное (premultiplied alpha) окно поверх игры,
// flip-модель и vsync — минимальная задержка без «чёрного фона».
#pragma once
#include "common.h"

#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_3.h>

class Gfx {
public:
    ~Gfx() { release(); }
    bool init_window(HWND hwnd, int w, int h, std::string& err);   // свопчейн для окна (DComp)
    bool init_offscreen(int w, int h, std::string& err);           // демо: рендер в текстуру
    void resize(int w, int h);
    void begin(const float clear[4]);
    void present(bool vsync);
    void wait_frame();                                             // ждать, пока свопчейн готов (задержка 1 кадр)
    bool save_png(const std::wstring& path);                       // только offscreen
    void release();

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    int w = 0, h = 0;

private:
    bool create_device(std::string& err);
    void create_rtv();
    IDXGISwapChain1* sc_ = nullptr;
    HANDLE wait_ = nullptr;
    ID3D11RenderTargetView* rtv_ = nullptr;
    ID3D11Texture2D* off_ = nullptr;
    IDCompositionDevice* dcomp_ = nullptr;
    IDCompositionTarget* target_ = nullptr;
    IDCompositionVisual* visual_ = nullptr;
};

// сохранить готовые пиксели RGBA8 в PNG
bool save_rgba_png(const uint8_t* px, int w, int h, const std::wstring& path);

// сохранить текстуру (RGBA8 или BGRA8) в PNG; непрозрачно
bool save_texture_png(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, const std::wstring& path);

// загрузка картинки (PNG/JPG) через WIC в RGBA8
bool load_image_rgba(const std::wstring& path, std::vector<uint8_t>& px, int& w, int& h);
