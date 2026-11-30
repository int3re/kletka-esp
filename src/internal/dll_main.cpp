// KLETKA ESP — внутренний режим: DLL внутри процесса игры.
// Всё работает через хуки: кадр рисуется в Present самой игры, обводка — через ProcessEvent,
// память читается прямыми указателями (без ReadProcessMemory).
// Только своя одиночка / свой хост. END — выгрузиться и всё снять.
#include "dx_hook.h"
#include "outline.h"
#include "render.h"
#include "scanner.h"
#include "trainer.h"
#include "ui.h"

#include <imgui.h>

#include <windowsx.h>

#include <atomic>
#include <mutex>
#include <optional>
#include <thread>

namespace {

HMODULE g_self = nullptr;
std::atomic<bool> g_quit{false};
std::atomic<bool> g_ready{false};
Settings g_cfg;
SharedSettings g_shared;
Process g_proc;
std::unique_ptr<Ui> g_ui;
std::unique_ptr<Scanner> g_scanner;
double g_dirty_t = 0;
// Файл настроек. g_cfg правит меню в потоке отрисовки — там же он превращается в текст; а писать
// и читать диск (с антивирусом это бывают миллисекунды) — дело главного потока DLL, не кадра игры.
std::mutex g_io_m;
std::string g_save_text;                     // что записать (пусто — нечего)
std::optional<nlohmann::json> g_loaded;      // файл поменяли снаружи — применить в кадре
std::atomic<bool> g_have_loaded{false};
float g_fps = 0;
double g_last_frame = 0;
// своё время в кадре игры (весь on_present): копится здесь, главный поток раз в 15 с пишет в журнал
std::mutex g_perf_m;
struct Perf {
    double sum = 0, max = 0;
    uint64_t n = 0;
    double layer[8] = {};   // по слоям Ui::prof (метки, радар, HUD…)
    double draw = 0, render = 0;   // Ui::draw целиком и вывод ImGui в свопчейн
} g_perf;

// ===================== ввод для меню =====================
// Пока меню открыто, сообщения ввода до игры не доходят: иначе мышь крутила бы камеру,
// а клавиши шли бы персонажу. Курсор ведём сами по «сырым» движениям мыши — так игра
// не может его утащить (она постоянно возвращает системный курсор в центр).
WNDPROC g_orig_proc = nullptr;
HWND g_hooked = nullptr;
std::atomic<int> g_mx{0}, g_my{0}, g_wheel{0}, g_press{0};
std::atomic<bool> g_mdown{false};
std::atomic<int> g_scr_w{1920}, g_scr_h{1080};
std::mutex g_chars_m;
std::wstring g_chars;   // набранные символы (WM_CHAR) для поиска в меню

void move_cursor(int dx, int dy) {
    g_mx.store(std::clamp(g_mx.load() + dx, 0, g_scr_w.load() - 2));
    g_my.store(std::clamp(g_my.load() + dy, 0, g_scr_h.load() - 2));
}

LRESULT CALLBACK hk_wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (g_ready.load(std::memory_order_acquire) && g_ui && g_ui->menu_open) {
        switch (m) {
        case WM_INPUT: {
            UINT size = 0;
            GetRawInputData(reinterpret_cast<HRAWINPUT>(l), RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
            BYTE buf[128];
            if (size && size <= sizeof buf &&
                GetRawInputData(reinterpret_cast<HRAWINPUT>(l), RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) == size) {
                const RAWINPUT* ri = reinterpret_cast<const RAWINPUT*>(buf);
                if (ri->header.dwType == RIM_TYPEMOUSE) {
                    const RAWMOUSE& mo = ri->data.mouse;
                    if (!(mo.usFlags & MOUSE_MOVE_ABSOLUTE)) move_cursor(mo.lLastX, mo.lLastY);
                    if (mo.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN) {
                        g_mdown = true;
                        ++g_press;
                    }
                    if (mo.usButtonFlags & RI_MOUSE_LEFT_BUTTON_UP) g_mdown = false;
                    if (mo.usButtonFlags & RI_MOUSE_WHEEL) g_wheel += short(mo.usButtonData);
                    return 0;
                }
                // отпускание клавиш пропускаем в игру: иначе зажатый W «залипнет» и персонаж побежит
                if (ri->header.dwType == RIM_TYPEKEYBOARD && (ri->data.keyboard.Flags & RI_KEY_BREAK))
                    break;
                if (ri->header.dwType == RIM_TYPEKEYBOARD) return 0;
            }
            return 0;
        }
        case WM_MOUSEMOVE:                     // запасной путь, если игра не берёт сырой ввод
            g_mx.store(std::clamp(int(GET_X_LPARAM(l)), 0, g_scr_w.load() - 2));
            g_my.store(std::clamp(int(GET_Y_LPARAM(l)), 0, g_scr_h.load() - 2));
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            g_mdown = true;
            ++g_press;
            return 0;
        case WM_LBUTTONUP: g_mdown = false; return 0;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
        case WM_XBUTTONDOWN:
        case WM_XBUTTONUP:
        case WM_NCMOUSEMOVE: return 0;
        case WM_MOUSEWHEEL: g_wheel += GET_WHEEL_DELTA_WPARAM(w); return 0;
        case WM_CHAR: {   // текст для строки поиска; игре не отдаём
            std::lock_guard lk(g_chars_m);
            if (g_chars.size() < 64) g_chars.push_back(wchar_t(w));
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: return 0;   // WM_KEYUP намеренно пропускаем — см. выше
        case WM_SETCURSOR:
            SetCursor(nullptr);   // свой курсор рисуем сами
            return TRUE;
        default: break;
        }
    }
    return CallWindowProcW(g_orig_proc, h, m, w, l);
}

void hook_input(HWND h) {
    if (g_hooked || !h) return;
    g_orig_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(hk_wndproc)));
    if (g_orig_proc) g_hooked = h;
}

void unhook_input() {
    if (g_hooked && g_orig_proc) SetWindowLongPtrW(g_hooked, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_orig_proc));
    g_hooked = nullptr;
    g_orig_proc = nullptr;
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

void log(const std::string& s) {
    append_utf8_file(exe_dir() + L"\\esp_internal_log.txt", local_time("[%H:%M:%S] ") + s);
}

// вызывается ИЗ ИГРЫ на её потоке отрисовки, каждый кадр
void on_present(IDXGISwapChain* sc) {
    if (!g_ready.load(std::memory_order_acquire) || g_quit) return;
    const double tp0 = now_s();
    float W = 0, H = 0;
    if (!rnd::begin_frame(sc, W, H)) return;
    const double now = now_s();
    if (g_last_frame > 0) {
        const double dt = now - g_last_frame;
        if (dt > 0) g_fps = g_fps * 0.9f + float(1.0 / dt) * 0.1f;
    }
    g_last_frame = now;
    g_scr_w = int(W);
    g_scr_h = int(H);
    hook_input(rnd::window());   // ставится один раз, как только окно известно
    auto snap = g_scanner->snapshot();
    const bool fg = GetForegroundWindow() == rnd::window();
    static bool was_open = false;
    if (g_ui->menu_open && !was_open) {   // открыли меню — курсор в центр
        g_mx = int(W / 2);
        g_my = int(H / 2);
        g_press = 0;
        g_wheel = 0;
    }
    was_open = g_ui->menu_open;
    g_ui->mouse.active = g_ui->menu_open && fg;
    g_ui->mouse.x = float(g_mx.load());
    g_ui->mouse.y = float(g_my.load());
    g_ui->mouse.down = g_mdown.load();
    g_ui->mouse.click = g_press.exchange(0) > 0;
    g_ui->mouse.wheel = float(g_wheel.exchange(0)) / 120.0f;
    {
        std::wstring chars;
        {
            std::lock_guard lk(g_chars_m);
            chars.swap(g_chars);
        }
        if (!chars.empty()) g_ui->type_text(chars);
    }
    const auto keys = g_ui->poll_keys(now, fg, *snap);
    if (keys.quit) g_quit = true;
    if (keys.dump) g_scanner->request_dump();
    if (keys.changed) {
        g_dirty_t = now;
        g_shared.publish(g_cfg);
    }
    g_ui->fps = g_fps;
    const double t0 = now_s();
    g_ui->draw(ImGui::GetForegroundDrawList(), *snap, &g_proc, W, H, now);
    const double draw_ms = (now_s() - t0) * 1000;
    g_ui->frame_ms = g_ui->frame_ms * 0.9f + float(draw_ms) * 0.1f;
    if (g_ui->cfg_dirty) {   // меню поменяли мышью — сохранить и отдать сканеру
        g_ui->cfg_dirty = false;
        g_dirty_t = now;
        g_shared.publish(g_cfg);
    }
    // Сохранение: текст — здесь (g_cfg меняет меню в этом потоке), а на диск его пишет главный поток.
    if (g_dirty_t && now - g_dirty_t > 0.4) {
        std::string text = g_cfg.text();
        std::lock_guard lk(g_io_m);
        g_save_text = std::move(text);
        g_dirty_t = 0;
    }
    if (g_have_loaded.load(std::memory_order_acquire)) {   // файл поменяли снаружи — главный поток уже прочитал
        std::optional<nlohmann::json> data;
        {
            std::lock_guard lk(g_io_m);
            data.swap(g_loaded);
            g_have_loaded = false;
        }
        if (data && !g_dirty_t) {   // своя несохранённая правка важнее: она и перезапишет файл
            g_cfg.merge(*data);
            g_shared.publish(g_cfg);
        }
    }
    god_top_up(g_proc, snap->trainer);
    move_top_up(g_proc, snap->trainer);
    vfx_top_up(g_proc, snap->trainer);
    fall_top_up(g_proc, snap->trainer);
    noclip_top_up(g_proc, snap->trainer, fg && !g_ui->menu_open && !g_ui->typing(), snap->cam_base);
    car_top_up(g_proc, snap->trainer, fg && !g_ui->menu_open && !g_ui->typing(), snap->cam_base, now);
    drunk_top_up(g_proc, snap->trainer, now);
    djump_top_up(g_proc, snap->trainer, now);
    if (const uint64_t item = std::exchange(g_ui->want_collect, 0); item && snap->ev_fn && snap->pawn) {
        // автоподбор без прицела: «взаимодействовать» с этой вещью — событие своей пешке, сбор запускает игра
        const Snapshot& s = *snap;
        std::vector<uint8_t> b(size_t(s.ev_size) + 32, 0);
        memcpy(b.data() + s.ev_actor, &s.pawn, 8);
        memcpy(b.data() + s.ev_tagoff, &s.ev_tag, 8);
        memcpy(b.data() + s.ev_payload + s.pl_tag, &s.ev_tag, 8);
        memcpy(b.data() + s.ev_payload + s.pl_inst, &s.pawn, 8);
        memcpy(b.data() + s.ev_payload + s.pl_target, &item, 8);
        pe_post_guard(s.ev_obj, s.ev_cls, s.ev_fn, b, item, g_proc.u64(item + 0x10));   // вещь ещё жива — проверка на игровом потоке
    }
    if (g_ui->want_look_tp) {
        g_ui->want_look_tp = false;
        if (!look_teleport(g_proc, snap->trainer, snap->cam_base)) {
            g_ui->toast_local = snap->host ? "Телепорт по взгляду ещё не готов" : "Телепорт — только в своей игре";
            g_ui->toast_local_t = now;
        }
    }
    press_key(now, fg && !g_ui->menu_open ? g_ui->want_vk : 0);
    if (g_ui->want_tp) {
        g_ui->want_tp = false;
        g_scanner->request_teleport(g_ui->tp_to);
    }
    if (g_ui->want_pick) {
        g_ui->want_pick = false;
        g_scanner->request_pick(g_ui->pick_obj);
    }
    const double tr = now_s();
    rnd::end_frame();
    const double t_end = now_s();
    const double ms = (t_end - tp0) * 1000;
    static double prev[8] = {};   // Ui::prof копится с запуска — берём прирост за кадр
    std::lock_guard lk(g_perf_m);
    g_perf.sum += ms;
    g_perf.max = std::max(g_perf.max, ms);
    ++g_perf.n;
    g_perf.draw += draw_ms;
    g_perf.render += (t_end - tr) * 1000;
    for (int k = 0; k < 8; ++k) {
        g_perf.layer[k] += g_ui->prof[k] - prev[k];
        prev[k] = g_ui->prof[k];
    }
}

void unload() {
    g_ready.store(false, std::memory_order_release);
    // ПЕРВЫМ делом вернуть оконную процедуру: иначе у окна игры останется указатель на нашу
    // функцию, и первое же сообщение после выгрузки DLL уйдёт в освобождённую память.
    unhook_input();
    if (g_scanner) g_scanner->stop();   // снимает обводку и убирает хук ProcessEvent
    dxh::remove();                      // после этого игра к нам больше не заходит
    move_release(g_proc);               // кадр больше не держит бег и прыжок — вернуть игре её значения
    rnd::shutdown();
    if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
    g_scanner.reset();
    g_ui.reset();
    {   // отрисовка уже не идёт: дописать то, что не успели
        std::string text;
        {
            std::lock_guard lk(g_io_m);
            text.swap(g_save_text);
        }
        if (g_dirty_t) text = g_cfg.text();
        if (!text.empty()) write_utf8_file(settings_path(), text);
    }
    Sleep(150);   // пусть все потоки игры выйдут из нашего кода до того, как DLL уберут из памяти
    log("выгрузка завершена");
}

DWORD WINAPI main_thread(LPVOID) {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(g_self, path, MAX_PATH);
    std::wstring dir(path);
    dir.resize(dir.find_last_of(L"\\/"));
    set_base_dir(dir);   // настройки, логи и дампы — рядом с DLL, а не в папке игры
    log("старт внутреннего режима");

    if (!g_proc.attach_internal()) {
        log("не удалось взять свой же процесс");
        return 0;
    }
    g_cfg.load(settings_path());
    g_shared.publish(g_cfg);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(1920, 1080);
    g_ui = std::make_unique<Ui>(g_cfg);
    std::string err;
    if (!g_ui->load_fonts(to_utf8(dir.c_str(), dir.size()) + "\\fonts", err)) {
        log("шрифты: " + err);
        ImGui::DestroyContext();
        return 0;
    }
    if (GetEnvironmentVariableW(L"KLETKA_ESP_MENU", nullptr, 0)) g_ui->menu_open = true;   // для проверки вида
    g_scanner = std::make_unique<Scanner>(g_shared, Scanner::Options{true, 0.5, true});
    g_scanner->start();
    if (!dxh::install(on_present, err)) {
        log("хук отрисовки: " + err);
        g_scanner->stop();
        ImGui::DestroyContext();
        return 0;
    }
    log(std::format("хук отрисовки поставлен (адресов Present: {})", dxh::present_hooks()));
    long long cfg_mtime = file_mtime(settings_path());   // время файла, которое мы видели последним
    double t_mtime = 0;
    g_ready.store(true, std::memory_order_release);

    double auto_unload = 0;   // KLETKA_ESP_AUTOUNLOAD=сек — для проверки выгрузки без клавиатуры
    wchar_t buf[16];
    if (GetEnvironmentVariableW(L"KLETKA_ESP_AUTOUNLOAD", buf, 16)) auto_unload = now_s() + std::max(1, _wtoi(buf));
    uint64_t seen_frames = 0;
    double t_check = now_s() + 5.0;
    const double t_start = now_s();
    double t_perf = now_s();
    while (!g_quit) {
        Sleep(100);
        const double now = now_s();
        // Диск — здесь, а не в кадре игры: on_present отдаёт готовый текст, мы его пишем; файл,
        // поменянный снаружи, читаем сами и отдаём кадру уже разобранным.
        std::string text;
        {
            std::lock_guard lk(g_io_m);
            text.swap(g_save_text);
        }
        if (!text.empty()) {
            write_utf8_file(settings_path(), text);
            cfg_mtime = file_mtime(settings_path());
        }
        if (now - t_mtime > 1.0) {
            t_mtime = now;
            const long long m = file_mtime(settings_path());
            if (m && m != cfg_mtime) {
                cfg_mtime = m;
                nlohmann::json data;
                if (Settings::read_json(settings_path(), data)) {
                    std::lock_guard lk(g_io_m);
                    g_loaded = std::move(data);
                    g_have_loaded = true;
                }
            }
        }
        if (auto_unload > 0 && now > auto_unload) g_quit = true;
        // журнал нагрузки: первые 5 минут — раз в 15 с, потом раз в 5 минут
        if (now - t_perf >= (now - t_start < 300 ? 15.0 : 300.0)) {
            Perf p;
            {
                std::lock_guard lk(g_perf_m);
                std::swap(p, g_perf);
            }
            const double span = now - t_perf;
            t_perf = now;
            const auto ti = g_scanner->last_tick();
            const HookStats hs = hook_stats(true);
            if (p.n) {
                const double n = double(p.n);
                log(std::format("нагрузка: {:.0f} кадр/с; наш кадр сред {:.2f} мс, макс {:.2f} мс; сканер тик {:.1f} мс "
                                "(объектов {}); обводка: заданий {}, самая долгая порция {:.2f} мс, в очереди {}",
                                n / span, p.sum / n, p.max, ti.ms, ti.objects, hs.jobs, hs.max_slice_ms, hs.pending));
                log(std::format("  из кадра: раскладка {:.2f} (подготовка {:.2f}, персонажи {:.2f}, подписи {:.2f}, "
                                "слияние+карточки {:.2f}, маршрут {:.2f}, стрелки {:.2f}, радар {:.2f}, HUD {:.2f}); "
                                "вывод ImGui {:.2f} мс",
                                p.draw / n, p.layer[0] / n, p.layer[1] / n, p.layer[2] / n, p.layer[3] / n,
                                p.layer[4] / n, p.layer[5] / n, p.layer[6] / n, p.layer[7] / n, p.render / n));
            }
        }
        if (t_check > 0 && now > t_check) {   // один раз сообщим, видим ли кадры игры
            t_check = 0;
            seen_frames = dxh::frames();
            log(seen_frames ? std::format("кадры идут: {}, рендер {}", seen_frames, rnd::api_name())
                            : "кадры не идут — Present игры не перехвачен");
            if (seen_frames && !rnd::error().empty()) log("рендер: " + rnd::error());
        }
    }
    unload();
    FreeLibraryAndExitThread(g_self, 0);
    return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = mod;
        DisableThreadLibraryCalls(mod);
        if (HANDLE t = CreateThread(nullptr, 0, main_thread, nullptr, 0, nullptr)) CloseHandle(t);
    }
    return TRUE;
}
