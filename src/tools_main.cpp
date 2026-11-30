// KLETKA Tools (C++) — замена hp_trainer.py и kletka_hp_auto.py. Только одиночка / свой хост.
//   kletka_tools.exe                окно: «HP (авто)» и «Поиск значения»
//   kletka_tools.exe --tab scan     сразу вкладка поиска значения
//   kletka_tools.exe --list-hp      печать наборов здоровья (только чтение)
//   kletka_tools.exe --self-test    проверка поиска/записи на СОБСТВЕННОЙ памяти (игра не нужна)
//   kletka_tools.exe --shot f.png [--tab scan]  скрытое окно с демо-данными -> PNG (проверка вида)
#include "gfx.h"
#include "hpauto.h"
#include "valscan.h"

#include <imgui.h>
#include <imgui_freetype.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include <d3d11.h>
#include <shellapi.h>

#include <functional>
#include <map>
#include <mutex>
#include <thread>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {

const wchar_t* const GAME = L"KLETKA-Win64-Shipping.exe";

// ---- цвета дизайна ----
ImVec4 C(uint32_t rgb, float a = 1.f) {
    return ImVec4(((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, a);
}
constexpr uint32_t TEXT = 0xe9eef2, TEXT2 = 0x9aa6b2, TEXT3 = 0x64707c, OBJ = 0x4cc9f0, FRIEND = 0x4ade80,
                   THREAT = 0xff5a5f, GOLD = 0xf7c548, BG = 0x0b0f14;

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
    append_utf8_file(exe_dir() + L"\\tools_log.txt", local_time("[%H:%M:%S] ") + s);
}

double parse_num(const char* s, bool& ok) {
    std::string t(s);
    for (auto& c : t)
        if (c == ',') c = '.';
    char* end = nullptr;
    const double v = strtod(t.c_str(), &end);
    ok = end && end != t.c_str() && *end == '\0';
    return v;
}

// ======================= состояние приложения =======================
struct App {
    Process proc;
    std::unique_ptr<ue::UE> u;
    uint64_t guobj = 0;
    std::atomic<bool> busy{false};   // подключение / список наборов
    std::thread worker;
    std::mutex m;
    std::string status = "Не подключено";
    uint32_t status_col = THREAT;
    std::atomic<bool> connected{false};
    // ---- HP ----
    HpScan pending;                  // результат воркера
    uint64_t pending_ver = 0, seen_ver = 0;
    std::vector<HpSet> sets;         // копия для интерфейса
    int own = -1;
    std::string own_name;
    double scan_ms = 0;
    std::vector<std::pair<float, float>> live;
    double live_t = 0, list_t = 0;
    int filter = 0;
    float set_hp = 9999, set_max = 9999;
    // ---- писатель (God Mode + заморозка), 20 раз в секунду ----
    std::thread writer;
    std::atomic<bool> quit{false};
    std::atomic<bool> god{false}, hold_max{true};
    std::atomic<float> god_hp{9999}, god_max{9999};
    HpSet god_set;                   // под мьютексом m
    std::map<uint64_t, double> frozen;   // под мьютексом m
    // ---- поиск значения ----
    ValueScanner vs{proc};
    std::atomic<bool> vs_busy{false};
    std::thread vs_worker;
    int vtype = 0, vmode = 0, vsel = -1;
    char vvalue[32] = "100", vnew[32] = "9999";
    bool freeze = false;
    std::string vs_msg = "Кандидатов: —";
    // ---- интерфейс ----
    ImFont *f_reg = nullptr, *f_semi = nullptr, *f_bold = nullptr, *f_mono = nullptr, *f_mono_semi = nullptr;
    int start_tab = 0;

    void set_status(const std::string& s, uint32_t c) {
        std::lock_guard lk(m);
        status = s;
        status_col = c;
    }

    void connect() {
        if (busy.exchange(true)) return;
        if (worker.joinable()) worker.join();
        set_status("Поиск игры и таблиц движка…", GOLD);
        worker = std::thread([this] {
            if (!proc.attach(GAME, true)) {
                set_status(Process::find_pid(GAME) ? "Нет доступа к процессу игры — запусти от имени администратора"
                                                   : "Игра не найдена (KLETKA-Win64-Shipping.exe)",
                           THREAT);
                busy = false;
                return;
            }
            try {
                auto nu = std::make_unique<ue::UE>(proc);
                nu->resolve();
                guobj = nu->guobj();
                u = std::move(nu);
                connected = true;
                set_status(std::format("Подключено: PID {}", proc.pid()), FRIEND);
            } catch (const std::exception& e) {
                set_status(std::string("Таблицы движка не найдены: ") + e.what(), THREAT);
                busy = false;
                return;
            }
            scan_now();
            busy = false;
        });
    }

    void scan_now() {   // в потоке воркера
        HpScan r = scan_health_sets(*u);
        std::lock_guard lk(m);
        pending = std::move(r);
        ++pending_ver;
        god_set = pending.own >= 0 ? pending.sets[pending.own] : HpSet{};
    }

    void refresh_list() {
        if (!connected || busy.exchange(true)) return;
        if (worker.joinable()) worker.join();
        worker = std::thread([this] {
            try {
                scan_now();
            } catch (...) {
            }
            busy = false;
        });
    }

    void writer_loop() {
        while (!quit) {
            if (connected) {
                HpSet s;
                std::map<uint64_t, double> fz;
                {
                    std::lock_guard lk(m);
                    s = god_set;
                    fz = frozen;
                }
                // God Mode — только свой персонаж и только пока это тот же живой объект
                if (god && s.obj && hp_set_valid(proc, guobj, s)) {
                    hp_write(proc, s.h, god_hp);
                    if (hold_max) hp_write(proc, s.m, god_max);
                }
                for (auto [a, v] : fz) vs.write(a, v);
            }
            Sleep(50);
        }
    }

    void vs_run(std::function<void()> f) {
        if (!connected || vs_busy.exchange(true)) return;
        if (vs_worker.joinable()) vs_worker.join();
        vs_worker = std::thread([this, f] {
            f();
            vs_busy = false;
        });
    }

    void shutdown() {
        quit = true;
        if (writer.joinable()) writer.join();
        if (worker.joinable()) worker.join();
        if (vs_worker.joinable()) vs_worker.join();
    }
};

// ======================= оформление =======================
void apply_style(float scale) {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 0;
    s.ChildRounding = 4;
    s.FrameRounding = 3;
    s.PopupRounding = 4;
    s.GrabRounding = 3;
    s.TabRounding = 3;
    s.WindowBorderSize = 0;
    s.ChildBorderSize = 1;
    s.FrameBorderSize = 1;
    s.WindowPadding = ImVec2(18, 16);
    s.FramePadding = ImVec2(9, 6);
    s.ItemSpacing = ImVec2(8, 8);
    s.CellPadding = ImVec2(8, 5);
    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = C(BG);
    c[ImGuiCol_ChildBg] = C(0xffffff, 0.025f);
    c[ImGuiCol_PopupBg] = C(0x0e131a, 0.98f);
    c[ImGuiCol_Border] = C(0xffffff, 0.10f);
    c[ImGuiCol_Text] = C(TEXT);
    c[ImGuiCol_TextDisabled] = C(TEXT3);
    c[ImGuiCol_FrameBg] = C(0xffffff, 0.05f);
    c[ImGuiCol_FrameBgHovered] = C(0xffffff, 0.08f);
    c[ImGuiCol_FrameBgActive] = C(OBJ, 0.18f);
    c[ImGuiCol_Button] = C(OBJ, 0.16f);
    c[ImGuiCol_ButtonHovered] = C(OBJ, 0.28f);
    c[ImGuiCol_ButtonActive] = C(OBJ, 0.40f);
    c[ImGuiCol_Header] = C(OBJ, 0.14f);
    c[ImGuiCol_HeaderHovered] = C(OBJ, 0.22f);
    c[ImGuiCol_HeaderActive] = C(OBJ, 0.32f);
    c[ImGuiCol_CheckMark] = C(OBJ);
    c[ImGuiCol_SliderGrab] = C(OBJ);
    c[ImGuiCol_Tab] = C(0xffffff, 0.04f);
    c[ImGuiCol_TabHovered] = C(OBJ, 0.24f);
    c[ImGuiCol_TabSelected] = C(OBJ, 0.18f);
    c[ImGuiCol_TabSelectedOverline] = C(OBJ);
    c[ImGuiCol_Separator] = C(0xffffff, 0.08f);
    c[ImGuiCol_TableHeaderBg] = C(0xffffff, 0.04f);
    c[ImGuiCol_TableBorderLight] = C(0xffffff, 0.06f);
    c[ImGuiCol_TableBorderStrong] = C(0xffffff, 0.10f);
    c[ImGuiCol_TableRowBgAlt] = C(0xffffff, 0.02f);
    c[ImGuiCol_PlotHistogram] = C(OBJ);
    c[ImGuiCol_ScrollbarBg] = C(0x000000, 0.0f);
    s.ScaleAllSizes(scale);
    s.FontScaleDpi = scale;
}

bool load_fonts(App& a) {
    ImGuiIO& io = ImGui::GetIO();
    const std::string dir = exe_dir_u8() + "\\fonts\\";
    const std::string sym = "C:\\Windows\\Fonts\\seguisym.ttf";
    const bool have_sym = GetFileAttributesA(sym.c_str()) != INVALID_FILE_ATTRIBUTES;
    ImFontConfig fc;
    fc.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
    auto add = [&](const char* f) -> ImFont* {
        ImFont* r = io.Fonts->AddFontFromFileTTF((dir + f).c_str(), 16.0f, &fc);
        if (r && have_sym) {
            ImFontConfig mcfg = fc;
            mcfg.MergeMode = true;
            io.Fonts->AddFontFromFileTTF(sym.c_str(), 16.0f, &mcfg);
        }
        return r;
    };
    a.f_reg = add("FiraSansCondensed-Regular.ttf");
    a.f_semi = add("FiraSansCondensed-SemiBold.ttf");
    a.f_bold = add("FiraSansCondensed-Bold.ttf");
    a.f_mono = add("JetBrainsMono-Regular.ttf");
    a.f_mono_semi = add("JetBrainsMono-SemiBold.ttf");
    return a.f_reg && a.f_semi && a.f_bold && a.f_mono && a.f_mono_semi;
}

void caption(App& a, const char* t) {   // мелкий заголовок раздела
    ImGui::PushFont(a.f_semi, 13.0f);
    ImGui::TextColored(C(TEXT3), "%s", t);
    ImGui::PopFont();
}

// сегментированная полоса HP (как таблички в оверлее)
void hp_bar(float frac, float w, float h, uint32_t col) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const int n = 20;
    const float gap = 3, sw = (w - gap * (n - 1)) / n;
    const int filled = int(std::ceil(std::clamp(frac, 0.f, 1.f) * n - 0.001f));
    for (int k = 0; k < n; ++k) {
        const float x = p.x + k * (sw + gap);
        dl->AddRectFilled(ImVec2(x, p.y), ImVec2(x + sw, p.y + h),
                          ImGui::GetColorU32(k < filled ? C(col) : C(0xffffff, 0.10f)));
    }
    ImGui::Dummy(ImVec2(w, h));
}

uint32_t hp_col(float f) {
    return f > 0.5f ? FRIEND : f > 0.25f ? GOLD : THREAT;
}

// ======================= вкладка «HP (авто)» =======================
void tab_hp(App& a) {
    const float sc = ImGui::GetStyle().FontScaleDpi;
    // ---- свой персонаж ----
    ImGui::BeginChild("own", ImVec2(0, 206 * sc), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    caption(a, "ТВОЙ ПЕРСОНАЖ");
    if (a.own < 0) {
        ImGui::Spacing();
        ImGui::TextColored(C(TEXT2), a.connected ? "Не найден: зайди на уровень и нажми «Обновить список»."
                                                 : "Нет подключения к игре.");
    } else {
        const HpSet& s = a.sets[a.own];
        const auto [hv, mv] = a.own < int(a.live.size()) ? a.live[a.own] : std::pair<float, float>{0, 0};
        ImGui::BeginGroup();
        ImGui::PushFont(a.f_bold, 22.0f);
        ImGui::TextUnformatted(upper(a.own_name.empty() ? std::string("игрок") : a.own_name).c_str());
        ImGui::PopFont();
        ImGui::PushFont(a.f_mono_semi, 30.0f);
        ImGui::TextColored(C(hp_col(mv > 0 ? hv / mv : 0)), "%.0f", hv);
        ImGui::SameLine();
        ImGui::PushFont(a.f_mono, 18.0f);
        ImGui::TextColored(C(TEXT2), "/ %.0f", mv);
        ImGui::PopFont();
        ImGui::PopFont();
        hp_bar(mv > 0 ? hv / mv : 0, 300 * sc, 6 * sc, hp_col(mv > 0 ? hv / mv : 0));
        ImGui::PushFont(a.f_mono, 12.0f);
        ImGui::TextColored(C(TEXT3), "%s @ 0x%llX", s.cls_name.c_str(), (unsigned long long)s.obj);
        ImGui::PopFont();
        ImGui::EndGroup();

        ImGui::SameLine(ImGui::GetWindowWidth() - 340 * sc);
        ImGui::BeginGroup();
        const float iw = 110 * sc;
        ImGui::SetNextItemWidth(iw);
        if (ImGui::InputFloat("##hp", &a.set_hp, 0, 0, "%.0f")) a.god_hp = a.set_hp;
        ImGui::SameLine();
        if (ImGui::Button("Задать HP", ImVec2(150 * sc, 0)) && hp_set_valid(a.proc, a.guobj, s))
            hp_write(a.proc, s.h, a.set_hp);
        ImGui::SetNextItemWidth(iw);
        if (ImGui::InputFloat("##max", &a.set_max, 0, 0, "%.0f")) a.god_max = a.set_max;
        ImGui::SameLine();
        if (ImGui::Button("Задать MaxHP", ImVec2(150 * sc, 0)) && hp_set_valid(a.proc, a.guobj, s))
            hp_write(a.proc, s.m, a.set_max);
        bool god = a.god, hold = a.hold_max;
        if (ImGui::Checkbox("God Mode — держать HP", &god)) {
            a.god_hp = a.set_hp;
            a.god_max = a.set_max;
            a.god = god;
        }
        if (ImGui::Checkbox("держать и MaxHP", &hold)) a.hold_max = hold;
        ImGui::EndGroup();
    }
    ImGui::EndChild();

    // ---- список наборов (только просмотр) ----
    ImGui::BeginDisabled(!a.connected || a.busy);
    if (ImGui::Button("Обновить список")) a.refresh_list();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(190 * sc);
    ImGui::Combo("##filter", &a.filter, "Игроки (люди)\0Похожие на игрока\0Все наборы\0\0");
    std::vector<int> rows;
    int humans = 0;
    for (int i = 0; i < int(a.sets.size()); ++i) {
        const HpSet& s = a.sets[i];
        humans += s.human;
        if (a.filter == 0 && !s.human && !s.own) continue;
        if (a.filter == 1 && s.looks < 1 && !s.own) continue;
        rows.push_back(i);
    }
    ImGui::SameLine();
    ImGui::TextColored(C(TEXT2), "показано: %d  (людей: %d)%s", int(rows.size()), humans, a.busy ? "  · ищу…" : "");
    if (a.scan_ms > 0) {
        ImGui::SameLine();
        ImGui::PushFont(a.f_mono, 12.0f);
        ImGui::TextColored(C(TEXT3), "  %.0f мс", a.scan_ms);
        ImGui::PopFont();
    }
    if (ImGui::BeginTable("sets", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
                                         ImGuiTableFlags_Resizable,
                          ImVec2(0, ImGui::GetContentRegionAvail().y - 30 * sc))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Имя игрока", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Владелец / класс", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("HP", ImGuiTableColumnFlags_WidthFixed, 70 * sc);
        ImGui::TableSetupColumn("MaxHP", ImGuiTableColumnFlags_WidthFixed, 70 * sc);
        ImGui::TableSetupColumn("кто", ImGuiTableColumnFlags_WidthFixed, 70 * sc);
        ImGui::TableHeadersRow();
        ImGuiListClipper clip;
        clip.Begin(int(rows.size()));
        while (clip.Step())
            for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r) {
                const HpSet& s = a.sets[rows[r]];
                const auto [hv, mv] = rows[r] < int(a.live.size()) ? a.live[rows[r]] : std::pair<float, float>{0, 0};
                ImGui::TableNextRow();
                if (s.own) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(C(FRIEND, 0.10f)));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(s.player_name.empty() ? "—" : s.player_name.c_str());
                ImGui::TableNextColumn();
                ImGui::TextColored(C(TEXT2), "%s", (s.owner_class.empty() ? s.owner_name : s.owner_class).c_str());
                ImGui::PushFont(a.f_mono, 0.0f);
                ImGui::TableNextColumn();
                ImGui::Text("%.0f", hv);
                ImGui::TableNextColumn();
                ImGui::TextColored(C(TEXT2), "%.0f", mv);
                ImGui::PopFont();
                ImGui::TableNextColumn();
                if (s.own)
                    ImGui::TextColored(C(FRIEND), "ты");
                else
                    ImGui::TextColored(C(TEXT3), "%s", s.human ? "игрок" : s.looks == 0 ? "NPC" : s.looks == 2 ? "игрок?" : "?");
            }
        ImGui::EndTable();
    }
    ImGui::TextColored(C(TEXT3), "Менять HP можно только своему персонажу. Список остальных — только для просмотра.");
}

// ======================= вкладка «Поиск значения» =======================
void tab_scan(App& a) {
    const float sc = ImGui::GetStyle().FontScaleDpi;
    const bool busy = a.vs_busy;
    const bool fp = a.vtype != 1;
    ImGui::BeginDisabled(!a.connected || busy);
    ImGui::SetNextItemWidth(120 * sc);
    ImGui::Combo("Тип", &a.vtype, "Float (4)\0Int (4)\0Double (8)\0\0");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120 * sc);
    ImGui::InputText("Значение", a.vvalue, sizeof a.vvalue);
    ImGui::SameLine();
    if (ImGui::Button("Первый поиск")) {
        bool ok;
        const double t = parse_num(a.vvalue, ok);
        if (ok) {
            a.vs.set_type(VType(a.vtype));
            a.vsel = -1;
            a.vs_run([&a, t, fp] {
                const size_t n = a.vs.first_scan(t, fp ? 0.5 : 0);
                a.vs_msg = std::format("Кандидатов: {}  ·  {:.0f} МБ за {:.0f} мс", n, a.vs.last_bytes / 1048576.0, a.vs.last_ms);
            });
        } else {
            a.vs_msg = "Неверное значение";
        }
    }
    ImGui::SetNextItemWidth(160 * sc);
    ImGui::Combo("След. поиск", &a.vmode, "точно = значение\0выросло\0упало\0изменилось\0не изменилось\0\0");
    ImGui::SameLine();
    ImGui::BeginDisabled(!a.vs.active());
    if (ImGui::Button("Искать")) {
        bool ok;
        const double t = parse_num(a.vvalue, ok);
        if (ok || a.vmode != 0) {
            const VMode md = VMode(a.vmode);
            a.vsel = -1;
            a.vs_run([&a, t, md, fp] {
                const size_t n = a.vs.next_scan(md, t, fp ? 0.5 : 0);
                a.vs_msg = std::format("Кандидатов: {}  ·  {:.0f} мс", n, a.vs.last_ms);
            });
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Сброс")) {
        a.vs.reset();
        a.vsel = -1;
        a.vs_msg = "Кандидатов: —";
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (busy) {
        ImGui::ProgressBar(a.vs.progress, ImVec2(-1, 6 * sc), "");
    } else {
        ImGui::PushFont(a.f_mono, 13.0f);
        ImGui::TextColored(C(TEXT2), "%s", a.vs_msg.c_str());
        ImGui::PopFont();
    }
    ImGui::TextColored(C(TEXT3), "Порядок: введи текущее HP → «Первый поиск» → получи урон → новое HP → «Искать»; повторяй, пока не останется 1–5 адресов.");

    const float bottom = 46 * sc;
    if (ImGui::BeginTable("cands", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY,
                          ImVec2(0, ImGui::GetContentRegionAvail().y - bottom))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Адрес", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("Значение", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 60 * sc);
        ImGui::TableHeadersRow();
        if (!busy && a.vs.active()) {
            const auto& ad = a.vs.addrs();
            const auto& vl = a.vs.vals();
            if (ad.size() > 500) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextColored(C(GOLD), "Слишком много (%zu) — сузь поиск («Искать»).", ad.size());
            } else {
                std::map<uint64_t, double> fz;
                {
                    std::lock_guard lk(a.m);
                    fz = a.frozen;
                }
                for (int i = 0; i < int(ad.size()); ++i) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::PushFont(a.f_mono, 0.0f);
                    char lbl[48];
                    snprintf(lbl, sizeof lbl, "0x%012llX##%d", (unsigned long long)ad[i], i);
                    if (ImGui::Selectable(lbl, a.vsel == i, ImGuiSelectableFlags_SpanAllColumns)) a.vsel = a.vsel == i ? -1 : i;
                    ImGui::TableNextColumn();
                    if (std::isfinite(vl[i]))
                        ImGui::Text("%.3f", vl[i]);
                    else
                        ImGui::TextColored(C(TEXT3), "—");
                    ImGui::PopFont();
                    ImGui::TableNextColumn();
                    if (fz.contains(ad[i])) ImGui::TextColored(C(OBJ), "❄");
                }
            }
        }
        ImGui::EndTable();
    }
    // ---- запись ----
    ImGui::BeginDisabled(!a.connected || busy || !a.vs.active() || a.vs.addrs().empty());
    ImGui::SetNextItemWidth(120 * sc);
    ImGui::InputText("Новое значение", a.vnew, sizeof a.vnew);
    auto targets = [&] {
        std::vector<uint64_t> t;
        const auto& ad = a.vs.addrs();
        if (a.vsel >= 0 && a.vsel < int(ad.size()))
            t.push_back(ad[a.vsel]);
        else
            for (size_t i = 0; i < ad.size() && i < 64; ++i) t.push_back(ad[i]);
        return t;
    };
    ImGui::SameLine();
    if (ImGui::Button("Записать")) {
        bool ok;
        const double v = parse_num(a.vnew, ok);
        if (ok) {
            for (uint64_t t : targets()) a.vs.write(t, v);
            a.vs.refresh();
        }
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("Заморозить", &a.freeze)) {
        bool ok;
        const double v = parse_num(a.vnew, ok);
        std::lock_guard lk(a.m);
        if (a.freeze && ok)
            for (uint64_t t : targets()) a.frozen[t] = v;
        else
            a.frozen.clear(), a.freeze = false;
    }
    ImGui::SameLine();
    if (ImGui::Button("Обновить значения")) a.vs.refresh();
    ImGui::SameLine();
    ImGui::TextColored(C(TEXT3), a.vsel >= 0 ? "→ выбранный адрес" : "→ первые 64 адреса");
    ImGui::EndDisabled();
}

// ======================= окно =======================
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
IDXGISwapChain* g_sc = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
UINT g_rw = 0, g_rh = 0;

void make_rtv() {
    ID3D11Texture2D* back = nullptr;
    g_sc->GetBuffer(0, IID_PPV_ARGS(&back));
    g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
    back->Release();
}

LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (ImGui_ImplWin32_WndProcHandler(h, msg, w, l)) return 1;
    switch (msg) {
    case WM_SIZE:
        if (w != SIZE_MINIMIZED) g_rw = LOWORD(l), g_rh = HIWORD(l);
        return 0;
    case WM_SYSCOMMAND:
        if ((w & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

int run_gui(int start_tab, const std::wstring& shot) {
    ImGui_ImplWin32_EnableDpiAwareness();
    const float scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY));
    WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, wndproc, 0, 0, GetModuleHandleW(nullptr), nullptr, LoadCursor(nullptr, IDC_ARROW),
                   nullptr, nullptr, L"KletkaTools", nullptr};
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"KLETKA — инструменты (HP)", WS_OVERLAPPEDWINDOW, 120, 80,
                              int(900 * scale), int(720 * scale), nullptr, nullptr, wc.hInstance, nullptr);
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    const D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fl, 2, D3D11_SDK_VERSION, &sd,
                                               &g_sc, &g_dev, nullptr, &g_ctx);
    if (FAILED(hr))
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, fl, 2, D3D11_SDK_VERSION, &sd, &g_sc,
                                           &g_dev, nullptr, &g_ctx);
    if (FAILED(hr)) {
        out(std::format("D3D11: 0x{:08x}", uint32_t(hr)));
        return 1;
    }
    make_rtv();
    if (shot.empty()) {
        ShowWindow(hwnd, SW_SHOWDEFAULT);
        UpdateWindow(hwnd);
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    App a;
    a.start_tab = start_tab;
    if (!load_fonts(a)) {
        out("нет шрифтов в папке fonts рядом с exe");
        return 1;
    }
    apply_style(scale);
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);

    a.writer = std::thread([&a] { a.writer_loop(); });
    if (shot.empty()) {
        a.connect();
    } else {   // демо-данные для снимка; к игре не подключаемся
        a.set_status("Подключено: PID 21364 (демо)", FRIEND);
        auto mk = [](const char* pn, const char* oc, const char* cn, bool human, bool own, int looks) {
            HpSet s;
            s.player_name = pn, s.owner_class = oc, s.cls_name = cn, s.human = human, s.own = own, s.looks = looks;
            s.obj = 0x1AD4F2C3A80;
            return s;
        };
        a.sets = {mk("Шурик", "B_PlayerState_C", "LyraHealthSet", true, true, 2),
                  mk("MAKSTROY", "B_PlayerState_C", "LyraHealthSet", true, false, 2),
                  mk("", "B_Bot_Warden_C", "LyraHealthSet", false, false, 0),
                  mk("", "B_Rat_C", "LyraHealthSet", false, false, 0),
                  mk("", "B_DstrContainer_Crate_C", "RoDestructibleHealthSet", false, false, 1)};
        a.live = {{62, 100}, {100, 100}, {340, 400}, {10, 10}, {50, 50}};
        a.own = 0;
        a.own_name = "Шурик";
        a.filter = 2;
        a.scan_ms = 312;
        a.vs_msg = "Кандидатов: 6  ·  9 мс";
    }
    bool done = false;
    int frame = 0;
    while (!done) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) done = true;
        }
        if (done) break;
        if (g_rw && g_rh) {
            if (g_rtv) g_rtv->Release(), g_rtv = nullptr;
            g_sc->ResizeBuffers(0, g_rw, g_rh, DXGI_FORMAT_UNKNOWN, 0);
            g_rw = g_rh = 0;
            make_rtv();
        }
        if (IsIconic(hwnd)) {
            Sleep(30);
            continue;
        }
        // окно не в фокусе и ничего не ищется — ~10 кадров/с (живые HP всё равно раз в 0.4 с)
        if (shot.empty() && GetForegroundWindow() != hwnd && !a.busy && !a.vs_busy)
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
        const double now = now_s();
        // результат воркера -> копия для интерфейса
        {
            std::lock_guard lk(a.m);
            if (a.pending_ver != a.seen_ver) {
                a.seen_ver = a.pending_ver;
                a.sets = a.pending.sets;
                a.own = a.pending.own;
                a.own_name = a.pending.own_name;
                a.scan_ms = a.pending.ms;
                a.live_t = 0;
                a.list_t = now;
            }
        }
        if (shot.empty() && a.connected && now - a.live_t > 0.4) {   // живые значения HP
            a.live_t = now;
            a.live.resize(a.sets.size());
            for (size_t i = 0; i < a.sets.size() && i < 400; ++i)
                a.live[i] = {a.proc.f32(a.sets[i].h), a.proc.f32(a.sets[i].m)};
            if (!a.proc.alive()) {   // игра закрылась
                a.connected = false;
                a.god = false;
                a.sets.clear();
                a.own = -1;
                a.vs.reset();
                {
                    std::lock_guard lk(a.m);
                    a.god_set = {};
                    a.frozen.clear();
                }
                a.freeze = false;
                a.set_status("Игра закрылась", THREAT);
            }
        }
        // свой набор пропал (новый этаж, смерть) — найти заново; и просто раз в 5 с
        if (a.connected && !a.busy &&
            (now - a.list_t > 5.0 || (a.own >= 0 && !hp_set_valid(a.proc, a.guobj, a.sets[a.own])))) {
            a.list_t = now;
            a.refresh_list();
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);
        ImGui::Begin("main", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoBringToFrontOnFocus);
        // шапка
        ImGui::PushFont(a.f_bold, 17.0f);
        ImGui::TextColored(C(OBJ), "●");
        ImGui::SameLine();
        ImGui::TextUnformatted("KLETKA · ИНСТРУМЕНТЫ");
        ImGui::PopFont();
        {
            std::string st;
            uint32_t sc;
            {
                std::lock_guard lk(a.m);
                st = a.status;
                sc = a.status_col;
            }
            const float bw = ImGui::CalcTextSize("Подключиться").x + ImGui::GetStyle().FramePadding.x * 2;
            ImGui::SameLine();
            ImGui::TextColored(C(sc), "   %s", st.c_str());
            ImGui::SameLine(ImGui::GetWindowWidth() - bw - ImGui::GetStyle().WindowPadding.x);
            ImGui::BeginDisabled(a.busy || a.connected);
            if (ImGui::Button("Подключиться")) a.connect();
            ImGui::EndDisabled();
        }
        ImGui::Spacing();
        if (ImGui::BeginTabBar("tabs")) {
            if (ImGui::BeginTabItem("HP (авто)", nullptr, frame == 0 && a.start_tab == 0 ? ImGuiTabItemFlags_SetSelected : 0)) {
                ImGui::Spacing();
                tab_hp(a);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Поиск значения", nullptr, frame == 0 && a.start_tab == 1 ? ImGuiTabItemFlags_SetSelected : 0)) {
                ImGui::Spacing();
                tab_scan(a);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::End();
        ImGui::Render();
        const float clear[4] = {0.043f, 0.059f, 0.078f, 1};
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_ctx->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (!shot.empty() && frame >= 4) {   // кадр из заднего буфера -> PNG
            ID3D11Texture2D* back = nullptr;
            g_sc->GetBuffer(0, IID_PPV_ARGS(&back));
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            out(save_texture_png(g_dev, g_ctx, back, shot) ? "снимок окна сохранён" : "снимок: ошибка");
            back->Release();
            break;
        }
        g_sc->Present(1, 0);
        ++frame;
    }
    a.god = false;
    a.shutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    if (g_rtv) g_rtv->Release();
    g_sc->Release();
    g_ctx->Release();
    g_dev->Release();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}

// ======================= проверки без окна =======================
int run_list_hp() {
    Process p;
    if (!p.attach(GAME)) {   // только чтение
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
    const HpScan r = scan_health_sets(u);
    out(std::format("наборов здоровья: {} за {:.0f} мс; свой: {}", r.sets.size(), r.ms,
                    r.own >= 0 ? std::format("«{}» {} @0x{:X}", r.own_name, r.sets[r.own].cls_name, r.sets[r.own].obj)
                               : std::string("не найден")));
    int k = 0;
    for (const auto& s : r.sets) {
        if (k++ >= 25) break;
        out(std::format("  {:>4}{:>6.0f}/{:<6.0f} {:<14} {} [{}]", s.own ? "ТЫ" : "", p.f32(s.h), p.f32(s.m),
                        s.player_name.empty() ? "—" : s.player_name, s.owner_class, s.cls_name));
    }
    return 0;
}

// поиск/сужение/запись на СОБСТВЕННОЙ памяти процесса — игра не нужна
int run_self_test() {
    std::vector<float> probe(64, 0.f);
    for (int i = 0; i < 64; i += 8) probe[i] = 4321.25f;
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    const std::wstring exe = std::wstring(path).substr(std::wstring(path).find_last_of(L"\\/") + 1);
    Process p;
    if (!p.attach_pid(GetCurrentProcessId(), exe.c_str(), true)) {
        out("self-test: не открыть свой процесс");
        return 1;
    }
    ValueScanner vs(p);
    vs.set_type(VType::F32);
    const size_t n1 = vs.first_scan(4321.25, 0.5);
    auto ours = [&] {
        int c = 0;
        for (uint64_t a : vs.addrs())
            for (int i = 0; i < 64; i += 8)
                if (a == uint64_t(&probe[i])) ++c;
        return c;
    };
    const int f1 = ours();
    for (int i = 0; i < 64; i += 8) probe[i] += 10;   // «получили урон наоборот»
    const size_t n2 = vs.next_scan(VMode::Increased, 0, 0.5);
    const int f2 = ours();
    const size_t n3 = vs.next_scan(VMode::Exact, 4331.25, 0.5);
    const int f3 = ours();
    bool wrote = true;
    for (uint64_t a : vs.addrs()) wrote &= vs.write(a, 777.0);
    int changed = 0;
    for (int i = 0; i < 64; i += 8) changed += probe[i] == 777.f;
    const bool ok = f1 == 8 && f2 == 8 && f3 == 8 && wrote && changed == 8;
    out(std::format("self-test поиск: первый {} кандидатов ({} наших), выросло {} ({}), точно {} ({}); "
                    "запись {} -> изменено {}/8; {:.0f} МБ за {:.0f} мс — {}",
                    n1, f1, n2, f2, n3, f3, wrote ? "ok" : "ошибка", changed, vs.last_bytes / 1048576.0, vs.last_ms,
                    ok ? "OK" : "FAIL"));
    return ok ? 0 : 2;
}

// поиск по большому собственному буферу (игра не нужна): скорость первого поиска и сужения
int run_bench_scan(int mb) {
    const size_t n = size_t(mb) << 18;   // float-ов в mb мегабайтах
    std::vector<float> buf(n);
    uint32_t r = 1;
    for (size_t i = 0; i < n; ++i) {
        r = r * 1664525u + 1013904223u;
        buf[i] = float(r >> 8) * (1000.f / 16777216.f);
    }
    for (size_t i = 0; i < n; i += n / 64) buf[i] = 4321.25f;
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    const std::wstring exe = std::wstring(path).substr(std::wstring(path).find_last_of(L"\\/") + 1);
    Process p;
    if (!p.attach_pid(GetCurrentProcessId(), exe.c_str(), true)) return 1;
    for (int t = 0; t < 3; ++t) {
        ValueScanner vs(p);
        for (VType ty : {VType::F32, VType::I32}) {
            vs.set_type(ty);
            const size_t found = vs.first_scan(ty == VType::F32 ? 4321.25 : 777, ty == VType::F32 ? 0.5 : 0);
            out(std::format("bench-scan {} {}: найдено {}, прочитано {:.0f} МБ за {:.0f} мс ({:.2f} ГБ/с)",
                            t, ty == VType::F32 ? "float" : "int", found, vs.last_bytes / 1048576.0, vs.last_ms,
                            vs.last_bytes / 1073741824.0 / (vs.last_ms / 1000.0)));
        }
    }
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args(argv, argv + argc);
    LocalFree(argv);
    auto has_arg = [&](const wchar_t* k) { return std::find(args.begin(), args.end(), k) != args.end(); };
    try {
        if (has_arg(L"--list-hp")) return run_list_hp();
        if (has_arg(L"--self-test")) return run_self_test();
        if (has_arg(L"--bench-scan")) return run_bench_scan(512);
        int tab = 0;
        std::wstring shot;
        for (size_t i = 1; i + 1 < args.size(); ++i) {
            if (args[i] == L"--tab" && args[i + 1] == L"scan") tab = 1;
            if (args[i] == L"--shot") shot = args[i + 1];
        }
        return run_gui(tab, shot);
    } catch (const std::exception& e) {
        out(std::string("ошибка: ") + e.what());
        return 1;
    }
}
