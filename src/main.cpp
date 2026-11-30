// KLETKA ESP (C++) — прозрачный оверлей поверх игры. Только одиночка / свой PvE-кооп.
//   kletka_esp.exe                     оверлей (END — выход, F10 — меню)
//   kletka_esp.exe --selftest [сек]    маленькое окно 460x140, закрывается само
//   kletka_esp.exe --demo out.png [--bg кадр.png] [--menu N] [--search текст] [--map] [--boss] [--alert]   рендер в файл (без окна)
//   kletka_esp.exe --scan-test [сек]   проверка сканера на запущенной игре (только чтение)
//   kletka_esp.exe --bench [сек] [--png f]  замер отрисовки без окна (только чтение)
//   kletka_esp.exe --bench-demo [кадров] [--menu N] [--far] [--map] [--live]   замер на синтетической сцене (без игры)
//   kletka_esp.exe --outline-only      только обводка, без окна оверлея (END — выход)
// Разведка по живой игре (только чтение, без окна):
//   --probe                       сводка по предметам/контейнерам/ловушкам
//   --find слово[,слово]          объекты, у которых класс/имя содержит слово + их свойства
//   --prop слово[,слово]          классы, у которых есть свойство с таким именем (+смещение)
//   --class ИмяКласса             все свойства класса по смещениям
//   --struct ИмяСтруктуры         поля структуры/класса по смещениям (с вложенными)
//   --funcs ИмяКласса             функции класса и их параметры (для вызова через ProcessEvent)
//   --names слово[,слово]         поиск по пулу имён движка (так нашлись теги прочности)
//   --item                        определения лежащих предметов: категория, цена, фрагменты
//   --inv / --dura / --mine       вещи, их счётчики тегов, мой инвентарь
//   --god-test                    что сделал бы тренер (ничего не пишет)
#include "gfx.h"
#include "scanner.h"
#include "trainer.h"
#include "ui.h"

#include <imgui.h>
#include <imgui_impl_dx11.h>

#include <bit>
#include <dwmapi.h>
#include <functional>
#include <regex>
#include <shellapi.h>

namespace {

void out(const std::string& s) {
    static bool tried = false;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if ((!h || h == INVALID_HANDLE_VALUE) && !tried) {
        tried = true;
        if (AttachConsole(ATTACH_PARENT_PROCESS)) h = GetStdHandle(STD_OUTPUT_HANDLE);
    }
    if (h && h != INVALID_HANDLE_VALUE) {
        DWORD n;
        const std::string line = s + "\n";
        WriteFile(h, line.data(), DWORD(line.size()), &n, nullptr);
    }
    append_utf8_file(exe_dir() + L"\\esp_log.txt", local_time("[%H:%M:%S] ") + s);
}

LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

HWND make_window(int x, int y, int w, int h) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"KletkaEspOverlay";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    // клик-сквозь: LAYERED + TRANSPARENT; без фокуса; не в панели задач
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW |
                                    WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP,
                                wc.lpszClassName, L"KLETKA ESP", WS_POPUP, x, y, w, h, nullptr, nullptr, wc.hInstance,
                                nullptr);
    if (!hwnd) return nullptr;
    SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    return hwnd;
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

bool imgui_init(Gfx& g, Ui& ui, std::string& err) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(float(g.w), float(g.h));
    io.DeltaTime = 1.0f / 60;
    if (!ui.load_fonts(exe_dir_u8() + "\\fonts", err)) return false;
    return ImGui_ImplDX11_Init(g.dev, g.ctx);
}

void imgui_shutdown() {
    ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
}

// Нажать клавишу за игрока (автоподбор — E, автолечение — слот аптечки). В движок не лезем —
// обычный ввод. Отпускаем через кадр: мгновенное «нажал-отпустил» игра может не заметить.
// vk = 0 — ничего не жать (но начатое нажатие всё равно отпустить).
void press_key(double now, int vk) {
    static double down_t = 0;
    static int down_vk = 0;
    auto key = [](int k, DWORD flags) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = WORD(k);
        in.ki.wScan = WORD(MapVirtualKeyW(UINT(k), MAPVK_VK_TO_VSC));
        in.ki.dwFlags = KEYEVENTF_SCANCODE | flags;
        SendInput(1, &in, sizeof in);
    };
    if (down_t == 0) {
        if (!vk) return;
        key(vk, 0);
        down_vk = vk;
        down_t = now;
    } else if (now - down_t > 0.08) {
        key(down_vk, KEYEVENTF_KEYUP);
        down_t = 0;
    }
}

// ================= демо-сцена (без игры): проверка дизайна в PNG =================
struct Demo {
    float W, H;
    ue::Cam cam;
    V3 world(float sx, float sy, double d) const {   // экран + дальность -> мир (камера смотрит вдоль +X)
        const double t = std::tan(cam.fov * 3.14159265358979 / 360), asp = W / double(H);
        const double xx = (sx / (W / 2.0) - 1) * d * t, yy = (1 - sy / (H / 2.0)) * d * t / asp;
        return {d, xx, yy};
    }
    float fx(float x) const { return x / 1600.f * W; }
    float fy(float y) const { return y / 900.f * H; }
};

std::shared_ptr<SkelLayout> demo_layout() {
    auto lay = std::make_shared<SkelLayout>();
    for (int k = 0; k < 19; ++k) lay->bones.push_back(k);
    const int links[][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {2, 5}, {5, 6}, {6, 7}, {7, 8}, {2, 9}, {9, 10},
                            {10, 11}, {11, 12}, {4, 13}, {13, 14}, {14, 15}, {4, 16}, {16, 17}, {17, 18}};
    for (auto& l : links) lay->links.emplace_back(l[0], l[1]);
    lay->head = 0, lay->neck = 1, lay->pelvis = 4, lay->humanoid = true, lay->max_bone = 18, lay->nbones = 19;
    return lay;
}

std::vector<V3> demo_bones(const V3& feet, float lean) {
    const float b[19][2] = {{0, 170},   {0, 152},   {0, 140},   {0, 105},  {0, 95},   {-9, 146}, {-21, 142},
                            {-27, 114}, {-30, 88},  {9, 146},   {21, 142}, {28, 114}, {33, 90},  {-10, 92},
                            {-13, 50},  {-15, 8},   {10, 92},   {13, 50},  {16, 8}};
    std::vector<V3> v;
    for (auto& p : b) v.push_back({feet.x, feet.y + p[0] + lean * p[1] / 170.f * 8, feet.z + p[1]});
    return v;
}

int run_demo(const std::wstring& out_png, const std::wstring& bg, int menu_sec, bool alert, const std::wstring& search, bool map,
             bool boss) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::vector<uint8_t> px;
    int bw = 1600, bh = 900;
    const bool have_bg = !bg.empty() && load_image_rgba(bg, px, bw, bh);
    Gfx g;
    std::string err;
    if (!g.init_offscreen(bw, bh, err)) {
        out("демо: " + err);
        return 1;
    }
    Settings cfg;
    cfg.set("route", true);
    cfg.set("search", "отмычка");
    cfg.set("preset", "Лут");
    cfg.set("godmode", true);   // в демо показываем и строку тренера
    cfg.set("nobreak", true);
    for (const char* k : {"nofall", "noslow", "infammo", "nospread", "novfx"}) cfg.set(k, true);
    cfg.set("speed_mult", 4);
    // проверка вида: KLETKA_DEMO_SET="ключ=значение,…" (true / false / число / строка)
    wchar_t sbuf[1024];
    if (const DWORD n = GetEnvironmentVariableW(L"KLETKA_DEMO_SET", sbuf, 1024); n && n < 1024)
        for (const auto& kv : split(to_utf8(sbuf, n), ',')) {
            const size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = strip(kv.substr(0, eq)), v = strip(kv.substr(eq + 1));
            if (v == "true" || v == "false")
                cfg.set(k.c_str(), v == "true");
            else if (!v.empty() && (std::isdigit(uint8_t(v[0])) || v[0] == '-'))
                cfg.set(k.c_str(), std::atoi(v.c_str()));
            else
                cfg.set(k.c_str(), v);
        }
    Ui ui(cfg);
    if (!imgui_init(g, ui, err)) {
        out("демо: " + err);
        return 1;
    }
    ID3D11ShaderResourceView* srv = nullptr;
    if (have_bg) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = UINT(bw), td.Height = UINT(bh), td.MipLevels = 1, td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM, td.SampleDesc.Count = 1, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd{px.data(), UINT(bw * 4), 0};
        ID3D11Texture2D* tex = nullptr;
        if (SUCCEEDED(g.dev->CreateTexture2D(&td, &sd, &tex))) {
            g.dev->CreateShaderResourceView(tex, nullptr, &srv);
            tex->Release();
        }
    }
    Demo D{float(bw), float(bh), {}};
    D.cam.loc = {0, 0, 0};
    D.cam.rot = {0, 0, 0};
    D.cam.fov = 90;
    Snapshot s;
    s.ready = true;
    s.state = "ok";
    s.hl_status = "вкл";
    s.floor = 12;
    s.stats.picked = {{"бутылка", 5}, {"мина-бомба", 4}, {"гвоздомёт", 2}};
    s.stats.n = 23;
    s.stats.value = 69;
    s.trainer.god = s.trainer.nobreak = true;   // демо: показать строку тренера
    s.trainer.items = 4;
    s.trainer.note = "бессмертие · прочность: 4";
    auto lay = demo_layout();
    {   // надзиратель вдали (или рядом — для тревоги)
        CharRec e;
        e.obj = 1;
        e.name = boss ? "мать червей" : "надзиратель";
        e.boss = boss;
        e.lay = lay;
        e.hp_val = 70, e.mx_val = 100;
        const double d = alert ? 600 : 2400;
        e.loc = D.world(D.fx(1150), D.fy(alert ? 560 : 312), d);
        e.demo_bones = demo_bones(e.loc, 0.2f);
        s.enemies.push_back(e);
    }
    {   // тиммейт
        CharRec p;
        p.obj = 2;
        p.name = "Шурик";
        p.lay = lay;
        p.hp_val = 62, p.mx_val = 100;
        p.loc = D.world(D.fx(250), D.fy(640), 700);
        p.demo_bones = demo_bones(p.loc, -0.3f);
        s.players.push_back(p);
    }
    auto cont = [&](const char* name, float x, float y, double d) {
        ContRec c;
        c.obj = 100 + s.containers.size();
        c.name = name;
        c.group = cls::container_group(name);
        c.style = cls::container_style(name);
        c.lever = has(lower(name), "lever");
        c.loc = D.world(D.fx(x), D.fy(y), d);
        s.containers.push_back(c);
    };
    cont("B_DoorBase_Locked_C", 880, 236, 1500);
    cont("B_Crate_Wood_C", 1025, 300, 1400);
    cont("B_Crate_Wood_C", 1060, 302, 1420);
    cont("B_Crate_Wood_C", 335, 392, 300);
    cont("B_SafeCase_C", 0, 0, 0);
    s.containers.back().loc = {1500, 2800, 0};   // справа за краем кадра
    cont("B_InteractiveMonument_PerksReroll_C", 0, 0, 0);
    s.containers.back().loc = {-2100, 0, -100};  // за спиной
    s.cage = {true, 98, 140, 129, 140, 47, 180};
    s.quests.push_back({"разбить ящики", 3, 10});
    ElevRec el;
    el.obj = 300;
    el.loc = {-800, -2500, 0};                    // слева сзади
    s.elevators.push_back(el);
    auto item = [&](const char* label, const char* cat, int cost, const char* rar, float x, float y, double d,
                    bool upg = false) {
        ItemRec i;
        i.obj = 400 + s.items.size();
        i.label = label;
        i.cat = cat;
        i.cost = cost;
        i.rarity = rar;
        i.upgrade = upg;
        i.loc = D.world(D.fx(x), D.fy(y), d);
        s.items.push_back(i);
    };
    item("отмычка", "инструмент", 30, "Rare", 870, 430, 900);
    item("эссенция: кислота", "апгрейд", 0, "", 1210, 452, 1100, true);   // апгрейд: своя плашка и стрелка
    item("шестерня", "ресурс", 5, "", 300, 470, 2300, true);
    const float px0 = 520, py0 = 500;
    const char* pile[][3] = {{"чифир", "расходник", "Rare"}, {"чифир", "расходник", "Rare"}, {"водка", "расходник", ""},
                             {"водка", "расходник", ""},     {"бутылка", "разное", ""},     {"бутылка", "разное", ""},
                             {"бутылка", "разное", ""}};
    for (int k = 0; k < 7; ++k) item(pile[k][0], pile[k][1], 3, pile[k][2], px0 + (k % 4) * 6, py0 + (k / 4) * 4, 500 + k * 3);
    item("аптечка", "расходник", 12, "", 1300, 620, 650);
    TrapRec t;
    t.obj = 500;
    t.label = "мина взрывная";
    t.group = "t_mine";
    t.loc = D.world(D.fx(690), D.fy(alert ? 680 : 621), alert ? 450 : 700);
    s.traps.push_back(t);
    if (menu_sec >= 0) ui.demo_menu(menu_sec / 10, menu_sec % 10);   // --menu 3 — раздел 0 вкладка 3; 21 — раздел 2
    if (!search.empty()) ui.demo_search(to_utf8(search.data(), search.size()));
    ui.map_open = map;
    ui.fps = 61;
    ui.frame_ms = 1.9f;
    // кадр анимации: KLETKA_DEMO_T=секунды — время сцены (шаг, поворот, махи); кадры по 1/60 с
    double t_demo = -1;
    if (const DWORD n = GetEnvironmentVariableW(L"KLETKA_DEMO_T", sbuf, 1024); n && n < 1024) t_demo = 1000 + _wtof(sbuf);
    ui.demo_clock = t_demo > 0;
    for (int frame = 0; frame < 3; ++frame) {
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(float(bw), float(bh));
        io.DeltaTime = 1.0f / 60;
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        if (srv) ImGui::GetBackgroundDrawList()->AddImage(ImTextureRef((ImTextureID)(intptr_t)srv), ImVec2(0, 0), ImVec2(float(bw), float(bh)));
        ui.draw(ImGui::GetForegroundDrawList(), s, nullptr, float(bw), float(bh), t_demo > 0 ? t_demo + frame / 60.0 : now_s(),
                &D.cam);
        ImGui::Render();
        const float clear[4] = {0.03f, 0.035f, 0.05f, 1};
        g.begin(clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }
    const bool ok = g.save_png(out_png);
    if (srv) srv->Release();
    imgui_shutdown();
    out(ok ? "демо сохранено" : "демо: не удалось сохранить PNG");
    return ok ? 0 : 1;
}

// ================= замер отрисовки на тяжёлой синтетической сцене (без игры, без окна) =================
// menu_sec >= 0 — с открытым меню (как --demo --menu); far_all — «без огр.» и подписи дальних; map — план этажа;
// live — с чтениями памяти, как внутри игры
int run_bench_demo(int frames, int menu_sec, bool far_all, bool map, bool live) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const int W = 1920, H = 1080;
    Gfx g;
    std::string err;
    Settings cfg;
    cfg.set("route", true);
    cfg.set("search", "отмычка");
    if (far_all) {
        cfg.set("dist_step", 3);
        cfg.set("far_names", true);
    }
    Ui ui(cfg);
    if (!g.init_offscreen(W, H, err) || !imgui_init(g, ui, err)) {
        out("bench-demo: " + err);
        return 1;
    }
    Demo D{float(W), float(H), {}};
    D.cam.fov = 90;
    Snapshot s;
    s.ready = true;
    s.hl_status = "вкл";
    uint32_t rng = 12345;
    auto rnd = [&](float a, float b) {
        rng = rng * 1664525u + 1013904223u;
        return a + (b - a) * float(rng >> 8) / float(1 << 24);
    };
    auto lay = demo_layout();
    for (int k = 0; k < 15; ++k) {   // враги
        CharRec e;
        e.obj = 1 + k;
        e.name = k % 3 ? "надзиратель" : "крыса";
        e.animal = k % 3 == 0;
        e.lay = lay;
        e.hp_val = 40 + k * 4, e.mx_val = 100;
        e.loc = D.world(rnd(100, 1820), rnd(300, 700), rnd(500, 4000));
        e.demo_bones = demo_bones(e.loc, rnd(-0.4f, 0.4f));
        s.enemies.push_back(e);
    }
    const char* names[] = {"отмычка", "чифир", "водка", "бутылка", "аптечка", "бинт", "патроны", "граната", "хлам"};
    const char* rar[] = {"", "", "", "Rare", "", "Legendary", "", "", "Common"};
    for (int k = 0; k < 160; ++k) {   // предметы: кучами и поодиночке
        ItemRec i;
        i.obj = 1000 + k;
        i.label = names[k % 9];
        i.cat = "расходник";
        i.cost = 1 + k % 30;
        i.rarity = rar[k % 9];
        const int pile = k / 8;
        i.loc = D.world(150 + (pile * 97) % 1600 + rnd(-8, 8), 380 + (pile * 53) % 500 + rnd(-6, 6), 400 + (pile * 131) % 3000);
        s.items.push_back(i);
    }
    const char* conts[] = {"B_Crate_Wood_C", "B_Locker_Prison_C", "B_Fridge_C", "B_SafeCase_C", "B_FuseBox_C",
                           "B_InteractiveMonument_PerksReroll_C", "B_DoorBase_Locked_C", "B_PorkMeat_C"};
    for (int k = 0; k < 100; ++k) {
        ContRec c;
        c.obj = 3000 + k;
        c.name = conts[k % 8];
        c.group = cls::container_group(c.name);
        c.style = cls::container_style(c.name);
        c.loc = D.world(rnd(40, 1880), rnd(250, 800), rnd(200, 2900));
        s.containers.push_back(c);
    }
    for (int k = 0; k < 30; ++k) {
        TrapRec t;
        t.obj = 5000 + k;
        t.label = k % 2 ? "мина взрывная" : "слизь";
        t.group = k % 2 ? "t_mine" : "t_other";
        t.loc = D.world(rnd(100, 1820), rnd(560, 1000), rnd(300, 5500));
        s.traps.push_back(t);
    }
    if (far_all)   // «без огр.»: вещи всего этажа, большинство — далеко
        for (int k = 0; k < 600; ++k) {
            ItemRec i;
            i.obj = 20000 + k;
            i.label = names[k % 9];
            i.cat = "расходник";
            i.cost = 1 + k % 30;
            i.rarity = rar[k % 9];
            i.loc = D.world(rnd(0, 1920), rnd(300, 900), rnd(4000, 30000));
            s.items.push_back(i);
        }
    if (menu_sec >= 0) ui.demo_menu(menu_sec / 10, menu_sec % 10);
    ui.map_open = map;
    // live: объекты «живут» в памяти этого же процесса, и отрисовка читает их как внутри игры
    // (слот таблицы объектов, позиция, HP) — замеряются и чтения, и кэши кадра
    Process self;
    struct FakeSlot {
        uint32_t pad, flags;
        uint64_t obj, extra;
    };
    std::vector<FakeSlot> fslots;
    std::vector<V3> flocs;
    std::vector<float> fhp;
    if (live) {
        self.attach_internal();
        const size_t n = s.items.size() + s.containers.size() + s.traps.size() + s.enemies.size();
        fslots.reserve(n);   // адреса не должны переезжать
        flocs.reserve(n);
        fhp.reserve(s.enemies.size() * 2);
        auto back = [&](Recipe& r) {
            fslots.push_back({0, 0, r.obj, 0});
            flocs.push_back(r.loc);
            r.slot = uint64_t(&fslots.back());
            r.rc = uint64_t(&flocs.back());
            r.rel = 0;
        };
        for (auto& i : s.items) back(i);
        for (auto& c : s.containers) back(c);
        for (auto& t : s.traps) back(t);
        for (auto& e : s.enemies) {
            back(e);
            fhp.push_back(e.hp_val);
            e.hp = uint64_t(&fhp.back());
            fhp.push_back(e.mx_val);
            e.mx = uint64_t(&fhp.back());
            e.lay = nullptr;   // костей в памяти нет — рамкой
        }
    }
    std::vector<double> dms, rms;
    for (int f = 0; f < frames; ++f) {
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(float(W), float(H));
        io.DeltaTime = 1.0f / 60;
        const double t0 = now_s();
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        ui.draw(ImGui::GetForegroundDrawList(), s, live ? &self : nullptr, float(W), float(H), t0, &D.cam);
        const double t1 = now_s();
        ImGui::Render();
        const float clear[4] = {0, 0, 0, 0};
        g.begin(clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g.ctx->Flush();
        const double t2 = now_s();
        if (f >= 5) dms.push_back((t1 - t0) * 1000), rms.push_back((t2 - t1) * 1000);
    }
    auto stat = [](std::vector<double> v) {
        std::sort(v.begin(), v.end());
        double sum = 0;
        for (double x : v) sum += x;
        return std::format("сред {:.3f} мс, p95 {:.3f} мс", sum / v.size(), v[v.size() * 95 / 100]);
    };
    const ImDrawData* dd = ImGui::GetDrawData();
    const char* lnames[8] = {"подготовка", "персонажи", "сбор подписей", "слияние+карточки", "маршрут", "стрелки", "радар",
                            "HUD+панели"};
    std::string pr;
    for (int k = 0; k < 8; ++k) pr += std::format("{} {:.3f}; ", lnames[k], ui.prof[k] / frames);
    out("по слоям (мс/кадр): " + pr + std::format(" | из них карточки {:.3f}, рисование карточек {:.3f} | кучи {:.3f} блоки {:.3f} слияние {:.3f}", ui.prof[8] / frames, ui.prof[9] / frames, ui.prof[10] / frames, ui.prof[11] / frames, ui.prof[12] / frames));
    out(std::format("bench-demo {} кадров: раскладка+подписи {}; рендер ImGui {}; вершин {}",
                    dms.size(), stat(dms), stat(rms), dd ? dd->TotalVtxCount : 0));
    imgui_shutdown();
    return 0;
}

// ================= сам оверлей =================
int run_overlay(int selftest_s) {
    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"KLETKA_ESP_CPP_SINGLE");
    if (!selftest_s && GetLastError() == ERROR_ALREADY_EXISTS) {
        out("оверлей уже запущен");
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int ox = 0, oy = 0, W = sw, H = sh;
    if (selftest_s) ox = 20, oy = 20, W = 460, H = 140;
    HWND hwnd = make_window(ox, oy, W, H);
    if (!hwnd) {
        out("не создать окно");
        return 1;
    }
    Gfx g;
    std::string err;
    if (!g.init_window(hwnd, W, H, err)) {
        out("графика: " + err);
        DestroyWindow(hwnd);
        return 1;
    }
    Settings cfg;
    const std::wstring spath = settings_path();
    if (!cfg.load(spath)) {
        // первый запуск: взять настройки Python-версии (KLETKA\HP_Trainer\esp_settings.json)
        std::wstring d = exe_dir();
        for (int k = 0; k < 4 && !d.empty(); ++k) {
            if (cfg.load(d + L"\\HP_Trainer\\esp_settings.json")) {
                cfg.save(spath);
                break;
            }
            const size_t cut = d.find_last_of(L"\\/");
            if (cut == std::wstring::npos) break;
            d.resize(cut);
        }
    }
    long long cfg_mtime = file_mtime(spath);
    Ui ui(cfg);
    if (!imgui_init(g, ui, err)) {
        out("ImGui: " + err);
        return 1;
    }
    SharedSettings shared;
    shared.publish(cfg);
    std::unique_ptr<Scanner> scanner;
    if (!selftest_s) {
        scanner = std::make_unique<Scanner>(shared, Scanner::Options{});
        scanner->start();
    }
    Process rd;   // чтения отрисовки (свой HANDLE)
    double dirty_t = 0, last_t = now_s(), mtime_t = 0, topmost_t = 0;
    const double t_start = now_s();
    bool selftest_ok = false;
    if (selftest_s) {
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        const bool styles = (ex & WS_EX_TRANSPARENT) && (ex & WS_EX_LAYERED) && (ex & WS_EX_NOACTIVATE);
        POINT c{ox + W / 2, oy + H / 2};
        const bool passes = WindowFromPoint(c) != hwnd;
        selftest_ok = styles && passes;
        out(std::format("[selftest] styles={} clickthrough={} ok={}", styles, passes, selftest_ok));
    }
    Snapshot empty;
    while (pump()) {
        g.wait_frame();
        const double now = now_s();
        auto snap = scanner ? scanner->snapshot() : std::make_shared<const Snapshot>(empty);
        // автоскрытие: в фокусе окно игры?
        bool game_fg = true;
        if (snap->pid && !selftest_s) {
            DWORD p = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &p);
            game_fg = p == snap->pid;
        }
        const bool active = !selftest_s && (game_fg || !cfg.b("autohide"));
        const auto keys = ui.poll_keys(now, active, *snap);
        if (keys.quit) break;
        if (keys.dump && scanner) scanner->request_dump();
        if (keys.changed) {
            dirty_t = now;
            shared.publish(cfg);
        }
        if (dirty_t && now - dirty_t > 0.4) {   // сохранить (сканер уже получил копию)
            cfg.save(spath);
            cfg_mtime = file_mtime(spath);
            dirty_t = 0;
        }
        if (now - mtime_t > 1.0) {   // файл настроек поменяли руками — перечитать
            mtime_t = now;
            const long long m = file_mtime(spath);
            if (m && m != cfg_mtime && !dirty_t) {
                cfg_mtime = m;
                cfg.load(spath);
                shared.publish(cfg);
            }
        }
        // окно — по клиентской области игры
        if (!selftest_s && snap->has_rect && (snap->rx != ox || snap->ry != oy || snap->rw != W || snap->rh != H)) {
            ox = snap->rx, oy = snap->ry, W = snap->rw, H = snap->rh;
            SetWindowPos(hwnd, HWND_TOPMOST, ox, oy, W, H, SWP_NOACTIVATE);
            g.resize(W, H);
        } else if (now - topmost_t > 1.0) {
            topmost_t = now;
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        if (snap->pid && rd.pid() != snap->pid) rd.attach(L"KLETKA-Win64-Shipping.exe", true);
        const bool hidden = !selftest_s && cfg.b("autohide") && !game_fg;
        const double t0 = now_s();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(float(g.w), float(g.h));
        io.DeltaTime = float(std::max(1e-4, now - last_t));
        last_t = now;
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        if (selftest_s) {
            Snapshot st;
            st.state = std::format("SELFTEST: клик-сквозь {} · закроюсь через {:.0f} с", selftest_ok ? "OK" : "FAIL",
                                   std::max(0.0, selftest_s - (now - t_start)));
            ui.draw(dl, st, nullptr, float(g.w), float(g.h), now);
        } else if (!hidden) {
            ui.draw(dl, *snap, rd.attached() ? &rd : nullptr, float(g.w), float(g.h), now);
            god_top_up(rd, snap->trainer);
            move_top_up(rd, snap->trainer);
            drunk_top_up(rd, snap->trainer, now);
            djump_top_up(rd, snap->trainer, now);
            vfx_top_up(rd, snap->trainer);
            fall_top_up(rd, snap->trainer);
            press_key(now, game_fg && !ui.menu_open ? ui.want_vk : 0);
            if (ui.want_tp) {
                ui.want_tp = false;
                if (scanner) scanner->request_teleport(ui.tp_to);
            }
            if (ui.want_pick) {
                ui.want_pick = false;
                if (scanner) scanner->request_pick(ui.pick_obj);
            }
            if (ui.cfg_dirty) {
                ui.cfg_dirty = false;
                dirty_t = now;
                shared.publish(cfg);
            }
        }
        ImGui::Render();
        const float clear[4] = {0, 0, 0, 0};
        g.begin(clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        const double ms = (now_s() - t0) * 1000;
        ui.frame_ms = ui.frame_ms * 0.9f + float(ms) * 0.1f;
        g.present(true);
        const double dt = now_s() - now;
        if (dt > 0) ui.fps = ui.fps * 0.9f + float(1.0 / dt) * 0.1f;
        if (hidden) Sleep(50);                                       // игра не в фокусе — не тратим GPU
        else if (!selftest_s && !snap->ready && !ui.menu_open) Sleep(90);   // ждём игру: ~10 кадров/с хватит
        if (selftest_s && now - t_start > selftest_s) break;
    }
    if (dirty_t) cfg.save(spath);
    if (rd.attached()) move_release(rd);   // бег и прыжок — как считает игра
    if (scanner) scanner->stop();   // снимает обводку
    imgui_shutdown();
    g.release();
    DestroyWindow(hwnd);
    if (mtx) CloseHandle(mtx);
    return selftest_s ? (selftest_ok ? 0 : 2) : 0;
}

// ================= замер отрисовки на живой игре (без окна, только чтение) =================
bool capture_screen(int x, int y, int w, int h, std::vector<uint8_t>& px) {
    HDC scr = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(scr);
    HBITMAP bmp = CreateCompatibleBitmap(scr, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    const bool ok = BitBlt(mem, 0, 0, w, h, scr, x, y, SRCCOPY | CAPTUREBLT);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    px.resize(size_t(w) * h * 4);
    const int lines = GetDIBits(mem, bmp, 0, UINT(h), px.data(), &bi, DIB_RGB_COLORS);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, scr);
    for (size_t i = 0; i < px.size(); i += 4) {
        std::swap(px[i], px[i + 2]);
        px[i + 3] = 255;
    }
    return ok && lines == h;
}

int run_bench(int seconds, const std::wstring& png) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SharedSettings shared;
    Settings cfg;
    cfg.load(settings_path());
    cfg.set("runlog", false);
    cfg.set("outline", false);
    // замер — только чтение: вид меток берём из настроек, а тренер сканера выключен целиком
    // (иначе включённые в файле бессмертие, урон и пр. записались бы в игру)
    Settings scfg = cfg;
    for (const char* k : {"godmode", "nobreak", "nospread", "infammo", "noheat", "noslow", "novfx", "nofall", "noclip",
                          "car_noclip", "norecoil", "flashlight", "fastpunch", "onehit", "autoloot", "cage_fuel", "cage_fix",
                          "ceiling", "ice", "drunk", "vampire", "hedgehog", "kick", "boom", "chaos", "third"})
        scfg.set(k, false);
    scfg.set("body_scale", 3);   // ×1
    scfg.set("anim_rate", 2);    // ×1
    scfg.set("gravity", 0);
    scfg.set("fov", 0);
    for (const char* k : {"dmg_mult", "speed_mult", "jump_mult", "reach", "weight_mult", "luck_mult", "defuse_mult",
                          "cage_speed", "cage_scan", "veh_power", "inv_size"})
        scfg.set(k, 0);
    shared.publish(scfg);
    Scanner sc(shared, Scanner::Options{false, 0.5});
    sc.start();
    std::shared_ptr<const Snapshot> snap;
    for (int k = 0; k < 100; ++k) {
        snap = sc.snapshot();
        if (snap->ready && snap->cam_base) break;
        Sleep(200);
    }
    if (!snap->ready || !snap->cam_base) {
        out("bench: нет уровня/камеры (" + snap->state + ")");
        return 1;
    }
    const int W = snap->has_rect ? snap->rw : 1920, H = snap->has_rect ? snap->rh : 1080;
    Process rd;
    rd.attach(L"KLETKA-Win64-Shipping.exe");
    Gfx g;
    std::string err;
    Ui ui(cfg);
    if (!g.init_offscreen(W, H, err) || !imgui_init(g, ui, err)) {
        out("bench: " + err);
        return 1;
    }
    std::vector<double> dms, tms;
    std::vector<uint64_t> rds;
    const double t_end = now_s() + seconds;
    while (now_s() < t_end) {
        const double t0 = now_s();
        snap = sc.snapshot();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(float(W), float(H));
        io.DeltaTime = 1.0f / 60;
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        const uint64_t r0 = Process::reads;
        ui.draw(ImGui::GetForegroundDrawList(), *snap, &rd, float(W), float(H), t0);
        const double t1 = now_s();
        rds.push_back(Process::reads - r0);
        ImGui::Render();
        const float clear[4] = {0, 0, 0, 0};
        g.begin(clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g.ctx->Flush();
        const double t2 = now_s();
        dms.push_back((t1 - t0) * 1000);
        tms.push_back((t2 - t0) * 1000);
        const double left = 1.0 / 60 - (now_s() - t0);
        if (left > 0) Sleep(DWORD(left * 1000));
    }
    auto stat = [](std::vector<double> v) {
        std::sort(v.begin(), v.end());
        double s = 0;
        for (double x : v) s += x;
        return std::format("сред {:.2f} мс, p95 {:.2f} мс, макс {:.2f} мс", s / v.size(), v[v.size() * 95 / 100],
                           v.back());
    };
    double rsum = 0;
    for (auto r : rds) rsum += double(r);
    out(std::format("bench {} кадров {}x{}: подготовка кадра (чтения+раскладка) {}; вместе с рендером {}; "
                    "чтений памяти за кадр {:.0f}",
                    dms.size(), W, H, stat(dms), stat(tms), rsum / rds.size()));
    const auto slow = std::count_if(tms.begin(), tms.end(), [](double v) { return v > 8.0; });
    out(std::format("кадров дольше 8 мс: {} из {}", slow, tms.size()));
    out(std::format("в снимке: враги {} предметы {} контейнеры {} ловушки {} лифты {}", snap->enemies.size(),
                    snap->items.size(), snap->containers.size(), snap->traps.size(), snap->elevators.size()));
    if (!png.empty()) {   // кадр: снимок экрана игры и СРАЗУ чтение камеры + отрисовка поверх
        for (int k = 0; k < 2; ++k) {
            ImGui_ImplDX11_NewFrame();
            ImGui::NewFrame();
            std::vector<uint8_t> px;
            const bool shot = snap->has_rect && capture_screen(snap->rx, snap->ry, W, H, px);
            ui.draw(ImGui::GetForegroundDrawList(), *sc.snapshot(), &rd, float(W), float(H), now_s());
            ID3D11ShaderResourceView* srv = nullptr;
            if (shot) {
                D3D11_TEXTURE2D_DESC td{};
                td.Width = UINT(W), td.Height = UINT(H), td.MipLevels = 1, td.ArraySize = 1;
                td.Format = DXGI_FORMAT_R8G8B8A8_UNORM, td.SampleDesc.Count = 1, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA sd{px.data(), UINT(W * 4), 0};
                ID3D11Texture2D* tex = nullptr;
                if (SUCCEEDED(g.dev->CreateTexture2D(&td, &sd, &tex))) {
                    g.dev->CreateShaderResourceView(tex, nullptr, &srv);
                    tex->Release();
                }
            }
            if (srv) ImGui::GetBackgroundDrawList()->AddImage(ImTextureRef((ImTextureID)(intptr_t)srv), ImVec2(0, 0), ImVec2(float(W), float(H)));
            ImGui::Render();
            const float clear[4] = {0.03f, 0.035f, 0.05f, 1};
            g.begin(clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            if (srv) srv->Release();
        }
        out(g.save_png(png) ? "bench: кадр сохранён" : "bench: не удалось сохранить кадр");
    }
    imgui_shutdown();
    sc.stop();
    return 0;
}

// ================= только обводка (без окна оверлея; замена «python hazard_outline.py») =================
int run_outline_only() {
    AllocConsole();
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleTitleW(L"KLETKA — обводка (END — выход)");
    SharedSettings shared;
    Settings cfg;
    cfg.load(settings_path());
    cfg.set("outline", true);
    shared.publish(cfg);
    Scanner sc(shared, Scanner::Options{true, 0.5});
    sc.start();
    out("KLETKA: обводка штатным контуром игры — ловушки, предметы и контейнеры (что включено в меню F10).");
    out("END — выход, обводка снимется. Только своя PvE-сессия.");
    std::string last;
    while (!(GetAsyncKeyState(VK_END) & 0x8000)) {
        Sleep(100);
        const auto s = sc.snapshot();
        const std::string st = s->ready ? std::format("ловушек {} · предметов {} · контейнеров {} · обводка: {}",
                                                      s->traps.size(), s->items.size(), s->containers.size(), s->hl_status)
                                        : s->state;
        if (st != last) {
            out(st);
            last = st;
        }
    }
    out("снимаю обводку…");
    sc.stop();
    out("готово");
    Sleep(700);
    return 0;
}

// ================= разбор сцены: почему объект отмечен (только чтение) =================
// ===== тренер по-настоящему, но СНАРУЖИ: проверка записи без внедрения =====
// Снаружи промах уходит в WriteProcessMemory и просто не удаётся, игру это не роняет.
int run_god_live(int secs, bool god, bool nobreak, bool spread, bool ammo) {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe", true)) {
        out("игра не найдена (или нет прав на запись)");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    Trainer tr;
    const double t_end = now_s() + secs;
    int ticks = 0;
    while (now_s() < t_end) {
        std::vector<ue::UE::SlotRaw> table;
        if (!u.read_table(table)) break;
        uint64_t pc = 0, pawn = 0, ps = 0;
        for (const auto& sl : table) {
            if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
            const uint64_t c = u.obj_class(sl.obj);
            ue::ClassData* d = c ? u.cls(c) : nullptr;
            if (!d || !has(d->name, "PlayerController")) continue;
            if (!u.is_local_pc(sl.obj)) continue;   // контроллеры друзей у хоста — не наши
            pc = sl.obj;
            if (auto o = u.prop(c, "PlayerState")) ps = p.u64(sl.obj + *o);
            for (const char* k : {"AcknowledgedPawn", "Pawn"})
                if (auto o = u.prop(c, k))
                    if (const uint64_t v = p.u64(sl.obj + *o); vh(v)) {
                        pawn = v;
                        break;
                    }
            break;
        }
        const double t0 = now_s();
        tr.tick(u, table, pc, pawn, ps, TrainerOpt{god, nobreak, spread, ammo}, t0);
        const auto& i = tr.info();
        out(std::format("[{:2}] {} | HP {:.0f}/{:.0f} | вещей {} | тик {:.0f} мс", ++ticks, i.note,
                        i.hp_cur ? p.f32(i.hp_cur) : 0.f, i.hp_max ? p.f32(i.hp_max) : 0.f, i.items,
                        (now_s() - t0) * 1000));
        Sleep(500);
    }
    out("готово");
    return 0;
}

// ===== проверка тренера БЕЗ записи: что он нашёл бы =====
int run_god_test() {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) {
        out("таблица объектов не читается");
        return 1;
    }
    uint64_t pc = 0, pawn = 0, ps = 0;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !has(d->name, "PlayerController")) continue;
        if (!u.is_local_pc(sl.obj)) continue;   // контроллеры друзей у хоста — не наши
        pc = sl.obj;
        if (auto o = u.prop(c, "PlayerState")) ps = p.u64(sl.obj + *o);
        for (const char* k : {"AcknowledgedPawn", "Pawn"})
            if (auto o = u.prop(c, k))
                if (const uint64_t v = p.u64(sl.obj + *o); vh(v)) {
                    pawn = v;
                    break;
                }
        break;
    }
    // модификаторы отдачи и свой набор героя — как их находит сканер
    std::vector<uint64_t> recoil;
    uint64_t hero = 0;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS) || (p.u32(sl.obj + 8) & 0x10)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d) continue;
        if (d->name == "RecoilInputModifier") {
            auto so = u.prop(c, "Settings");
            out(std::format("отдача: модификатор @ {:#x} ({}), сила {:.2f}", sl.obj, u.obj_name(p.u64(sl.obj + 0x20)),
                            so ? p.f32(sl.obj + *so + 4) : -1.f));
            recoil.push_back(sl.obj);
        }
        if (d->name == "RoHeroAttributeSet") {
            const uint64_t ow = p.u64(sl.obj + 0x20);
            if (ow && (ow == ps || ow == pawn)) {
                hero = sl.obj;
                const auto& pm = u.props(c);
                auto fc = pm.find("FlashlightCharge"), fm = pm.find("MaxFlashlightCharge");
                if (fc != pm.end() && fm != pm.end())
                    out(std::format("свой набор героя @ {:#x}: фонарик {:.1f} / {:.1f}", sl.obj, p.f32(sl.obj + fc->second.off + 0xC),
                                    p.f32(sl.obj + fm->second.off + 0xC)));
            }
        }
    }
    if (!hero) out("свой набор героя не найден");
    Trainer tr;
    tr.set_dry(true);
    tr.set_targets(recoil, hero);
    TrainerOpt opt{true, true, false, false};
    opt.norecoil = opt.flashlight = true;
    tr.tick(u, table, pc, pawn, ps, opt, now_s());
    out(std::format("мой контроллер {:#x} / пешка {:#x} / PlayerState {:#x}", pc, pawn, ps));
    for (const auto& l : tr.report()) out(l);
    out(std::format("итог: {} | своих вещей с прочностью: {}", tr.info().note, tr.info().items));
    return 0;
}

// ===== разведка: --item — что игра знает о лежащих предметах (фрагменты определения) =====
int run_item() {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) {
        out("таблица объектов не читается");
        return 1;
    }
    std::unordered_set<uint64_t> seen;
    int shown = 0;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !d->chain_sub("WorldCollectable")) continue;
        if (u.obj_name(sl.obj).starts_with("Default__")) continue;
        auto dof = u.prop(c, "InItemDef");
        if (!dof) continue;
        const uint64_t dcls = p.u64(sl.obj + *dof);
        if (!vh(dcls) || !seen.insert(dcls).second) continue;
        uint64_t mesh = 0;
        auto info = u.world_item_info(sl.obj, &mesh);
        std::string frags;
        const uint64_t cdo = p.u64(dcls + ue::CDO_OFF);
        if (vh(cdo))
            if (auto fo = u.prop(u.obj_class(cdo), "Fragments")) {
                const uint64_t data = p.u64(cdo + *fo);
                const uint32_t num = std::min<uint32_t>(p.u32(cdo + *fo + 8), 24);
                for (uint32_t k = 0; vh(data) && k < num; ++k) {
                    const uint64_t f = p.u64(data + uint64_t(k) * 8);
                    if (vh(f)) frags += u.class_name(f) + " ";
                }
            }
        out(std::format("{} [{}] кат={} ₽{} апгрейд={} | {}", u.obj_name(dcls),
                        info ? cls::pretty_item_name(info->def_name) : std::string("?"),
                        info ? info->category : -1, info ? info->cost : -1,
                        info && info->upgrade ? "да" : "нет", frags));
        if (++shown >= 40) break;
    }
    return 0;
}

// ===== разведка: --mine — мой контроллер, пешка, PlayerState и их инвентари =====
int run_mine() {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) {
        out("таблица объектов не читается");
        return 1;
    }
    uint64_t pc = 0, pawn = 0, ps = 0;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !has(d->name, "PlayerController")) continue;
        if (!u.is_local_pc(sl.obj)) continue;   // контроллеры друзей у хоста — не наши
        pc = sl.obj;
        if (auto o = u.prop(c, "PlayerState")) ps = p.u64(sl.obj + *o);
        for (const char* k : {"AcknowledgedPawn", "Pawn"})
            if (auto o = u.prop(c, k))
                if (const uint64_t v = p.u64(sl.obj + *o); vh(v)) {
                    pawn = v;
                    break;
                }
        break;
    }
    out(std::format("мой контроллер {} / пешка {} / PlayerState {}", pc ? u.class_name(pc) : "—",
                    pawn ? u.class_name(pawn) : "—", ps ? u.class_name(ps) : "—"));
    auto is_item = [&](uint64_t o) {
        if (!vh(o)) return false;
        const uint64_t c = u.obj_class(o);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        return d && d->chain_sub("InventoryItemInstance");
    };
    // ищем в объекте массивы, в элементах которых лежат указатели на предметы
    auto hunt = [&](uint64_t obj, const std::string& what) {
        if (!vh(obj)) return;
        std::vector<uint8_t> body(0x600);
        if (!p.read(obj, body.data(), body.size())) return;
        for (size_t o = 0; o + 16 <= body.size(); o += 8) {
            uint64_t ptr;
            uint32_t num, max;
            memcpy(&ptr, body.data() + o, 8);
            memcpy(&num, body.data() + o + 8, 4);
            memcpy(&max, body.data() + o + 12, 4);
            if (!vh(ptr) || !num || num > 64 || max < num || max > 256) continue;
            for (uint32_t stride : {8u, 16u, 24u, 32u, 40u, 48u}) {
                std::vector<std::string> names;
                for (uint32_t k = 0; k < num; ++k)
                    for (uint32_t io = 0; io + 8 <= stride; io += 8) {
                        const uint64_t cand = p.u64(ptr + uint64_t(k) * stride + io);
                        if (!is_item(cand)) continue;
                        std::string nm = "?";
                        if (auto po2 = u.prop(u.obj_class(cand), "ItemDef")) {
                            const uint64_t dc = p.u64(cand + *po2);
                            if (vh(dc)) nm = cls::pretty_item_name(u.obj_name(dc));
                        }
                        names.push_back(std::format("[{} +{}] {}", k, io, nm));
                    }
                if (!names.empty()) {
                    std::string line;
                    for (const auto& n : names) line += n + "  ";
                    out(std::format("  {} +{:#x}: массив {} из {}, шаг {} -> {}", what, o, num, max, stride, line));
                    break;
                }
            }
        }
    };
    hunt(pc, "контроллер");
    hunt(pawn, "пешка");
    hunt(ps, "PlayerState");
    // все живые компоненты-инвентари и чьи они
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d) continue;
        const bool inv = d->chain_sub("InventoryExtendManagerComponent") || d->chain_sub("InventoryManagerComponent") ||
                         d->chain_sub("EquipmentManagerComponent") || d->chain_sub("QuickBarComponent");
        if (!inv) continue;
        const std::string on = u.obj_name(sl.obj);
        if (on.starts_with("Default__") || has(on, "GEN_VARIABLE")) continue;
        const uint64_t outer = p.u64(sl.obj + 0x20);
        const bool mine = outer == pawn || outer == ps || outer == pc;
        out(std::format("{} {} «{}» @ {:#x} — внешний {} {}", mine ? "[МОЙ]" : "[чужой?]", d->name, on, sl.obj,
                        vh(outer) ? u.class_name(outer) : "—", outer == pawn ? "(пешка)" : outer == ps ? "(PlayerState)" : outer == pc ? "(контроллер)" : ""));
        hunt(sl.obj, "   " + d->name);
    }
    // и компоненты этих актёров
    for (auto [obj, what] : {std::pair<uint64_t, const char*>{pawn, "пешка"}, {ps, "PlayerState"}, {pc, "контроллер"}}) {
        if (!vh(obj)) continue;
        const uint64_t c = u.obj_class(obj);
        u.props(c);
        if (ue::ClassData* d = u.cls(c))
            for (uint32_t off : d->obj_props) {
                const uint64_t comp = p.u64(obj + off);
                if (!vh(comp)) continue;
                const std::string cn = u.class_name(comp);
                if (!has(cn, "Inventory") && !has(cn, "Equipment") && !has(cn, "Slot") && !has(cn, "Quick")) continue;
                out(std::format("{} +{:#x} компонент {}", what, off, cn));
                hunt(comp, "   " + cn);
            }
    }
    return 0;
}

// ===== разведка: --dura — где лежит прочность вещей (счётчик тега) =====
int run_dura() {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    // индексы нужных имён-тегов в пуле движка
    std::unordered_map<uint32_t, std::string> want;
    for (uint32_t b = 0; b < 64; ++b) {
        uint32_t off = 0, miss = 0, in_block = 0;
        while (off + 4 < ue::BLOCKSZ) {
            const uint32_t idx = (b << 16) | (off / 2);
            const std::string& s = u.fname(idx);
            if (s.empty()) {
                if (++miss > 16) break;
                off += 2;
                continue;
            }
            miss = 0;
            ++in_block;
            if (has(lower(s), "durability")) want.emplace(idx, s);
            off += uint32_t((2 + s.size() + 1) & ~1u);
        }
        if (!in_block) break;
    }
    for (const auto& [i, n] : want) out(std::format("тег {} = имя #{}", n, i));
    if (want.empty()) {
        out("имён с Durability нет");
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) {
        out("таблица объектов не читается");
        return 1;
    }
    int shown = 0;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !d->chain_sub("InventoryItemInstance")) continue;
        if (u.obj_name(sl.obj).starts_with("Default__")) continue;
        std::string def;
        if (auto o = u.prop(c, "ItemDef")) {
            const uint64_t dc = p.u64(sl.obj + *o);
            if (vh(dc)) def = cls::pretty_item_name(u.obj_name(dc));
        }
        out(std::format("--- {} @ {:#x} ({}) ---", def.empty() ? d->name : def, sl.obj, d->name));
        // 1) прямо в объекте
        std::vector<uint8_t> body(0x400);
        p.read(sl.obj, body.data(), body.size());
        auto scan = [&](const std::vector<uint8_t>& buf, uint64_t base, const char* where) {
            for (size_t o = 0; o + 16 <= buf.size(); o += 4) {
                uint32_t v;
                memcpy(&v, buf.data() + o, 4);
                auto it = want.find(v);
                if (it == want.end()) continue;
                int32_t n4, n8, n12;
                memcpy(&n4, buf.data() + o + 4, 4);
                memcpy(&n8, buf.data() + o + 8, 4);
                memcpy(&n12, buf.data() + o + 12, 4);
                out(std::format("   {} +{:#x} ({:#x}): {} -> следом {} {} {}", where, o, base + o, it->second, n4,
                                n8, n12));
            }
        };
        scan(body, sl.obj, "в объекте");
        // 2) в массивах, на которые он ссылается
        for (size_t o = 0; o + 16 <= body.size(); o += 8) {
            uint64_t ptr;
            uint32_t num, max;
            memcpy(&ptr, body.data() + o, 8);
            memcpy(&num, body.data() + o + 8, 4);
            memcpy(&max, body.data() + o + 12, 4);
            if (!vh(ptr) || !num || num > 64 || max < num || max > 256) continue;
            std::vector<uint8_t> arr(size_t(max) * 32);
            if (!p.read(ptr, arr.data(), arr.size())) continue;
            scan(arr, ptr, std::format("массив из +{:#x} ({} из {})", o, num, max).c_str());
        }
        if (++shown >= 8) break;
    }
    return 0;
}

// ===== разведка: --inv — мои предметы и их счётчики (прочность и т.п.) =====
// --tags слово: у вещей, чьё определение содержит слово, и у экземпляров оружия из них — все
// массивы внутри объекта, где на месте имени лежат теги «A.B.C» (шаг 12/16/20/24), с адресами
// счётчиков. Так видно, сколько копий счётчика у вещи и какую из них игра меняет.
int run_tags(const std::wstring& word_w) {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) return 1;
    const std::string word = lower(to_utf8(word_w.data(), word_w.size()));
    auto dump = [&](uint64_t obj, uint32_t span) {
        std::vector<uint8_t> body(span);
        p.read(obj, body.data(), body.size());
        for (uint32_t off = 0; off + 16 <= span; off += 8) {
            uint64_t ptr;
            uint32_t num, mx;
            memcpy(&ptr, body.data() + off, 8);
            memcpy(&num, body.data() + off + 8, 4);
            memcpy(&mx, body.data() + off + 12, 4);
            if (!vh(ptr) || !num || num > 256 || mx < num || mx > 1024) continue;
            for (uint32_t st : {12u, 16u, 20u, 24u, 32u})
                for (uint32_t no = 0; no + 8 <= st; no += 4) {
                    std::string line;
                    int tags = 0;
                    for (uint32_t k = 0; k < num && k < 40; ++k) {
                        const uint64_t e = ptr + uint64_t(k) * st;
                        const std::string& n = u.fname(p.u32(e + no));
                        if (n.size() < 6 || !has(n, ".")) continue;
                        ++tags;
                        // счётчик — ближайшее целое после имени (FName 8 байт)
                        for (uint32_t co = no + 8; co + 4 <= st; co += 4)
                            line += std::format("\n        [{}] {} @+{} = {} ({:#x})", k, n, co, int32_t(p.u32(e + co)), e + co);
                    }
                    if (tags && tags * 2 >= int(std::min<uint32_t>(num, 40)))
                        out(std::format("    +{:#05x} массив {} из {}, шаг {}, имя @+{}: {}", off, num, mx, st, no, line));
                }
        }
    };
    int shown = 0;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS) || shown >= 12) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || u.obj_name(sl.obj).starts_with("Default__")) continue;
        const bool item = d->chain_sub("InventoryItemInstance"), equip = d->chain_sub("EquipmentInstance");
        if (!item && !equip) continue;
        std::string def = d->name;
        if (item)
            if (auto o = u.prop(c, "ItemDef")) {
                const uint64_t dc = p.u64(sl.obj + *o);
                if (vh(dc)) def = u.obj_name(dc);
            }
        if (!has(lower(def), word)) continue;
        ++shown;
        std::string inst;
        if (equip)
            if (auto io = u.prop(c, "Instigator")) inst = std::format(" Instigator={:#x}", p.u64(sl.obj + *io));
        out(std::format("--- {} @ {:#x} [{}]{} ---", def, sl.obj, d->name, inst));
        if (auto so = u.prop(c, "StatTags")) out(std::format("    StatTags @+{:#x}", *so));
        dump(sl.obj, 0x800);
    }
    if (!shown) out("ничего не нашлось");
    return 0;
}

// --costs: живые способности со стоимостями (AdditionalCosts): класс, цепочка, владелец, и у каждой
// стоимости — её класс, тег и величина. Так видно, чем каждое оружие списывает патроны.
int run_costs() {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) return 1;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !d->chain_has("GameplayAbility") || u.obj_name(sl.obj).starts_with("Default__")) continue;
        auto co = u.prop(c, "AdditionalCosts");
        if (!co) continue;
        const uint64_t data = p.u64(sl.obj + *co);
        const int32_t num = int32_t(p.u32(sl.obj + *co + 8));
        std::string ch;
        for (size_t k = 0; k < d->chain.size() && k < 4; ++k) ch += (k ? " > " : "") + d->chain[k];
        out(std::format("{} @ {:#x} < {} | стоимостей {}", ch, sl.obj, u.class_name(p.u64(sl.obj + 0x20)), num));
        for (int32_t k = 0; vh(data) && k < num && k < 8; ++k) {
            const uint64_t cost = p.u64(data + uint64_t(k) * 8);
            if (!vh(cost)) continue;
            const uint64_t cc = u.obj_class(cost);
            std::string line = std::format("    [{}] {} @ {:#x}", k, u.class_name(cost), cost);
            for (const auto& [nm, pr] : u.props(cc)) {
                const std::string ty = u.fname(pr.type);
                if (ty == "StructProperty" && (nm == "Tag" || nm == "FailureTag"))
                    line += std::format("  {}={}", nm, u.fname(p.u32(cost + pr.off)));
                else if (ty == "StructProperty")
                    line += std::format("  {}={:g}", nm, p.f32(cost + pr.off));   // FScalableFloat::Value
                else if (ty == "FloatProperty")
                    line += std::format("  {}={:g}", nm, p.f32(cost + pr.off));
                else if (ty == "IntProperty")
                    line += std::format("  {}={}", nm, int32_t(p.u32(cost + pr.off)));
                else if (ty == "ObjectProperty" || ty == "ClassProperty") {
                    const uint64_t v = p.u64(cost + pr.off);
                    line += std::format("  {}={}", nm, vh(v) ? u.obj_name(v) : std::string("—"));
                }
            }
            out(line);
        }
    }
    return 0;
}

// --aset слово: наборы способностей (LyraAbilitySet), чьё имя содержит слово: какие способности
// и эффекты они выдают, как способность создаётся (InstancingPolicy) и её стоимости в шаблоне класса.
// Разведка подбора без прицела: теги запуска (AbilityTriggers) у способностей сбора и что вещь на полу
// отдаёт для взаимодействия (поля Option / Interact / ItemDef …), плюс функции-статики взаимодействия.
int run_triggers() {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) return 1;
    int items = 0;
    std::unordered_set<uint64_t> seen_cls;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d) continue;
        const std::string on = u.obj_name(sl.obj);
        if (d->chain_has("GameplayAbility") && has(lower(d->name), "collect")) {
            std::string tr;
            if (auto o = u.prop(c, "AbilityTriggers")) {
                const uint64_t data = p.u64(sl.obj + *o);
                const uint32_t n = p.u32(sl.obj + *o + 8);
                for (uint32_t k = 0; vh(data) && k < n && k < 8; ++k)   // FAbilityTriggerData: TriggerTag (FName), TriggerSource
                    tr += std::format("[{} src={}] ", u.fname(p.u32(data + k * 12)), p.u8(data + k * 12 + 8));
            }
            out(std::format("способность {}  [{}] < {}  триггеры: {}", d->name, on, u.class_name(p.u64(sl.obj + 0x20)), tr));
            continue;
        }
        // вещи на полу: что отдают для взаимодействия (по одному экземпляру на класс)
        if (items < 6 && d->chain_has("Actor") && !on.starts_with("Default__") && !seen_cls.contains(c)) {
            const auto& pm = u.props(c);
            bool pickup = false;
            for (const auto& [nm, pr] : pm)
                if (nm == "ItemDefinition" || nm == "ItemDef" || nm == "StaticInventory" || nm == "PickupItem" || nm == "Pickup")
                    pickup = true;
            if (!pickup) continue;
            seen_cls.insert(c);
            ++items;
            std::string ch;
            for (size_t k = 0; k < d->chain.size() && k < 6; ++k) ch += (k ? " > " : "") + d->chain[k];
            out(std::format("вещь {}  [{}]  цепочка: {}", d->name, on, ch));
            for (const auto& [nm, pr] : pm)
                if (std::regex_search(nm, std::regex("Option|Interact|Ability|Item|Pickup|Inventory|Stack|Definition|Instance")))
                    out(std::format("    +{:#x} {} : {}", pr.off, nm, u.fname(pr.type)));
        }
    }
    for (const char* cn : {"InteractionStatics", "AbilitySystemBlueprintLibrary", "PickupableExtendStatics"}) {
        const uint64_t c = u.find_uclass(table, cn);
        out(std::format("класс {}: {}", cn, c ? "есть" : "нет"));
        if (!c) continue;
        for (const char* f : {"GetInteractableTargetsFromActor", "AppendInteractableTargetsFromHitResult", "GetActorFromInteractableTarget",
                              "SendGameplayEventToActor", "GetFirstPickupableFromActor", "AddPickupToInventory"})
            if (const uint64_t fn = u.find_ufunction(c, f)) {
                std::string ps;
                for (uint64_t node = p.u64(fn + 0x50), k = 0; vh(node) && k < 16; node = p.u64(node + 0x18), ++k)
                    ps += std::format("{}@{:#x} ", u.fname(p.u32(node + 0x20)), p.u32(node + 0x44));
                out(std::format("    {}::{}  размер {}  {}", cn, f, p.u32(fn + 0xB6) & 0xFFFF, ps));
            }
    }
    return 0;
}

// ===== разведка: --ghost — кто я сейчас (герой или призрак), какие способности выданы моему
// PlayerState и что их блокирует. Только чтение. Запускать живым и в форме призрака — и сравнить.
int run_ghost() {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) return 1;
    uint64_t pc = 0, pawn = 0, ps = 0;
    for (const auto& sl : table)
        if (sl.obj && !(sl.flags & ue::DEAD_FLAGS) && u.is_local_pc(sl.obj)) {
            pc = sl.obj;
            break;
        }
    if (!pc) {
        out("своего контроллера нет (меню или загрузка)");
        return 1;
    }
    const uint64_t pcc = u.obj_class(pc);
    if (auto o = u.prop(pcc, "PlayerState")) ps = p.u64(pc + *o);
    if (auto o = u.prop(pcc, "Pawn")) pawn = p.u64(pc + *o);
    auto chain = [&](uint64_t o) {
        std::string s;
        if (ue::ClassData* d = vh(o) ? u.cls(u.obj_class(o)) : nullptr)
            for (size_t k = 0; k < d->chain.size() && k < 6; ++k) s += (k ? " > " : "") + d->chain[k];
        return s.empty() ? std::string("—") : s;
    };
    std::string role, state;
    if (auto o = u.prop(pcc, "Role")) role = std::to_string(p.u8(pc + *o));
    if (auto o = u.prop(pcc, "StateName")) state = u.fname(p.u32(pc + *o));
    out(std::format("контроллер {:#x}: Role={} StateName={}", pc, role, state));
    out(std::format("пешка {:#x}: {}", pawn, chain(pawn)));
    if (auto o = u.prop(pcc, "SpectatorPawn")) out(std::format("SpectatorPawn: {}", chain(p.u64(pc + *o))));
    if (vh(ps)) {
        out(std::format("PlayerState {:#x}: {}", ps, chain(ps)));
        if (auto o = u.prop(u.obj_class(ps), "PawnData")) {
            const uint64_t pd = p.u64(ps + *o);
            out(std::format("  PawnData: {}", vh(pd) ? u.obj_name(pd) : "—"));
        }
    }
    if (vh(pawn)) {   // компоненты пешки: есть ли у призрака взаимодействие, инвентарь, расширение пешки
        const uint64_t c = u.obj_class(pawn);
        u.props(c);
        if (ue::ClassData* d = u.cls(c)) {
            std::string comps;
            for (uint32_t off : d->obj_props) {
                const uint64_t comp = p.u64(pawn + off);
                if (vh(comp) && has(u.class_name(comp), "Component")) comps += u.class_name(comp) + "  ";
            }
            out("  компоненты пешки: " + comps);
        }
        for (const char* k : {"PawnData", "PawnExtComponent", "PawnExtensionComponent"})
            if (auto o = u.prop(c, k)) {
                const uint64_t v = p.u64(pawn + *o);
                out(std::format("  {}: {}", k, vh(v) ? u.obj_name(v) + " (" + u.class_name(v) + ")" : "—"));
            }
    }
    // теги из FGameplayTagContainer (GameplayTags: TArray<FName>)
    auto tags = [&](uint64_t obj, uint32_t off) {
        std::string s;
        const uint64_t data = p.u64(obj + off);
        const uint32_t n = p.u32(obj + off + 8);
        for (uint32_t k = 0; vh(data) && k < n && k < 12; ++k) s += u.fname(p.u32(data + k * 8)) + " ";
        return s;
    };
    // экземпляры способностей на моём PlayerState / пешке / контроллере (InstancedPerActor создаются при выдаче)
    out("--- выданные способности (экземпляры) ---");
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t outer = p.u64(sl.obj + 0x20);
        if (!outer || (outer != ps && outer != pawn && outer != pc)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !d->chain_has("GameplayAbility")) continue;
        const auto act = u.bool_prop(sl.obj, "bIsActive");
        out(std::format("  {} {}{}", d->name, act && *act ? "[АКТИВНА]" : "", outer == pawn ? " (на пешке)" : outer == pc ? " (на контроллере)" : ""));
    }
    // ASC моего PlayerState: сколько спецификаций выдано (Items в ActivatableAbilities)
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS) || p.u64(sl.obj + 0x20) != ps) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !d->chain_has("AbilitySystemComponent")) continue;
        out(std::format("ASC {} @ {:#x}", d->name, sl.obj));
        auto aa = u.prop(c, "ActivatableAbilities");
        if (!aa) break;
        // ищем внутри контейнера TArray, в элементах которого есть указатель на CDO способности
        for (uint32_t o = 0; o < 0x200; o += 8) {
            const uint64_t data = p.u64(sl.obj + *aa + o);
            const uint32_t num = p.u32(sl.obj + *aa + o + 8), mx = p.u32(sl.obj + *aa + o + 12);
            if (!vh(data) || !num || num > 200 || mx < num || mx > 1024) continue;
            bool found = false;
            for (uint32_t ab = 0x8; ab <= 0x20 && !found; ab += 8)
                for (uint32_t stride = 0x80; stride <= 0x200 && !found; stride += 8) {
                    std::vector<std::string> names;
                    for (uint32_t k = 0; k < num; ++k) {
                        const uint64_t a = p.u64(data + uint64_t(k) * stride + ab);
                        ue::ClassData* ad = vh(a) ? u.cls(u.obj_class(a)) : nullptr;
                        if (!ad || !ad->chain_has("GameplayAbility")) break;
                        names.push_back(ad->name);
                    }
                    if (names.size() != num) continue;
                    found = true;
                    out(std::format("  выдано спецификаций: {} (шаг {:#x}, способность +{:#x})", num, stride, ab));
                    std::string line;
                    for (const auto& n : names) line += n + "  ";
                    out("  " + line);
                }
            if (found) break;
        }
        break;
    }
    // что нужно/что мешает ключевым способностям героя (по объекту-умолчанию)
    out("--- условия способностей героя ---");
    for (const char* cn : {"GA_Interact_Elevator_C", "GA_DropItemInstance_Elevator_C", "GA_DropBottle_C", "GA_QuickbarSlots_Elevator_C",
                           "GA_PutInSlot_C", "GA_PerformQuickMove_C", "GA_Respawn_Manual_C"}) {
        const uint64_t c = u.find_uclass(table, cn);
        const uint64_t cdo = c ? p.u64(c + ue::CDO_OFF) : 0;
        if (!vh(cdo)) {
            out(std::format("  {}: нет в памяти", cn));
            continue;
        }
        const uint64_t cc = u.obj_class(cdo);
        std::string line = std::format("  {}:", cn);
        if (auto o = u.prop(cc, "ActivationPolicy")) line += std::format(" политика={}", int(p.u8(cdo + *o)));
        if (auto o = u.prop(cc, "NetExecutionPolicy")) line += std::format(" сеть={}", int(p.u8(cdo + *o)));
        out(line);
        for (const char* t : {"ActivationRequiredTags", "ActivationBlockedTags", "SourceBlockedTags", "SourceRequiredTags", "ActivationOwnedTags"})
            if (auto o = u.prop(cc, t))
                if (const std::string s = tags(cdo, *o); !s.empty()) out(std::format("      {}: {}", t, s));
    }
    return 0;
}

int run_aset(const std::wstring& word_w) {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) return 1;
    const std::string word = lower(to_utf8(word_w.data(), word_w.size()));
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !d->chain_has("LyraAbilitySet") || !has(lower(u.obj_name(sl.obj)), word)) continue;
        out(std::format("=== {} @ {:#x}", u.obj_name(sl.obj), sl.obj));
        auto list = [&](const char* prop, uint32_t stride, const char* what) {
            auto o = u.prop(c, prop);
            if (!o) return;
            const uint64_t data = p.u64(sl.obj + *o);
            const int32_t num = int32_t(p.u32(sl.obj + *o + 8));
            for (int32_t k = 0; vh(data) && k < num && k < 32; ++k) {
                const uint64_t e = data + uint64_t(k) * stride;
                const uint64_t cl = p.u64(e);
                if (!vh(cl)) continue;
                std::string line = std::format("  {} {}", what, u.obj_name(cl));
                const uint64_t cdo = p.u64(cl + ue::CDO_OFF);
                if (vh(cdo)) {
                    const uint64_t cc = u.obj_class(cdo);
                    if (auto ip = u.prop(cc, "InstancingPolicy")) line += std::format("  InstancingPolicy={}", int(p.u8(cdo + *ip)));
                    if (auto co = u.prop(cc, "AdditionalCosts")) {
                        const uint64_t cd = p.u64(cdo + *co);
                        const int32_t cn = int32_t(p.u32(cdo + *co + 8));
                        for (int32_t q = 0; vh(cd) && q < cn && q < 4; ++q) {
                            const uint64_t cost = p.u64(cd + uint64_t(q) * 8);
                            if (!vh(cost)) continue;
                            const uint64_t ccl = u.obj_class(cost);
                            line += std::format("  стоимость {}", u.class_name(cost));
                            if (auto to = u.prop(ccl, "Tag")) line += " " + u.fname(p.u32(cost + *to));
                            if (auto qo = u.prop(ccl, "Quantity")) line += std::format(" ×{:g}", p.f32(cost + *qo));
                        }
                    }
                    std::string ch;
                    if (ue::ClassData* ad = u.cls(cc))
                        for (size_t q = 1; q < ad->chain.size() && q < 4; ++q) ch += " > " + ad->chain[q];
                    line += "  [" + ch + " ]";
                }
                out(line);
            }
        };
        list("GrantedGameplayAbilities", 0x18, "способность");
        list("GrantedGameplayEffects", 0x10, "эффект");
    }
    return 0;
}

// --pp: пост-процесс камер (CameraComponent и наследники) и компонентов/объёмов пост-процесса:
// вес, сколько флагов bOverride_ включено (свои настройки вида) и подмешанные материалы с весами.
int run_pp() {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) return 1;
    // модификаторы камеры: байт флагов +0x28 и маски видимых bDebug/bExclusive (bDisabled — следующий бит)
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !d->chain_has("CameraModifier") || (p.u32(sl.obj + 8) & 0x30)) continue;
        const BoolRecipe bd = u.bool_recipe(sl.obj, "bDebug"), bx = u.bool_recipe(sl.obj, "bExclusive");
        out(std::format("модификатор {} @ {:#x}: байт +0x28 = {:#04x}; bDebug {:#x}/{:#04x}, bExclusive {:#x}/{:#04x}", d->name,
                        sl.obj, p.u8(sl.obj + 0x28), bd.addr ? bd.addr - sl.obj : 0, bd.mask, bx.addr ? bx.addr - sl.obj : 0,
                        bx.mask));
    }
    int shown = 0;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS) || shown >= 60) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || u.obj_name(sl.obj).starts_with("Default__")) continue;
        if (p.u32(sl.obj + 8) & 0x30) continue;   // шаблон класса или его подобъект — не живое
        {   // и не подобъект шаблона: у шаблона класса владелец помечен так же
            const uint64_t ow = p.u64(sl.obj + 0x20);
            if (vh(ow) && (p.u32(ow + 8) & 0x30)) continue;
        }
        const bool cam = d->chain_has("CameraComponent"), comp = d->chain_has("PostProcessComponent"),
                   vol = d->chain_has("PostProcessVolume");
        if (!cam && !comp && !vol) continue;
        auto ps = u.prop(c, vol ? "Settings" : cam ? "PostProcessSettings" : "Settings");
        auto bw = u.prop(c, cam ? "PostProcessBlendWeight" : "BlendWeight");
        if (!ps) continue;
        ++shown;
        const uint64_t pps = sl.obj + *ps;
        uint8_t bits[0x30];
        p.read(pps, bits, sizeof bits);
        int ov = 0;
        for (uint8_t b : bits) ov += std::popcount(b);
        std::string line = std::format("{} @ {:#x} < {} | вес {:.2f} | bOverride≈{}", d->name, sl.obj,
                                       u.class_name(p.u64(sl.obj + 0x20)), bw ? p.f32(sl.obj + *bw) : -1.f, ov);
        const uint64_t data = p.u64(pps + 0x758);
        const int32_t num = int32_t(p.u32(pps + 0x758 + 8));
        for (int32_t k = 0; vh(data) && k < num && k < 16; ++k) {
            const float w = p.f32(data + uint64_t(k) * 16);
            const uint64_t o = p.u64(data + uint64_t(k) * 16 + 8);
            line += std::format("\n    смесь [{}] {} вес {:.2f}", k, vh(o) ? u.obj_name(o) : std::string("—"), w);
        }
        out(line);
    }
    return 0;
}

// --outl: лежащие предметы (WorldCollectable): класс, позиция, меш, который сканер берёт для обводки
// (свойство StaticMesh), и все меши актёра — включена ли на них подсветка (bRenderCustomDepth) и номер.
int run_outl() {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) return 1;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !d->chain_sub("WorldCollectable") || u.obj_name(sl.obj).starts_with("Default__")) continue;
        const auto loc = u.actor_location(sl.obj);
        uint64_t sm = 0;
        if (auto mo = u.prop(c, "StaticMesh")) sm = p.u64(sl.obj + *mo);
        std::string line = std::format("{} @ {:#x} [{:.0f},{:.0f},{:.0f}] скрыт={} | StaticMesh={}", d->name, sl.obj,
                                       loc ? loc->x : 0, loc ? loc->y : 0, loc ? loc->z : 0,
                                       u.bool_prop(sl.obj, "bHidden").value_or(false) ? "да" : "нет",
                                       vh(sm) ? std::format("{:#x}", sm) : std::string("нет"));
        for (uint64_t m : u.actor_mesh_components(sl.obj)) {
            const uint64_t mc = u.obj_class(m);
            auto so = u.prop(mc, "CustomDepthStencilValue");
            line += std::format("\n    {} {:#x}: подсветка={} номер={} видим={}", u.class_name(m), m,
                                u.bool_prop(m, "bRenderCustomDepth").value_or(false) ? "да" : "нет",
                                so ? int(p.u32(m + *so)) : -1, u.bool_prop(m, "bVisible").value_or(true) ? "да" : "нет");
        }
        out(line);
    }
    return 0;
}

int run_inv() {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) {
        out("таблица объектов не читается");
        return 1;
    }
    auto name_at = [&](uint64_t a) {   // похоже ли на FName с «тегом» в имени
        const std::string& s = u.fname(p.u32(a));
        return (!s.empty() && s.size() > 2) ? s : std::string();
    };
    auto dump_tags = [&](uint64_t cont, const char* what) {
        out(std::format("    {} @ {:#x}", what, cont));
        for (uint32_t off = 0; off < 0x58; off += 8) {
            const uint64_t v = p.u64(cont + off);
            const uint32_t lo = uint32_t(v), hi = uint32_t(v >> 32);
            std::string note;
            if (vh(v)) note = "ptr";
            if (auto n = name_at(cont + off); !n.empty()) note += " имя?=" + n;
            out(std::format("      +{:#04x} {:#018x}  u32: {} {}  {}", off, v, lo, hi, note));
            // TArray: указатель + разумные num/max следом
            if (vh(v)) {
                const uint32_t num = p.u32(cont + off + 8), max = p.u32(cont + off + 12);
                if (num && num <= 32 && max >= num && max <= 64) {
                    out(std::format("        похоже на массив: {} из {} — элементы:", num, max));
                    for (uint32_t st : {12u, 16u, 20u, 24u, 32u}) {
                        std::string line;
                        for (uint32_t k = 0; k < num; ++k) {
                            const uint64_t e = v + uint64_t(k) * st;
                            for (uint32_t io = 0; io + 4 <= st; io += 4)
                                if (auto n = name_at(e + io); !n.empty())
                                    line += std::format("[{} +{}] {} (след. int {}) ", k, io, n,
                                                        int32_t(p.u32(e + io + 8)));
                        }
                        if (!line.empty()) out(std::format("        шаг {}: {}", st, line));
                    }
                }
            }
        }
    };
    int shown = 0;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !d->chain_sub("InventoryItemInstance")) continue;
        if (u.obj_name(sl.obj).starts_with("Default__")) continue;
        std::string def;
        if (auto o = u.prop(c, "ItemDef")) {
            const uint64_t dc = p.u64(sl.obj + *o);
            if (vh(dc)) def = cls::pretty_item_name(u.obj_name(dc)) + " (" + u.obj_name(dc) + ")";
        }
        std::string chain_out;
        uint64_t o2 = p.u64(sl.obj + 0x20);
        for (int g = 0; vh(o2) && g < 5; ++g) {
            chain_out += std::format(" < {} «{}»", u.class_name(o2), u.obj_name(o2));
            o2 = p.u64(o2 + 0x20);
        }
        out(std::format("предмет #{} {} @ {:#x} — {} | внешние:{}", shown, d->name, sl.obj,
                        def.empty() ? "?" : def, chain_out));
        if (auto o = u.prop(c, "StatTags")) dump_tags(sl.obj + *o, "StatTags");
        if (++shown >= 6) break;
    }
    if (!shown) out("живых LyraInventoryItemInstance нет — зайди в забег с вещами в руках");
    return 0;
}

// ===== разведка: --names <слова> — пройтись по пулу имён движка (FName) =====
// Шагаем по блокам пула: каждая запись = 2 байта заголовка + строка, выровнено на 2.
int run_names(const std::wstring& terms_w) {
    std::vector<std::string> terms;
    for (const auto& one : split(to_utf8(terms_w.c_str(), terms_w.size()), ','))
        if (const std::string t = lower(strip(one)); !t.empty()) terms.push_back(t);
    if (terms.empty()) {
        out("нужно слово: --names durab,monument");
        return 1;
    }
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    int found = 0, total = 0;
    for (uint32_t b = 0; b < 64; ++b) {
        uint32_t off = 0, miss = 0, in_block = 0;
        while (off + 4 < ue::BLOCKSZ) {
            const std::string& s = u.fname((b << 16) | (off / 2));
            if (s.empty()) {
                if (++miss > 16) break;
                off += 2;
                continue;
            }
            miss = 0;
            ++in_block;
            ++total;
            const std::string l = lower(s);
            for (const auto& t : terms)
                if (has(l, t)) {
                    if (found++ < 400) out(std::format("  {}", s));
                    break;
                }
            off += uint32_t((2 + s.size() + 1) & ~1u);
        }
        if (!in_block) break;   // блок не выделен — дальше пусто
    }
    out(std::format("--- имён просмотрено {}, совпало {} ---", total, found));
    return 0;
}

// ===== разведка (только чтение): --find <слова> / --prop <слова> =====
// --find   объекты, у которых класс или имя содержит слово; печатаем их свойства
// --prop   классы живых объектов, у которых есть свойство с таким словом в имени
// Почему не работает обводка: те же шаги, что делает сканер в ensure_hl().
int run_pe() {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) return 1;
    uint64_t sample = 0;
    for (const auto& s : table) {
        if (!s.obj || (s.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(s.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (d && d->name == "StaticMeshComponent") {
            sample = s.obj;
            break;
        }
    }
    out(std::format("образец StaticMeshComponent: {:#x}", sample));
    if (!sample) return 1;
    const auto hits = u.find_process_event(sample);
    out(std::format("кандидатов в ProcessEvent: {} (сканеру нужен ровно 1)", hits.size()));
    for (const auto& [i, fn] : hits) out(std::format("   vtable[{}] -> {:#x}", i, fn));
    const uint64_t mc = u.find_uclass(table, "MeshComponent");
    const uint64_t fd = u.find_ufunction(mc, "SetRenderCustomDepth");
    const uint64_t fs = u.find_ufunction(mc, "SetCustomDepthStencilValue");
    out(std::format("MeshComponent {:#x} · SetRenderCustomDepth {:#x} (native {}) · SetCustomDepthStencilValue {:#x} (native {})",
                    mc, fd, fd ? ((p.u32(fd + 0xB0) & 0x400) ? "да" : "НЕТ") : "—", fs,
                    fs ? ((p.u32(fs + 0xB0) & 0x400) ? "да" : "НЕТ") : "—"));
    // какие номера стенсила вообще стоят на живых мешах — и наши, и игровые
    out("=== стенсилы на живых мешах с включённой обводкой ===");
    std::map<int, std::pair<int, std::string>> hist;   // стенсил -> (сколько, примеры классов)
    int total = 0;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !d->chain_has("Actor")) continue;
        for (uint64_t m : u.actor_mesh_components(sl.obj)) {
            if (!u.bool_prop(m, "bRenderCustomDepth").value_or(false)) continue;
            auto so = u.prop(u.obj_class(m), "CustomDepthStencilValue");
            const int sv = so ? int(int32_t(p.u32(m + *so))) : -1;
            auto& e = hist[sv];
            ++e.first;
            ++total;
            if (std::count(e.second.begin(), e.second.end(), ',') < 4 && e.second.find(d->name) == std::string::npos)
                e.second += (e.second.empty() ? "" : ", ") + d->name;
        }
    }
    for (const auto& [sv, e] : hist) out(std::format("  стенсил {:<3} x{:<4} {}", sv, e.first, e.second));
    out(std::format("итого мешей с обводкой: {}", total));
    // параметры пост-процесса обводки: какие номера стенсила он вообще раскрашивает
    out("=== параметры материала обводки ===");
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const std::string on = u.obj_name(sl.obj);
        if (!has(lower(on), "outline")) continue;
        const std::string cn = u.class_name(sl.obj);
        if (!has(cn, "MaterialInstance")) continue;
        auto so = u.prop(u.obj_class(sl.obj), "ScalarParameterValues");
        auto vo = u.prop(u.obj_class(sl.obj), "VectorParameterValues");
        if (!so) continue;
        const uint64_t data = p.u64(sl.obj + *so);
        const int n = int32_t(p.u32(sl.obj + *so + 8));
        out(std::format("  {} «{}»: скаляров {}, векторов {}", cn, on, n,
                        vo ? int32_t(p.u32(sl.obj + *vo + 8)) : -1));
        for (int k = 0; vh(data) && k < n && k < 40; ++k) {
            const uint64_t e = data + uint64_t(k) * 0x24;
            out(std::format("      {:<34} = {:.2f}", u.fname(p.u32(e)), p.f32(e + 0x10)));
        }
    }
    return 0;
}

// Функции класса со списком параметров — чтобы знать, что класть в буфер при вызове
// через ProcessEvent. Имя класса ищется подстрокой, регистр не важен.
// --callers Имя[,Имя]: какие функции Blueprint вызывают функции с этими именами. Байткод Blueprint
// (UStruct::Script @+0x60) держит прямые указатели на вызываемые UFunction — ищем их; рядом с вызовом
// показываем имена-теги (FName) из байткода, чтобы было видно, с каким тегом зовут.
int run_callers(const std::wstring& names_w, bool with_ctx) {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) return 1;
    std::vector<std::string> names;
    for (const auto& n : split(to_utf8(names_w.data(), names_w.size()), ',')) names.push_back(n);
    std::unordered_map<uint64_t, std::string> targets;   // UFunction -> «Класс::Имя»
    for (const auto& sl : table) {
        if (!sl.obj) continue;
        const std::string cn = u.class_name(sl.obj);
        // функции — по имени; классы (эффекты, способности) — тоже: байткод держит указатель и на класс
        if (cn != "Function" && cn != "BlueprintGeneratedClass" && cn != "Class") continue;
        const std::string nm = u.obj_name(sl.obj);
        if (std::find(names.begin(), names.end(), nm) != names.end())
            targets[sl.obj] = cn == "Function" ? u.obj_name(p.u64(sl.obj + 0x20)) + "::" + nm : "класс " + nm;
    }
    for (const auto& [f, n] : targets) out(std::format("цель {} @ {:#x}", n, f));
    if (targets.empty()) return 1;
    int funcs = 0, hits = 0;
    std::vector<uint8_t> code;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS) || u.class_name(sl.obj) != "Function") continue;
        const uint64_t data = p.u64(sl.obj + 0x60);
        const int32_t num = int32_t(p.u32(sl.obj + 0x68));
        if (!vh(data) || num <= 8 || num > (4 << 20)) continue;
        ++funcs;
        code.resize(size_t(num));
        if (!p.read(data, code.data(), code.size())) continue;
        for (size_t i = 0; i + 8 <= code.size(); ++i) {
            uint64_t v;
            memcpy(&v, code.data() + i, 8);
            auto t = targets.find(v);
            if (t == targets.end()) continue;
            ++hits;
            std::string tags;   // FName-теги в байткоде рядом (до и после вызова)
            for (size_t j = (i > 96 ? i - 96 : 0); j + 4 <= code.size() && j < i + 160; ++j) {
                uint32_t ni;
                memcpy(&ni, code.data() + j, 4);
                const std::string& s = u.fname(ni);
                if (s.size() > 8 && s.starts_with("Lyra.") && !has(tags, s)) tags += " " + s;
            }
            out(std::format("{}::{} (+{}) зовёт {}{}", u.obj_name(p.u64(sl.obj + 0x20)), u.obj_name(sl.obj), i, t->second,
                            tags.empty() ? "" : "  | теги рядом:" + tags));
            if (with_ctx) {   // что ещё упоминается рядом: функции (UObject) и переменные (FProperty)
                std::string ctx_names;
                std::unordered_set<uint64_t> seen;
                for (size_t j = (i > 600 ? i - 600 : 0); j + 8 <= code.size() && j < i + 400; ++j) {
                    uint64_t v;
                    memcpy(&v, code.data() + j, 8);
                    if (!vh(v) || (v & 7) || !seen.insert(v).second) continue;
                    std::string n;
                    const uint64_t oc = p.u64(v + 0x10);
                    if (vh(oc) && p.u64(oc + 0x10) && !u.class_name(v).empty() && u.class_name(v) != "None")
                        n = u.class_name(v) == "Function" ? u.obj_name(v) + "()" : u.obj_name(v);
                    else {
                        const std::string& fn = u.fname(p.u32(v + 0x20));   // FField::NamePrivate
                        if (fn.size() > 2 && fn.size() < 64 && fn.find(' ') == std::string::npos) n = "$" + fn;
                    }
                    if (!n.empty() && n != "None") ctx_names += (ctx_names.empty() ? "" : ", ") + n;
                }
                out("      рядом: " + ctx_names);
            }
        }
    }
    out(std::format("--- функций с байткодом: {}, вызовов найдено: {} ---", funcs, hits));
    return 0;
}

int run_funcs(const std::wstring& name_w) {
    const std::string want = lower(to_utf8(name_w.c_str(), name_w.size()));
    if (want.empty()) {
        out("нужно имя класса: --funcs B_ElevatorInventory_C");
        return 1;
    }
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) return 1;
    // параметры функции лежат в её же ChildProperties
    auto params = [&](uint64_t fn) {
        std::string s;
        for (uint64_t node = p.u64(fn + 0x50); vh(node);) {
            const uint64_t fc = p.u64(node + 0x8);
            const std::string nm = u.fname(p.u32(node + 0x20));
            const std::string ty = vh(fc) ? u.fname(p.u32(fc)) : "?";
            const uint32_t off = p.u32(node + 0x44);
            s += std::format("\n        +{:#x} {} : {}", off, nm, ty);
            node = p.u64(node + 0x18);
        }
        return s.empty() ? std::string("  (без параметров)") : s;
    };
    int shown = 0;
    std::unordered_set<uint64_t> seen;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const std::string cn = u.class_name(sl.obj);
        if (cn != "Class" && cn != "BlueprintGeneratedClass") continue;   // сам класс, не экземпляр
        if (!has(lower(u.obj_name(sl.obj)), want) || !seen.insert(sl.obj).second) continue;
        out(std::format("=== {} ===", u.obj_name(sl.obj)));
        for (uint64_t c = sl.obj; vh(c) && shown < 400;) {
            const std::string owner = u.fname(p.u32(c + 0x18));
            for (uint64_t f = p.u64(c + 0x48); vh(f) && shown < 400; f = p.u64(f + 0x28)) {
                if (u.class_name(f) != "Function") continue;
                const uint32_t fl = p.u32(f + 0xB0);
                ++shown;
                out(std::format("  {}::{}  @{:#x} флаги {:#x}{}{}{}", owner, u.obj_name(f), f, fl,
                                (fl & 0x400) ? " native" : "", (fl & 0x04000000) ? " BlueprintCallable" : "",
                                (fl & 0x20) ? " static" : "") +
                    params(f));
            }
            c = p.u64(c + 0x40);   // Super
        }
    }
    if (!shown) out("не найдено функций для: " + want);
    return 0;
}

// Поля структуры (UScriptStruct) по имени, со смещениями; вложенные структуры — на уровень глубже.
int run_struct(const std::wstring& name_w) {
    const std::string want = to_utf8(name_w.c_str(), name_w.size());
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) return 1;
    std::function<void(uint64_t, int, uint32_t)> dump = [&](uint64_t st, int depth, uint32_t base) {
        for (uint64_t x = st; vh(x) && depth < 3;) {
            uint64_t node = p.u64(x + 0x50);
            for (int seen = 0; vh(node) && seen < 512; ++seen) {
                const uint64_t fc = p.u64(node + 0x8);
                const std::string nm = u.fname(p.u32(node + 0x20));
                const uint32_t off = p.u32(node + 0x44);
                const std::string ty = vh(fc) ? u.fname(p.u32(fc)) : "?";
                std::string extra;
                uint64_t inner = 0;
                if (ty == "StructProperty")
                    for (uint32_t k : {0x70u, 0x78u, 0x80u}) {   // FStructProperty::Struct — смещение зависит от версии
                        const uint64_t c = p.u64(node + k);
                        if (vh(c) && u.class_name(c) == "ScriptStruct") {
                            inner = c;
                            extra = " <" + u.obj_name(c) + ">";
                            break;
                        }
                    }
                if (ty == "ArrayProperty" || ty == "ObjectProperty" || ty == "WeakObjectProperty" || ty == "SoftObjectProperty")
                    for (uint32_t k : {0x70u, 0x78u, 0x80u}) {
                        const uint64_t c = p.u64(node + k);
                        if (!vh(c)) continue;
                        if (ty == "ArrayProperty") {   // FArrayProperty::Inner — тоже FProperty
                            const uint64_t ifc = p.u64(c + 0x8);
                            const std::string ity = vh(ifc) ? u.fname(p.u32(ifc)) : "";
                            if (!ity.ends_with("Property")) continue;
                            extra = " of " + ity;
                            for (uint32_t k2 : {0x70u, 0x78u, 0x80u}) {
                                const uint64_t ic = p.u64(c + k2);
                                if (!vh(ic)) continue;
                                const std::string icn = u.class_name(ic);
                                if (icn == "ScriptStruct" || icn == "Class" || icn == "BlueprintGeneratedClass") {
                                    extra += " <" + u.obj_name(ic) + ">";
                                    if (icn == "ScriptStruct") inner = ic;
                                    break;
                                }
                            }
                            break;
                        }
                        const std::string cn2 = u.class_name(c);
                        if (cn2 == "Class" || cn2 == "BlueprintGeneratedClass") {
                            extra = " <" + u.obj_name(c) + ">";
                            break;
                        }
                    }
                out(std::format("{}+{:#x} {} : {}{}", std::string(depth * 4 + 4, ' '), base + off, nm, ty, extra));
                if (inner) dump(inner, depth + 1, base + off);
                node = p.u64(node + 0x18);
            }
            x = p.u64(x + 0x40);   // SuperStruct
        }
    };
    int found = 0;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        if (u.obj_name(sl.obj) != want) continue;
        const std::string cn = u.class_name(sl.obj);
        if (cn != "ScriptStruct" && cn != "Class" && cn != "BlueprintGeneratedClass" && cn != "Function") continue;
        out(std::format("{} «{}» размер {:#x}", cn, want, p.u32(sl.obj + 0x58)));
        dump(sl.obj, 0, 0);
        ++found;
    }
    if (!found) out("не найдено: " + want);
    return 0;
}

int run_find(const std::wstring& terms_w, bool prop_mode, bool class_mode = false) {
    std::vector<std::string> terms;
    for (const auto& one : split(to_utf8(terms_w.c_str(), terms_w.size()), ','))
        if (const std::string t = lower(strip(one)); !t.empty()) terms.push_back(t);
    if (terms.empty()) {
        out("нужно слово: --find monument,upgrade");
        return 1;
    }
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) {
        out("таблица объектов не читается");
        return 1;
    }
    static const std::unordered_set<std::string> engine = {
        "bAlwaysRelevant", "bIgnoresOriginShifting", "bCanBeInCluster", "bActorEnableCollision",
        "bAllowTickBeforeBeginPlay", "bExchangedRoles", "bCallPreReplicationForReplay", "bNetTemporary",
        "bNetLoadOnClient", "bOnlyRelevantToOwner", "bReplayRewindable", "bReplicateMovement",
        "bCallPreReplication", "bNetUseOwnerRelevancy", "bTearOff", "bBlockInput", "bForceNetAddressable",
        "bRelevantForNetworkReplays", "bRelevantForLevelBounds", "bAutoDestroyWhenFinished", "bCanBeDamaged",
        "bAllowReceiveTickEventOnDedicatedServer", "bCollideWhenPlacing", "bFindCameraComponentWhenViewTarget",
        "bGenerateOverlapEventsDuringLevelStreaming", "bEnableAutoLODGeneration", "bIsEditorOnlyActor",
        "bReplicates", "bReplicateUsingRegisteredSubObjectList", "bActorIsBeingDestroyed",
        "bAsyncPhysicsTickEnabled", "bOptimizeBPComponentData", "bHasFinishedSpawning", "bNetStartup",
        "bHidden", "bActorSeamlessTraveled", "bForceNetUpdate", "bNetCheckedInitialPhysicsState"};
    auto hit = [&](const std::string& s) {
        const std::string l = lower(s);
        for (const auto& t : terms)
            if (has(l, t)) return true;
        return false;
    };
    // значение свойства в читаемом виде (только простые типы)
    bool attr_set = false;   // объект — набор атрибутов GAS: его структуры — FGameplayAttributeData
    auto val = [&](uint64_t o, const std::string& nm, const ue::Prop& pr) -> std::string {
        const std::string ty = u.fname(pr.type);
        const uint64_t a = o + pr.off;
        if (ty == "BoolProperty") {
            auto v = u.bool_prop(o, nm);
            return v ? (*v ? "да" : "нет") : "?";
        }
        if (ty == "FloatProperty") return std::format("{:.2f}", p.f32(a));
        if (ty == "DoubleProperty") return std::format("{:.2f}", p.f64(a));
        if (ty == "IntProperty") return std::format("{}", int32_t(p.u32(a)));
        if (ty == "ByteProperty" || ty == "EnumProperty") return std::format("{}", int(p.u8(a)));
        if (ty == "NameProperty") return u.fname(p.u32(a));
        if (ty == "StrProperty") return u.read_fstring(a, 64);
        if (ty == "ObjectProperty" || ty == "ClassProperty" || ty == "WeakObjectProperty") {
            const uint64_t v = p.u64(a);
            if (!vh(v)) return "—";
            const std::string on = u.obj_name(v);
            return on.empty() ? u.class_name(v) : on;
        }
        if (ty == "ArrayProperty") {   // массив объектов — покажем, чьи это элементы (первые 16)
            const uint64_t data = p.u64(a);
            const int32_t num = int32_t(p.u32(a + 8));
            std::string s = std::format("[{}]", num);
            if (vh(data) && num > 0 && num < 4096) {
                std::string objs;
                for (int32_t k = 0; k < num && k < 16; ++k) {
                    const uint64_t e = p.u64(data + uint64_t(k) * 8);
                    const std::string cn = vh(e) && u.obj_class(e) ? u.class_name(e) : std::string();
                    if (cn.empty()) {
                        objs.clear();
                        break;
                    }
                    objs += std::format("{}{} {:#x}", objs.empty() ? "" : ", ", cn, e);
                }
                if (!objs.empty()) s += " {" + objs + "}";
            }
            return s;
        }
        if (ty == "StructProperty" && attr_set)   // BaseValue @+8, CurrentValue @+0xC
            return std::format("{:.2f} (база {:.2f})", p.f32(a + 0xC), p.f32(a + 8));
        if (ty == "StructProperty") return "{…}";
        return "";
    };
    // --class: шаблон класса показываем, только если живых экземпляров нет — в шаблоне исходные
    // значения, а не текущие (по нему не проверить, легла ли правка).
    bool live_found = false;
    if (class_mode)
        for (const auto& sl : table) {
            if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
            const uint64_t c = u.obj_class(sl.obj);
            ue::ClassData* d = c ? u.cls(c) : nullptr;
            if (d && hit(d->name) && !u.obj_name(sl.obj).starts_with("Default__")) {
                live_found = true;
                break;
            }
        }
    int shown = 0;
    std::unordered_map<std::string, int> per_class;
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d) continue;
        const std::string on = u.obj_name(sl.obj);
        if (on.starts_with("Default__") && !(class_mode && !live_found)) continue;
        std::vector<std::pair<std::string, ue::Prop>> matched;
        if (class_mode) {
            if (!hit(d->name)) continue;
            for (const auto& [nm, pr] : u.props(c)) matched.emplace_back(nm, pr);
        } else if (prop_mode) {
            for (const auto& [nm, pr] : u.props(c))
                if (hit(nm)) matched.emplace_back(nm, pr);
            if (matched.empty()) continue;
        } else {
            bool ok = hit(d->name) || hit(on);
            if (!ok)
                for (const auto& cn : d->chain)
                    if (hit(cn)) {
                        ok = true;
                        break;
                    }
            if (!ok) continue;
        }
        {   // подобъекты объектов-умолчаний неинтересны — нужны живые экземпляры
            const uint64_t ou = p.u64(sl.obj + 0x20);
            if (vh(ou) && u.obj_name(ou).starts_with("Default__")) continue;
        }
        if (per_class[d->name]++ >= (class_mode ? 1 : 2)) continue;   // по 2 примера на класс — хватает
        attr_set = d->chain_has("AttributeSet");
        if (shown++ >= 70) break;
        std::string chain;
        for (size_t i = 1; i < d->chain.size() && i < 5; ++i) chain += (chain.empty() ? "" : " > ") + d->chain[i];
        std::string pos;
        if (d->chain_has("Actor"))
            if (auto l = u.actor_location(sl.obj)) pos = std::format(" @ {:.0f},{:.0f},{:.0f}", l->x, l->y, l->z);
        const uint64_t outer = p.u64(sl.obj + 0x20);
        const std::string own = vh(outer) ? " < " + u.obj_name(outer) : "";
        out(std::format("{} «{}» [{}]{}{}", d->name, on, chain, pos, own));
        if (prop_mode) {
            if (class_mode)
                std::sort(matched.begin(), matched.end(), [](auto& a, auto& b) { return a.second.off < b.second.off; });
            else
                std::sort(matched.begin(), matched.end(), [](auto& a, auto& b) { return a.first < b.first; });
            for (const auto& [nm, pr] : matched)
                out(std::format("    +{:#x} {} : {} = {}", pr.off, nm, u.fname(pr.type), val(sl.obj, nm, pr)));
        } else {
            std::string line;
            std::vector<std::pair<std::string, ue::Prop>> all(u.props(c).begin(), u.props(c).end());
            std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.first < b.first; });
            for (const auto& [nm, pr] : all) {
                if (engine.contains(nm)) continue;
                const std::string ty = u.fname(pr.type);
                if (ty != "BoolProperty" && ty != "FloatProperty" && ty != "DoubleProperty" && ty != "IntProperty" &&
                    ty != "ByteProperty" && ty != "EnumProperty" && ty != "NameProperty" && ty != "StrProperty")
                    continue;
                const std::string v = val(sl.obj, nm, pr);
                if (v.empty()) continue;
                line += std::format("{}={} ", nm, v);
                if (line.size() > 700) break;
            }
            if (!line.empty()) out("    " + line);
        }
    }
    out(std::format("--- найдено объектов (показано): {} ---", shown));
    return 0;
}

int run_probe() {
    Process p;
    if (!p.attach(L"KLETKA-Win64-Shipping.exe")) {
        out("игра не найдена");
        return 1;
    }
    ue::UE u(p);
    try {
        u.resolve();
    } catch (const std::exception& e) {
        out(std::string("таблицы движка: ") + e.what());
        return 1;
    }
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) {
        out("таблица объектов не читается");
        return 1;
    }
    auto cname = [&](uint64_t o) { return o ? u.class_name(o) : std::string("—"); };
    // владелец и к чему прикреплён актёр — чтобы понять, лежит ли предмет ВНУТРИ контейнера
    auto attach_of = [&](uint64_t actor) {
        const uint64_t c = u.obj_class(actor);
        auto [rc, rel] = u.root_recipe(actor);
        std::string s;
        if (rc)
            if (auto ap = u.prop(u.obj_class(rc), "AttachParent")) {
                const uint64_t par = p.u64(rc + *ap);
                if (vh(par)) {
                    const uint64_t owner = p.u64(par + 0x20);   // Outer компонента = актёр
                    s = "прикреплён к " + cname(par) + " (" + cname(owner) + ")";
                }
            }
        if (auto oo = u.prop(c, "Owner")) {
            const uint64_t ow = p.u64(actor + *oo);
            if (vh(ow)) s += (s.empty() ? "" : "; ") + std::string("владелец ") + cname(ow);
        }
        return s.empty() ? std::string("свободно лежит") : s;
    };
    auto bools = [&](uint64_t o, std::initializer_list<const char*> names) {
        std::string s;
        for (const char* n : names)
            if (auto v = u.bool_prop(o, n)) s += std::format("{}={} ", n, *v ? "да" : "нет");
        return s;
    };

    struct Ent {
        uint64_t obj;
        std::string cls;
        V3 loc;
    };
    std::vector<Ent> items, conts, traps, chars;
    for (const auto& s : table) {
        if (!s.obj || (s.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(s.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !d->chain_has("Actor")) continue;
        const std::string& sn = u.fname(p.u32(s.obj + 0x18));
        if (sn.empty() || sn.starts_with("Default__")) continue;
        auto loc = u.actor_location(s.obj);
        if (!loc) continue;
        if (d->chain_sub("WorldCollectable"))
            items.push_back({s.obj, d->name, *loc});
        else if (cls::is_container(d->name, d->chain))
            conts.push_back({s.obj, d->name, *loc});
        else if (cls::is_trap_class(d->name, d->chain))
            traps.push_back({s.obj, d->name, *loc});
        else if (u.is_enemy_class(c))
            chars.push_back({s.obj, d->name, *loc});
    }
    out(std::format("=== предметы ({}) : рядом ли контейнер и к чему прикреплены ===", items.size()));
    int k = 0;
    for (const auto& it : items) {
        if (k++ >= 25) break;
        const Ent* near_c = nullptr;
        double best = 1e18;
        for (const auto& c : conts) {
            const double dd = dist3(it.loc, c.loc);
            if (dd < best) best = dd, near_c = &c;
        }
        uint64_t mesh = 0;
        auto info = u.world_item_info(it.obj, &mesh);
        out(std::format("  {} [{}] меш={} скрыт={} | ближайший контейнер: {} в {:.0f} см", it.cls,
                        info ? cls::pretty_item_name(info->def_name) : std::string("?"),
                        mesh ? "есть" : "НЕТ (обводки не будет)",
                        u.bool_prop(it.obj, "bHidden").value_or(false) ? "да" : "нет",
                        near_c ? near_c->cls : std::string("—"), best));
    }
    out(std::format("=== контейнеры ({}) ===", conts.size()));
    k = 0;
    for (const auto& c : conts) {
        if (k++ >= 30) break;
        const cls::ContStyle st = cls::container_style(c.cls);
        std::string extra = bools(c.obj, {"Opened", "Used", "Destroyed", "bHidden", "bOpened", "bLocked",
                                          "bIsLocked", "bCanBeOpened", "bInteractable", "bCanInteract"});
        if (auto lk = u.prop(u.obj_class(c.obj), "LeLockable")) {
            const uint64_t l = p.u64(c.obj + *lk);
            if (vh(l)) extra += "| замок " + cname(l) + ": " + bools(l, {"bLocked", "bCanBeUnlocked", "bIsLocked"});
        }
        out(std::format("  {} -> «{}» [{}] {}", c.cls, st.label, cls::container_group(c.cls), extra));
    }
    out(std::format("=== ловушки ({}) : все свои флаги и числа ===", traps.size()));
    {
        // служебные флаги самого движка не печатаем — интересны только свои
        static const std::unordered_set<std::string> engine = {
            "bAlwaysRelevant", "bIgnoresOriginShifting", "bCanBeInCluster", "bActorEnableCollision",
            "bAllowTickBeforeBeginPlay", "bExchangedRoles", "bCallPreReplicationForReplay", "bNetTemporary",
            "bNetLoadOnClient", "bOnlyRelevantToOwner", "bReplayRewindable", "bReplicateMovement",
            "bCallPreReplication", "bNetUseOwnerRelevancy", "bTearOff", "bBlockInput", "bForceNetAddressable",
            "bRelevantForNetworkReplays", "bRelevantForLevelBounds", "bAutoDestroyWhenFinished", "bCanBeDamaged",
            "bAllowReceiveTickEventOnDedicatedServer", "bCollideWhenPlacing", "bFindCameraComponentWhenViewTarget",
            "bGenerateOverlapEventsDuringLevelStreaming", "bEnableAutoLODGeneration", "bIsEditorOnlyActor",
            "bReplicates", "bReplicateUsingRegisteredSubObjectList", "bActorIsBeingDestroyed",
            "bAsyncPhysicsTickEnabled", "bOptimizeBPComponentData", "bHasFinishedSpawning"};
        k = 0;
        for (const auto& t : traps) {
            if (k++ >= 14) break;
            std::string fl;
            for (const auto& [nm, pr] : u.props(u.obj_class(t.obj))) {
                if (engine.contains(nm)) continue;
                const std::string ty = u.fname(pr.type);
                if (ty == "BoolProperty") {
                    if (auto v = u.bool_prop(t.obj, nm)) fl += std::format("{}={} ", nm, *v ? "да" : "нет");
                } else if (ty == "IntProperty" || ty == "ByteProperty" || ty == "EnumProperty") {
                    const uint32_t v = ty == "IntProperty" ? p.u32(t.obj + pr.off) : p.u8(t.obj + pr.off);
                    if (v < 64) fl += std::format("{}={} ", nm, v);
                }
            }
            out(std::format("  {} -> «{}»", t.cls, cls::trap_label(t.cls)));
            out("        " + fl);
        }
    }
    // ---- лифт: по какому классу его вообще искать ----
    // ---- чем игра подбирает предметы: ищем подходящие UFunction ----
    {
        auto list_funcs = [&](uint64_t cls, const std::string& what, std::initializer_list<const char*> keys) {
            if (!cls) {
                out("=== функции: " + what + " — класс не найден ===");
                return;
            }
            out("=== функции: " + what + " ===");
            uint64_t c = cls;
            int shown = 0;
            for (int g = 0; vh(c) && g < 12; ++g) {
                const std::string cn = u.fname(p.u32(c + 0x18));
                uint64_t f = p.u64(c + 0x48);   // UStruct::Children
                for (int s = 0; vh(f) && s < 3000; ++s) {
                    const std::string fn = u.obj_name(f);
                    const std::string lf = lower(fn);
                    bool hit = false;
                    for (const char* k : keys)
                        if (has(lf, k)) hit = true;
                    if (hit && shown++ < 40) {
                        const uint32_t fl = p.u32(f + 0xB0);
                        out(std::format("   {}::{}  флаги {:#x}{}{}", cn, fn, fl, (fl & 0x400) ? " native" : "",
                                        (fl & 0x04000000) ? " BlueprintCallable" : ""));
                    }
                    f = p.u64(f + 0x28);   // UField::Next
                }
                c = p.u64(c + 0x40);
            }
            if (!shown) out("   (ничего подходящего)");
        };
        const std::initializer_list<const char*> keys = {"pick",   "interact", "collect", "loot",
                                                         "grab",   "take",     "equip",   "additem",
                                                         "acquire", "use"};
        if (!items.empty()) list_funcs(u.obj_class(items[0].obj), "предмет " + items[0].cls, keys);
        // локальный игрок и его пешка
        uint64_t pc = 0, pawn = 0;
        for (const auto& s : table) {
            if (!s.obj || (s.flags & ue::DEAD_FLAGS)) continue;
            const uint64_t c = u.obj_class(s.obj);
            ue::ClassData* d = c ? u.cls(c) : nullptr;
            if (!d || !has(d->name, "PlayerController")) continue;
            if (u.is_local_pc(s.obj)) {   // контроллеры друзей у хоста — не наши
                pc = s.obj;
                for (const char* k : {"AcknowledgedPawn", "Pawn"})
                    if (auto o = u.prop(c, k))
                        if (const uint64_t v = p.u64(s.obj + *o); vh(v)) {
                            pawn = v;
                            break;
                        }
                break;
            }
        }
        if (pawn) {
            // все компоненты пешки: ищем систему способностей и взаимодействие
            out("=== компоненты моей пешки ===");
            u.props(u.obj_class(pawn));
            if (ue::ClassData* d = u.cls(u.obj_class(pawn)))
                for (uint32_t off : d->obj_props) {
                    const uint64_t comp = p.u64(pawn + off);
                    if (vh(comp)) {
                        const std::string cn = cname(comp);
                        if (has(cn, "Component") || has(cn, "Ability")) out("   +" + std::to_string(off) + " " + cn);
                    }
                }
            // штатный способ послать событие способности (как делает сама игра по кнопке)
            for (const char* lib : {"AbilitySystemBlueprintLibrary", "LyraAbilitySystemComponent",
                                    "AbilitySystemComponent", "RoAbilitySystemComponent"}) {
                const uint64_t c = u.find_uclass(table, lib);
                if (c)
                    list_funcs(c, std::string("класс ") + lib,
                               {"sendgameplayevent", "tryactivate", "activateabilit", "interact"});
                else
                    out(std::string("=== класс ") + lib + " не найден ===");
            }
            list_funcs(u.obj_class(pawn), "моя пешка " + cname(pawn), keys);
            // компоненты пешки: инвентарь, взаимодействие
            const uint64_t pcls = u.obj_class(pawn);
            u.props(pcls);
            if (ue::ClassData* d = u.cls(pcls))
                for (uint32_t off : d->obj_props) {
                    const uint64_t comp = p.u64(pawn + off);
                    if (!vh(comp)) continue;
                    const std::string cn = cname(comp);
                    if (has(lower(cn), "inventory") || has(lower(cn), "interact") || has(lower(cn), "pickup"))
                        list_funcs(u.obj_class(comp), "компонент " + cn, keys);
                }
        } else {
            out("=== моя пешка не найдена ===");
        }
    }
    out("=== всё, у чего в цепочке классов есть Elevator / Vehicle ====");
    {
        std::unordered_map<std::string, std::pair<int, std::string>> kinds;   // класс -> (сколько, цепочка)
        for (const auto& s : table) {
            if (!s.obj || (s.flags & ue::DEAD_FLAGS)) continue;
            const uint64_t c = u.obj_class(s.obj);
            ue::ClassData* d = c ? u.cls(c) : nullptr;
            if (!d || !d->chain_has("Actor")) continue;
            const std::string& sn = u.fname(p.u32(s.obj + 0x18));
            if (sn.empty() || sn.starts_with("Default__")) continue;
            if (!d->chain_sub("Elevator") && !d->chain_sub("Vehicle")) continue;
            auto& e = kinds[d->name];
            if (!e.first)
                for (size_t i = 0; i < d->chain.size() && i < 7; ++i) e.second += (i ? " > " : "") + d->chain[i];
            ++e.first;
        }
        for (const auto& [n, e] : kinds) out(std::format("  x{:<3} {}\n        {}", e.first, n, e.second));
    }
    // ---- рычаги щитка: состояние ----
    // ---- проверка: мировая позиция компонента (ComponentToWorld) против относительной ----
    out("=== относительная позиция против мировой (ComponentToWorld @0x1F0 + 0x20) ===");
    {
        int n = 0;
        for (const auto& c : conts) {
            if (n++ >= 12) break;
            auto [rc, rel] = u.root_recipe(c.obj);
            V3 r{}, w{};
            if (rc) {
                p.read(rc + rel, &r, 24);
                p.read(rc + 0x1F0 + 0x20, &w, 24);
            }
            uint64_t par = 0;
            if (rc)
                if (auto ap = u.prop(u.obj_class(rc), "AttachParent")) par = p.u64(rc + *ap);
            out(std::format("  {:<26} отн [{:7.0f} {:7.0f} {:6.0f}]  мир [{:7.0f} {:7.0f} {:6.0f}]  родитель={}",
                            c.cls, r.x, r.y, r.z, w.x, w.y, w.z, par ? "есть" : "нет"));
        }
    }
    out("=== рычаги и щитки ===");
    for (const auto& c : conts) {
        if (!has(lower(c.cls), "fusebox")) continue;
        std::string fl;
        for (const auto& [nm, pr] : u.props(u.obj_class(c.obj)))
            if (u.fname(pr.type) == "BoolProperty")
                if (auto v = u.bool_prop(c.obj, nm)) fl += std::format("{}={} ", nm, *v ? "да" : "нет");
        out(std::format("  {} поз [{:.0f} {:.0f} {:.0f}] {}", c.cls, c.loc.x, c.loc.y, c.loc.z, fl));
    }
    out("=== что рядом с морозилкой (ближе 10 м) ===");
    for (const auto& f : conts) {
        if (!has(lower(f.cls), "freezer")) continue;
        std::vector<std::pair<double, std::string>> nn;
        for (const auto& c : conts)
            if (&c != &f)
                if (const double dd = dist3(f.loc, c.loc); dd <= 1000) nn.emplace_back(dd, "контейнер " + c.cls);
        for (const auto& i : items)
            if (const double dd = dist3(f.loc, i.loc); dd <= 1000) nn.emplace_back(dd, "предмет " + i.cls);
        std::sort(nn.begin(), nn.end());
        out(std::format("  {} поз [{:.0f} {:.0f} {:.0f}]:", f.cls, f.loc.x, f.loc.y, f.loc.z));
        int n = 0;
        for (const auto& [dd, what] : nn) {
            if (n++ >= 14) break;
            out(std::format("      {:5.0f} см  {}", dd, what));
        }
    }
    out("=== что рядом с каждой ловушкой (ближе 8 м) ===");
    for (const auto& t : traps) {
        std::vector<std::pair<double, std::string>> near_list;
        for (const auto& c : conts)
            if (const double dd = dist3(t.loc, c.loc); dd <= 800) near_list.emplace_back(dd, "контейнер " + c.cls);
        for (const auto& i : items)
            if (const double dd = dist3(t.loc, i.loc); dd <= 800) near_list.emplace_back(dd, "предмет " + i.cls);
        std::sort(near_list.begin(), near_list.end());
        out(std::format("  {} [{}] поз [{:.0f} {:.0f} {:.0f}] — рядом {}", t.cls, cls::trap_label(t.cls), t.loc.x,
                        t.loc.y, t.loc.z, near_list.size()));
        int n = 0;
        for (const auto& [dd, what] : near_list) {
            if (n++ >= 12) break;
            out(std::format("        {:5.0f} см  {}", dd, what));
        }
    }
    out(std::format("=== персонажи ({}) : есть ли скелет ===", chars.size()));
    k = 0;
    for (const auto& ch : chars) {
        if (k++ >= 15) break;
        const uint64_t mesh = u.pawn_mesh(ch.obj);
        auto lay = mesh ? u.skel_layout(mesh) : nullptr;
        out(std::format("  {} меш={:#x} скелет={} костей={} человекоподобный={}", ch.cls, mesh,
                        lay ? "да" : "НЕТ", lay ? lay->bones.size() : 0,
                        lay && lay->humanoid ? "да" : "нет"));
    }
    return 0;
}

// ================= тест сканера (только чтение, без инъекции) =================
int run_scan_test(int seconds) {
    SharedSettings shared;
    Settings cfg;
    cfg.set("runlog", false);
    cfg.set("outline", false);
    shared.publish(cfg);
    Scanner sc(shared, Scanner::Options{false, 0.5});
    sc.start();
    const double t0 = now_s();
    std::shared_ptr<const Snapshot> s;
    while (now_s() - t0 < seconds) {
        Sleep(1000);
        s = sc.snapshot();
        const auto ti = sc.last_tick();
        out(std::format("[{:4.1f}s] {} | тик {:.1f} мс (таблица {:.1f} · объекты {:.1f} · обводка {:.1f} · снимок {:.1f}), "
                        "объектов {}, изменилось {}, классов {} | игроки {} враги {} "
                        "предметы {} контейнеры {} ловушки {} лифты {} | обводка: {}",
                        now_s() - t0, s->ready ? "ok" : s->state, ti.ms, ti.p1, ti.p2, ti.hl, ti.snap, ti.objects, ti.changed, ti.classes,
                        s->players.size(), s->enemies.size(), s->items.size(), s->containers.size(), s->traps.size(),
                        s->elevators.size(), s->hl_status));
    }
    if (s && s->ready) {
        const auto ti = sc.last_tick();
        out(std::format("таблицы движка найдены за {:.0f} мс ({})", ti.resolve_ms,
                        ti.resolve_fast ? "быстрый путь по модулю" : "запасной путь по всей памяти"));
        out(std::format("камера: {:#x}  этаж: {}  окно: {}x{}", s->cam_base, s->floor, s->rw, s->rh));
        int k = 0;
        for (const auto& e : s->enemies)
            if (k++ < 8) out(std::format("  враг: {} {} скелет={}", e.name, e.animal ? "(животное)" : "", e.lay ? "да" : "нет"));
        k = 0;
        for (const auto& i : s->items)
            if (k++ < 12)
                out(std::format("  предмет: {} [{}] {}₽ {} {}", i.label, i.cat, i.cost, i.rarity,
                                i.upgrade ? "АПГРЕЙД" : ""));
        k = 0;
        for (const auto& c : s->containers)
            if (k++ < 12) out(std::format("  контейнер: {} -> {}", c.name, c.style.label));
        for (const auto& t : s->traps) out(std::format("  ловушка: {}  [{}]", t.label, t.cname));
        {   // сейфы и шкафы: как далеко и что внутри (проверка правила «облутан = внутри пусто»)
            Process cp;
            ue::Cam cam;
            const bool have_cam = cp.attach(L"KLETKA-Win64-Shipping.exe") && ue::read_camera(cp, s->cam_base, cam);
            std::vector<const ContRec*> lk;
            for (const auto& c : s->containers)
                if (c.group == "c_safe" || c.group == "c_locker" || c.group == "c_fridge" || c.group == "c_shelf") lk.push_back(&c);
            auto d = [&](const ContRec* c) { return have_cam ? dist3(c->loc, cam.loc) : 0.0; };
            std::sort(lk.begin(), lk.end(), [&](auto* a, auto* b) { return d(a) < d(b); });
            int closed = 0;
            for (const auto& i : s->items) closed += i.in_closed;
            out(std::format("  шкафов и сейфов: {}, предметов внутри закрытых: {}", lk.size(), closed));
            ue::UE cu(cp);
            bool cu_ok = have_cam;
            try {
                if (cu_ok) cu.resolve();
            } catch (...) {
                cu_ok = false;
            }
            for (size_t k2 = 0; k2 < lk.size() && k2 < 40; ++k2) {
                std::string in;
                for (const auto& [label, n] : lk[k2]->inside) in += std::format("{}{}×{}", in.empty() ? "" : ", ", label, n);
                std::string st;   // состояние по памяти игры: дверца, замок, кто открыл, анимация
                if (cu_ok) {
                    const uint64_t o = lk[k2]->obj, c = cu.obj_class(o);
                    if (auto v = cu.bool_prop(o, "Opened")) st += std::format("Opened={} ", *v ? "да" : "нет");
                    if (auto f = cu.prop(c, "OpenedBy")) st += vh(cp.u64(o + *f)) ? "OpenedBy=есть " : "OpenedBy=нет ";
                    if (auto f = cu.prop(c, "TM_PlayToggle_Alpha_28787FE640D2F8E3C5017DAF0E0CEA16"))
                        st += std::format("дверца={:.2f} ", cp.f32(o + *f));
                    if (auto f = cu.prop(c, "LockableComponent")) {
                        const uint64_t lc = cp.u64(o + *f);
                        if (vh(lc))
                            if (auto v = cu.bool_prop(lc, "bLocked")) st += std::format("замок={} ", *v ? "заперт" : "открыт");
                    }
                    if (auto v = cu.bool_prop(o, "LockedByDefault")) st += std::format("запертПоУмолч={} ", *v ? "да" : "нет");
                    if (auto f = cu.prop(c, "Option"))
                        if (auto b = cu.prop(cu.obj_class(o), "Option")) st += std::format("интерактив={} ", cp.u8(o + *b + 0x70) ? "да" : "нет");
                }
                out(std::format("    {:5.0f} м  {:<26} {} | {}", d(lk[k2]) / 100, lk[k2]->name, in.empty() ? "— пусто" : in, st));
            }
        }
        {
            int up = 0, mon = 0;
            for (const auto& i : s->items) up += i.upgrade;
            for (const auto& c : s->containers) mon += c.style.icon == cls::Icon::Monument;
            out(std::format("  апгрейдов на этаже: {}, монументов: {} | тренер: {}", up, mon,
                            s->trainer.note.empty() ? "выкл" : s->trainer.note));
            for (const auto& e : s->elevators) out(std::format("  лифт: {}", e.car ? "машина игроков" : "клеть"));
            if (s->cage.ok)
                out(std::format("  клеть: топливо {:.1f}/{:.0f} · техсостояние {:.1f}/{:.0f} · груз {:.1f}/{:.0f}", s->cage.fuel,
                                s->cage.fuel_max, s->cage.tech, s->cage.tech_max, s->cage.weight, s->cage.weight_max));
            for (const auto& q : s->quests) out(std::format("  задание: {} {:.0f}/{:.0f}", q.title, q.cur, q.target));
            if (s->quests.empty()) out("  заданий этажа нет");
            out(std::string("  чья игра: ") + (s->host ? "своя (одиночка или хост) — тренер пишет" : "чужая сессия (клиент) — тренер выключен"));
            Process pp;
            if (s->pawn && pp.attach(L"KLETKA-Win64-Shipping.exe")) {   // чей персонаж считается своим: герой или призрак
                ue::UE pu(pp);
                try {
                    pu.resolve();
                    out(std::format("  мой персонаж: {} @ {:#x}", pu.class_name(s->pawn), s->pawn));
                } catch (...) {
                }
            }
        }
    }
    sc.stop();
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> a(argv, argv + argc);
    LocalFree(argv);
    auto arg_after = [&](const wchar_t* k) -> std::wstring {
        for (size_t i = 1; i + 1 < a.size(); ++i)
            if (a[i] == k) return a[i + 1];
        return L"";
    };
    auto has_arg = [&](const wchar_t* k) { return std::find(a.begin(), a.end(), k) != a.end(); };
    try {
        if (has_arg(L"--demo")) {
            const std::wstring m = arg_after(L"--menu");
            return run_demo(arg_after(L"--demo"), arg_after(L"--bg"), m.empty() ? -1 : _wtoi(m.c_str()), has_arg(L"--alert"),
                            arg_after(L"--search"), has_arg(L"--map"), has_arg(L"--boss"));
        }
        if (has_arg(L"--probe")) return run_probe();
        if (has_arg(L"--god-test")) return run_god_test();
        if (has_arg(L"--god-live")) {
            const std::wstring n = arg_after(L"--god-live");
            return run_god_live(n.empty() ? 15 : std::max(2, _wtoi(n.c_str())), !has_arg(L"--no-god"),
                                !has_arg(L"--no-break"), has_arg(L"--spread"), has_arg(L"--ammo"));
        }
        if (has_arg(L"--item")) return run_item();
        if (has_arg(L"--mine")) return run_mine();
        if (has_arg(L"--dura")) return run_dura();
        if (has_arg(L"--inv")) return run_inv();
        if (has_arg(L"--tags")) return run_tags(arg_after(L"--tags"));
        if (has_arg(L"--costs")) return run_costs();
        if (has_arg(L"--triggers")) return run_triggers();
        if (has_arg(L"--ghost")) return run_ghost();
        if (has_arg(L"--aset")) return run_aset(arg_after(L"--aset"));
        if (has_arg(L"--pp")) return run_pp();
        if (has_arg(L"--outl")) return run_outl();
        if (has_arg(L"--callers")) return run_callers(arg_after(L"--callers"), has_arg(L"--ctx"));
        if (has_arg(L"--names")) return run_names(arg_after(L"--names"));
        if (has_arg(L"--find")) return run_find(arg_after(L"--find"), false);
        if (has_arg(L"--prop")) return run_find(arg_after(L"--prop"), true);
        if (has_arg(L"--class")) return run_find(arg_after(L"--class"), true, true);
        if (has_arg(L"--struct")) return run_struct(arg_after(L"--struct"));
        if (has_arg(L"--funcs")) return run_funcs(arg_after(L"--funcs"));
        if (has_arg(L"--pe")) return run_pe();
        if (has_arg(L"--outline-only")) return run_outline_only();
        if (has_arg(L"--bench-demo")) {
            const std::wstring n = arg_after(L"--bench-demo");
            const std::wstring m = arg_after(L"--menu");
            return run_bench_demo(n.empty() || n[0] == L'-' ? 300 : std::max(20, _wtoi(n.c_str())),
                                  m.empty() ? -1 : _wtoi(m.c_str()), has_arg(L"--far"), has_arg(L"--map"), has_arg(L"--live"));
        }
        if (has_arg(L"--bench")) {
            const std::wstring n = arg_after(L"--bench");
            return run_bench(n.empty() ? 10 : std::max(2, _wtoi(n.c_str())), arg_after(L"--png"));
        }
        if (has_arg(L"--scan-test")) {
            const std::wstring n = arg_after(L"--scan-test");
            return run_scan_test(n.empty() ? 15 : std::max(3, _wtoi(n.c_str())));
        }
        if (has_arg(L"--selftest")) {
            const std::wstring n = arg_after(L"--selftest");
            return run_overlay(n.empty() ? 3 : std::max(1, _wtoi(n.c_str())));
        }
        return run_overlay(0);
    } catch (const std::exception& e) {
        out(std::string("ошибка: ") + e.what());
        return 1;
    }
}
