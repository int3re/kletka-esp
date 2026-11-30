// Меню (INS) в стиле макета: слева колонка разделов, сверху вкладки, в теле — карточки
// с тумблерами, ползунками и сегментами, справа живое превью. Мышь, клавиатура, бинды, поиск.
#include "ui.h"

#include "reads.h"
#include "ui_draw.h"
#include "ui_figure.h"

#include <imgui.h>

#include <fstream>
#include <map>
#include <regex>

using namespace cls;
using namespace uid;

// ============================== модель меню ==============================
struct Ui::MRow {
    enum T { Toggle, Select, Slider, Seg, Swatches, Field, Count, Stat, Bar, Kbd, Note, Div, Button, Bind } t = Toggle;
    std::string title, desc, value, meta;
    std::string bind;                   // действие для бинда: чип у тумблера, строка «Клавиши»
    uint32_t sw = 0;                    // квадратик цвета у тумблера / точка у счётчика / цвет значения
    bool on = false;                    // тумблер
    int n = 0, cur = 0;                 // варианты и текущий (сегменты, ползунок, акценты)
    std::vector<std::string> opts;      // подписи вариантов
    float frac = 0;                     // полоска
    std::function<void(int)> act;       // шаг: dir = -1 / +1
    std::function<void(int)> set;       // выбрать вариант по номеру
    std::vector<std::pair<std::string, std::function<void()>>> btns;   // кнопки строки
    bool focusable() const {
        return t == Toggle || t == Select || t == Slider || t == Seg || t == Swatches || t == Field || t == Button || t == Bind;
    }
};

struct Ui::MCard {
    std::string title, sub;
    std::vector<MRow> rows;
};

struct Ui::MCol {
    std::vector<MCard> cards;
    int preview = -1;       // 0 персонажи, 1 ловушки, 2 контейнеры, 3 лифт и машины, 4 этаж, 5 лут
    float preview_h = 0;    // высота превью (пиксели макета); 0 — вся колонка, иначе под ним карточки
};

namespace {

constexpr int NSEC = 8;
const char* const SEC_NAMES[NSEC] = {"Визуалы", "Персонаж", "Оружие", "Навигация", "Автоматизация", "Этаж", "Веселье", "Настройки"};
const std::vector<std::vector<const char*>> SEC_TABS = {
    {"Персонажи", "Ловушки", "Контейнеры", "Лут", "Транспорт"}, {}, {}, {}, {}, {"Сейчас", "История"}, {}, {"Общие", "Оформление"}};

bool g_bprev[256];   // состояние клавиш на момент начала захвата бинда

// цвет категории предмета (EInventoryItemCategory игры)
uint32_t cat_color(const std::string& c) {
    if (c == "оружие") return C_THREAT;
    if (c == "инструмент") return C_OBJ;
    if (c == "патроны") return C_GOLD;
    if (c == "одежда") return C_RARE;
    if (c == "апгрейд") return C_UPGRADE;
    if (c == "крафт" || c == "стройка") return C_ANIMAL;
    if (c == "ресурс") return C_STEEL;
    return T_TXT3;
}

std::string lower_ru(const std::string& s) {
    std::wstring w = to_wide(s);
    if (!w.empty()) CharLowerBuffW(w.data(), DWORD(w.size()));
    return to_utf8(w.data(), w.size());
}

// ---- журнал забегов (esp_runlog.txt) -> этажи по сеансам ----
struct HistFloor {
    std::string title, time, dur;
    int n = 0, v = 0;
    bool done = false;
};
struct HistSession {
    std::string date;
    std::vector<HistFloor> floors;
};
const std::vector<HistSession>& history() {
    static std::vector<HistSession> cache;
    static long long seen = -1;
    const std::wstring path = exe_dir() + L"\\esp_runlog.txt";
    const long long mt = file_mtime(path);
    if (mt == seen) return cache;
    seen = mt;
    cache.clear();
    std::ifstream f(path, std::ios::binary);
    if (!f) return cache;
    static const std::regex re_tot(R"((\d+) шт · (\d+)₽ · (\d+) мин (\d+) с)");
    static const std::regex re_price(R"((\d+)₽\s*$)");
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        static const std::string S = "=== Сеанс ", F = "--- ";
        if (line.starts_with(S)) {
            HistSession s;
            s.date = line.substr(S.size());
            if (s.date.ends_with(" ===")) s.date.resize(s.date.size() - 4);
            cache.push_back(s);
            continue;
        }
        if (cache.empty()) continue;
        auto& fl = cache.back().floors;
        if (line.starts_with(F)) {
            // «--- Этаж 5 (14:05) ---» или «--- Этаж (№2 за сеанс) (14:05) ---»
            HistFloor h;
            std::string body = line.substr(F.size());
            if (body.ends_with(" ---")) body.resize(body.size() - 4);
            const size_t p = body.rfind(" (");
            h.title = body.substr(0, p);
            if (p != std::string::npos && body.ends_with(")")) h.time = body.substr(p + 2, body.size() - p - 3);
            static const std::string REL = "Этаж (№", REL_END = " за сеанс)";
            if (h.title.starts_with(REL) && h.title.ends_with(REL_END))
                h.title = "Этаж №" + h.title.substr(REL.size(), h.title.size() - REL.size() - REL_END.size());
            fl.push_back(h);
            continue;
        }
        if (fl.empty()) continue;
        std::smatch m;
        if (line.find("итог:") != std::string::npos && std::regex_search(line, m, re_tot)) {
            fl.back().n = std::stoi(m[1].str());
            fl.back().v = std::stoi(m[2].str());
            fl.back().dur = std::format("{}:{:02}", std::stoi(m[3].str()), std::stoi(m[4].str()));
            fl.back().done = true;
        } else if (!fl.back().done && line.starts_with("  ")) {   // подобранный предмет текущего этажа
            ++fl.back().n;
            if (std::regex_search(line, m, re_price)) fl.back().v += std::stoi(m[1].str());
        }
    }
    std::erase_if(cache, [](const HistSession& s) { return s.floors.empty(); });
    return cache;
}

// ---- профили настроек: три слота рядом с программой ----
std::wstring prof_path(int k) { return exe_dir() + L"\\esp_profile_" + std::to_wstring(k) + L".json"; }
std::string prof_saved(int k) {   // пусто — слот свободен
    static std::map<int, std::pair<long long, std::string>> cache;
    const long long mt = file_mtime(prof_path(k));
    auto& c = cache[k];
    if (c.first == mt && mt) return c.second;
    c = {mt, {}};
    if (!mt) return c.second;
    std::ifstream f(prof_path(k), std::ios::binary);
    const std::string txt((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const auto j = nlohmann::json::parse(txt, nullptr, false);
    c.second = j.is_object() && j.contains("_saved") && j["_saved"].is_string() ? j["_saved"].get<std::string>()
                                                                               : std::string("сохранён");
    return c.second;
}

// значки колонки разделов (линии, как в макете)
// 0 глаз, 1 человек, 2 прицел, 3 компас, 4 искры, 5 список, 6 ползунки
void rail_icon(ImDrawList* dl, int k, float cx, float cy, float s, ImU32 u) {
    const float th = std::max(1.2f, s * 0.085f), q = s / 24.f;
    auto p = [&](float x, float y) { return P(cx + (x - 12) * q, cy + (y - 12) * q); };
    switch (k) {
    case 0:   // визуалы — глаз
        dl->AddEllipse(p(12, 12), ImVec2(10 * q, 6.5f * q), u, 0, 28, th);
        dl->AddCircle(p(12, 12), 3 * q, u, 16, th);
        break;
    case 1:   // персонаж — голова и плечи
        dl->AddCircle(p(12, 8), 3.6f * q, u, 20, th);
        dl->AddBezierCubic(p(5, 20), p(5, 14.5f), p(19, 14.5f), p(19, 20), u, th);
        break;
    case 2:   // оружие — прицел
        dl->AddCircle(p(12, 12), 7 * q, u, 28, th);
        dl->AddLine(p(12, 2), p(12, 7), u, th);
        dl->AddLine(p(12, 17), p(12, 22), u, th);
        dl->AddLine(p(2, 12), p(7, 12), u, th);
        dl->AddLine(p(17, 12), p(22, 12), u, th);
        dl->AddCircleFilled(p(12, 12), 1.2f * q, u, 10);
        break;
    case 3: {   // навигация — компас
        dl->AddCircle(p(12, 12), 9 * q, u, 28, th);
        ImVec2 n[4] = {p(15.5f, 8.5f), p(13.5f, 13.5f), p(8.5f, 15.5f), p(10.5f, 10.5f)};
        dl->AddPolyline(n, 4, u, ImDrawFlags_Closed, th);
        break;
    }
    case 4: {   // автоматизация — искры
        ImVec2 st[8] = {p(11, 4), p(12.8f, 10.2f), p(19, 12), p(12.8f, 13.8f), p(11, 20), p(9.2f, 13.8f), p(3, 12), p(9.2f, 10.2f)};
        dl->AddPolyline(st, 8, u, ImDrawFlags_Closed, th);
        dl->AddLine(p(19, 3), p(19, 7), u, th);
        dl->AddLine(p(17, 5), p(21, 5), u, th);
        break;
    }
    case 5:   // этаж — список с галками
        for (int r = 0; r < 3; ++r) {
            const float y = 6.f + r * 6;
            dl->AddLine(p(10, y), p(20, y), u, th);
            ImVec2 ck[3] = {p(4, y), p(5.2f, y + 1.2f), p(7.5f, y - 1)};
            dl->AddPolyline(ck, 3, u, 0, th);
        }
        break;
    case 6:   // веселье — смайлик
        dl->AddCircle(p(12, 12), 9 * q, u, 28, th);
        dl->AddCircleFilled(p(9, 10), 1.3f * q, u, 8);
        dl->AddCircleFilled(p(15, 10), 1.3f * q, u, 8);
        dl->AddBezierCubic(p(8, 14.5f), p(9.5f, 17.5f), p(14.5f, 17.5f), p(16, 14.5f), u, th);
        break;
    default:   // настройки — ползунки
        dl->AddLine(p(4, 7), p(13, 7), u, th);
        dl->AddLine(p(17, 7), p(20, 7), u, th);
        dl->AddLine(p(4, 17), p(7, 17), u, th);
        dl->AddLine(p(11, 17), p(20, 17), u, th);
        dl->AddLine(p(15, 5), p(15, 9), u, th);
        dl->AddLine(p(9, 15), p(9, 19), u, th);
        break;
    }
}

// значок: прутья клетки
void cage_mark(ImDrawList* dl, float x, float y, float s, uint32_t bg, float rr) {
    dl->AddRectFilled(P(R(x), R(y)), P(R(x + s), R(y + s)), col(bg), rr);
    const ImU32 u = col(T_WIN);
    const float th = std::max(1.4f, s * 0.085f);
    dl->AddLine(P(R(x + s * 0.2f), R(y + s * 0.25f)), P(R(x + s * 0.8f), R(y + s * 0.25f)), u, th);
    dl->AddLine(P(R(x + s * 0.2f), R(y + s * 0.75f)), P(R(x + s * 0.8f), R(y + s * 0.75f)), u, th);
    for (int k = 0; k < 3; ++k) {
        const float bx = R(x + s * (0.32f + k * 0.18f));
        dl->AddLine(P(bx, R(y + s * 0.25f)), P(bx, R(y + s * 0.75f)), u, th);
    }
}

// ключ анимации: FNV-1a по строкам и номеру
uint64_t hkey(std::string_view a, std::string_view b = {}, uint64_t salt = 0) {
    uint64_t h = 1469598103934665603ull ^ (salt * 0x9E3779B97F4A7C15ull);
    for (char c : a) h = (h ^ uint8_t(c)) * 1099511628211ull;
    h = (h ^ 0xffu) * 1099511628211ull;
    for (char c : b) h = (h ^ uint8_t(c)) * 1099511628211ull;
    return h;
}

// Анимация уже нарисованного: вершины, добавленные после v0, — масштаб к точке (cx, cy), сдвиг
// и прозрачность. Так плавно появляются окно, карточки и элементы превью целиком, со всем текстом.
void fx_verts(ImDrawList* dl, int v0, float alpha, float dx = 0, float dy = 0, float scale = 1, float cx = 0, float cy = 0) {
    alpha = std::clamp(alpha, 0.f, 1.f);
    if (alpha >= 0.999f && dx == 0 && dy == 0 && scale == 1) return;
    for (int i = v0; i < dl->VtxBuffer.Size; ++i) {
        ImDrawVert& v = dl->VtxBuffer.Data[i];
        if (scale != 1) {
            v.pos.x = cx + (v.pos.x - cx) * scale;
            v.pos.y = cy + (v.pos.y - cy) * scale;
        }
        v.pos.x += dx;
        v.pos.y += dy;
        if (alpha < 0.999f) {
            const uint32_t a = (v.col >> IM_COL32_A_SHIFT) & 0xFF;
            v.col = (v.col & ~IM_COL32_A_MASK) | (uint32_t(float(a) * alpha + 0.5f) << IM_COL32_A_SHIFT);
        }
    }
}

bool is_bind_action(const std::string& id) {
    for (int k = 0; k < BIND_ACTIONS_N; ++k)
        if (id == BIND_ACTIONS[k].id) return true;
    return false;
}

}  // namespace

std::vector<std::pair<std::string, int>> Ui::kinds(const Snapshot& snap) {
    std::map<std::string, int> cnt;
    for (const auto& it : snap.items) ++cnt[it.label];
    for (const auto& k : cfg_.j["hidden_kinds"])
        if (k.is_string()) cnt.emplace(k.get<std::string>(), 0);
    for (const auto& n : known_item_names()) cnt.emplace(n, 0);
    std::vector<std::pair<std::string, int>> v(cnt.begin(), cnt.end());
    std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second > b.second; });
    return v;
}

// ============================== бинды, действия, ввод ==============================
int Ui::bind_of(const std::string& id) const {
    auto it = cfg_.j.find("binds");
    if (it == cfg_.j.end() || !it->is_object()) return 0;
    auto k = it->find(id);
    return k != it->end() && k->is_number_integer() ? k->get<int>() : 0;
}

void Ui::do_action(const std::string& id) {
    auto title = [&]() -> std::string {
        for (int k = 0; k < BIND_ACTIONS_N; ++k)
            if (id == BIND_ACTIONS[k].id) return BIND_ACTIONS[k].title;
        return id;
    };
    auto toast = [&](const std::string& t) {
        toast_local = t;
        toast_local_t = now_s();
    };
    if (id == "map") {
        map_open = !map_open;
    } else if (id == "dump") {
        want_dump_ = true;
        toast("сохраняю, что под прицелом…");
    } else if (id == "waypoint") {
        add_waypoint();
    } else if (id == "tp_lift") {
        if (last_elev_.empty()) {
            toast("лифт не найден");
            return;
        }
        V3 best = last_elev_[0];
        for (const auto& e : last_elev_)
            if (dist3(e, cl_) < dist3(best, cl_)) best = e;
        want_tp = true;
        tp_to = {best.x, best.y, best.z + 120};
    } else if (id == "tp_look") {
        want_look_tp = true;
    } else if (id == "chaos_roll") {   // «Мне повезёт»: другое зерно — другой эффект прямо в эту минуту
        const long long mnt = (long long)std::floor(now_s() / CHAOS_PERIOD);
        int seed = cfg_.i("chaos_seed");
        const int cur = chaos_pick(seed, mnt);
        do ++seed;
        while (chaos_pick(seed, mnt) == cur);
        cfg_.set("chaos_seed", seed);
        cfg_.set("chaos", true);
        toast(std::string("Хаос: ") + CHAOS_NAMES[chaos_pick(seed, mnt)]);
    } else if (id == "dist_step") {
        cfg_.set("dist_step", (cfg_.i("dist_step") + 1) % 4);
        toast("Дальность предметов: " + dist_text(cfg_.i("dist_step")));
    } else if (id == "traps") {
        const bool v = !cfg_.b("traps");
        cfg_.set("traps", v);
        cfg_.set("outline", v);
        toast(std::string("Ловушки: ") + (v ? "вкл" : "выкл"));
    } else {
        cfg_.flip(id.c_str());
        toast(title() + (cfg_.b(id.c_str()) ? ": вкл" : ": выкл"));
    }
}

void Ui::type_text(const std::wstring& w) {
    if (!menu_open || !msearch_on_) return;
    for (wchar_t c : w) {
        if (c == 8) {   // Backspace: убрать последний символ UTF-8
            while (!msearch_.empty() && (msearch_.back() & 0xC0) == 0x80) msearch_.pop_back();
            if (!msearch_.empty()) msearch_.pop_back();
        } else if (c == 27) {
            msearch_on_ = false;
            msearch_.clear();
        } else if (c >= 32 && msearch_.size() < 48 && (c < 0xD800 || c > 0xDFFF)) {
            msearch_ += to_utf8(&c, 1);
        }
    }
    mfocus_ = -1;
    mscroll_[0] = mscroll_[1] = 0;
}

// ============================== содержимое разделов ==============================
std::vector<Ui::MCol> Ui::menu_model(const Snapshot& snap, int sec, int tab) {
    using T = MRow::T;
    std::vector<MCol> cols(2);
    auto& L = cols[0].cards;
    auto& Rt = cols[1].cards;
    auto tog = [&](const char* key, const char* title, const char* desc = "", uint32_t sw = 0) {
        MRow r;
        r.t = T::Toggle;
        r.title = title;
        r.desc = desc;
        r.sw = sw;
        r.on = cfg_.b(key);
        if (!snap.host && host_only(key)) {   // в чужой игре это считает хост
            r.desc = "в гостях не работает — это считает хост";
            r.sw = 0;
        }
        const std::string k = key;
        if (is_bind_action(k)) r.bind = k;
        r.act = [this, k](int) { cfg_.flip(k.c_str()); };
        return r;
    };
    // вариант по номеру в целом ключе настроек
    auto pick_int = [this](const char* key) {
        const std::string k = key;
        return std::function<void(int)>([this, k](int i) { cfg_.set(k.c_str(), i); });
    };
    auto seg = [&](const char* title, std::vector<std::string> opts, int cur, std::function<void(int)> set) {
        MRow r;
        r.t = T::Seg;
        r.title = title;
        r.n = int(opts.size());
        r.opts = std::move(opts);
        r.cur = cur;
        r.set = set;
        const int n = r.n;
        r.act = [n, cur, set](int dir) { set(((std::max(cur, 0) + dir) % n + n) % n); };
        return r;
    };
    auto slider = [&](const char* title, std::vector<std::string> steps, int cur, std::function<void(int)> set) {
        MRow r = seg(title, std::move(steps), std::clamp(cur, 0, 64), set);
        r.t = T::Slider;
        r.cur = std::clamp(r.cur, 0, r.n - 1);
        r.value = r.opts[r.cur];
        const int n = r.n, c = r.cur;
        r.act = [n, c, set](int dir) { set(std::clamp(c + dir, 0, n - 1)); };
        return r;
    };
    auto stat = [&](const std::string& t, const std::string& v, uint32_t c = 0) {
        MRow r;
        r.t = T::Stat;
        r.title = t;
        r.value = v;
        r.sw = c ? c : T_TXT;
        return r;
    };
    auto bar = [&](const std::string& t, const std::string& v, float frac, uint32_t c) {
        MRow r;
        r.t = T::Bar;
        r.title = t;
        r.value = v;
        r.frac = frac;
        r.sw = c;
        return r;
    };
    auto note = [&](const std::string& t) {
        MRow r;
        r.t = T::Note;
        r.title = t;
        return r;
    };
    auto div = [&]() {
        MRow r;
        r.t = T::Div;
        return r;
    };
    auto button = [&](const std::string& title, const std::string& desc,
                      std::vector<std::pair<std::string, std::function<void()>>> btns) {
        MRow r;
        r.t = T::Button;
        r.title = title;
        r.desc = desc;
        r.btns = std::move(btns);
        if (!r.btns.empty()) {   // клавиатура: → / Enter — первая кнопка, ← — последняя
            auto first = r.btns.front().second, last = r.btns.back().second;
            r.act = [first, last](int dir) { (dir < 0 ? last : first)(); };
        }
        return r;
    };
    auto key_hint = [&](const char* id) {
        const int vk = bind_of(id);
        return vk ? "клавиша " + vk_name(vk) : std::string("клавиша не назначена");
    };
    auto act_btn = [&](const char* id) { return std::function<void()>([this, id] { do_action(id); }); };
    auto xs = [](const auto& steps) {   // подписи шагов множителя: «×1», «×1.5», …
        std::vector<std::string> v;
        for (const auto f : steps) v.push_back(std::format("×{:g}", f));
        return v;
    };
    const uint32_t ACC_SOFT = mix(acc(), 0xffffff, 0.4f);   // значение «наше, не как в игре»
    const TrainerInfo& ti = snap.trainer;

    if (sec == 0 && tab == 0) {   // ---- Визуалы › Персонажи ----
        L.push_back({"ESP персонажей", "", {tog("enemies", "Враги", "надзиратели, зэки, черви — рамка и карточка", C_THREAT),
                                            tog("players", "Тиммейты", "имя, HP и скелет", C_FRIEND),
                                            tog("animals", "Крысы и животные", "своим цветом, тише врагов", C_ANIMAL),
                                            tog("boss_bar", "Полоска босса", "имя и HP сверху экрана", C_THREAT)}});
        L.push_back({"Метки", "", {tog("skeleton", "Скелеты", "иначе — только уголки рамки"),
                                   tog("spread_labels", "Разводить подписи", "налезающие метки сдвигаются и объединяются"),
                                   slider("Полная карточка до", {"10 м", "25 м", "50 м", "всегда"}, cfg_.i("card_full"),
                                          pick_int("card_full"))}});
        L.push_back({"Дальность", "",
                     {slider("Показывать врагов до", {"60 м", "120 м", "250 м", "без огр."}, cfg_.i("enemy_dist"),
                             pick_int("enemy_dist"))}});
        cols[1].preview = 0;
    } else if (sec == 0 && tab == 1) {   // ---- Визуалы › Ловушки ----
        MCard c{"Ловушки", "", {tog("traps", "Подписи ловушек", "и зона поражения на полу"), div()}};
        for (const auto& g : TRAP_GROUPS)
            c.rows.push_back(tog(g.key, g.title, g.hint,
                                 std::string_view(g.key) == "t_vehicle" || std::string_view(g.key) == "t_mine" ? C_THREAT : 0));
        L.push_back(c);
        L.push_back({"Дальность", "",
                     {slider("Показывать ловушки до", {"30 м", "60 м", "100 м", "без огр."}, cfg_.i("trap_dist"),
                             pick_int("trap_dist"))}});
        L.push_back({"Обводка", "",
                     {tog("outline", "Обводка сквозь стены", "контур самой игры: ловушки, ценное, сейфы — цвет по типу")}});
        cols[1].preview = 1;
    } else if (sec == 0 && tab == 2) {   // ---- Визуалы › Контейнеры ----
        MCard c{"Контейнеры", "", {}};
        for (const auto& g : CONT_GROUPS) {
            const std::string_view k = g.key;
            const uint32_t sw = k == "c_safe" ? C_GOLD : k == "c_fuse" ? C_OBJ : k == "c_monument" ? C_MONU : 0;
            c.rows.push_back(tog(g.key, g.title, g.hint, sw));
        }
        L.push_back(c);
        L.push_back({"Содержимое", "", {tog("cont_inside", "Что внутри закрытых", "список вещей прямо на метке шкафа")}});
        cols[1].preview = 2;
    } else if (sec == 0 && tab == 3) {   // ---- Визуалы › Лут ----
        static const char* const DIST_OPTS[4] = {"40 м", "80 м", "150 м", "без огр."};
        L.push_back({"Метки предметов", "",
                     {tog("items", "Показывать предметы", "над вещами на полу и над кучами"),
                      seg("Дальность", {DIST_OPTS[0], DIST_OPTS[1], DIST_OPTS[2], DIST_OPTS[3]}, cfg_.i("dist_step"),
                          pick_int("dist_step")),
                      tog("far_names", "Названия дальних", "без ограничения дальности — подписывать все, а не только ближние")}});
        // поиск предмета: «— нет» + виды, что есть на этаже
        MRow f;
        f.t = T::Field;
        f.title = "Искать предмет";
        int cnt = 0;
        for (const auto& it : snap.items) cnt += it.label == fl_.search;
        f.value = fl_.search.empty() ? std::string("— нет") : cap_first(fl_.search);
        f.meta = fl_.search.empty() ? std::string() : std::format("{} на этаже", cnt);
        {
            std::vector<std::string> opts{""};
            for (const auto& [n, c] : kinds(snap))
                if (c) opts.push_back(n);
            const std::string cur = fl_.search;
            f.act = [this, opts, cur](int dir) {
                auto it = std::find(opts.begin(), opts.end(), cur);
                const int i = it == opts.end() ? 0 : int(it - opts.begin()), n = int(opts.size());
                cfg_.set("search", opts[((i + dir) % n + n) % n]);
            };
        }
        L.push_back({"Фильтры", "",
                     {tog("upgrades", "Апгрейды — всегда", "мимо фильтров и дальности, со стрелкой", C_UPGRADE),
                      tog("rare_only", "Только редкие и легендарные"),
                      tog("items_closed", "Лут внутри закрытого", "в шкафах и морозилке"), f}});
        // категории: тумблер видимости + сколько на этаже и рядом
        MCard cats{"Категории", "", {}};
        for (const char* c : ITEM_CATS) {
            int n = 0, nearby = 0;
            for (const auto& it : snap.items) {
                const std::string& ic = it.cat.empty() ? std::string("разное") : it.cat;
                if (ic != c) continue;
                ++n;
                if (dist(it.loc) <= 1500) ++nearby;
            }
            MRow r = tog((std::string("cat:") + c).c_str(), cap_first(c).c_str(), "", cat_color(c));
            r.desc = n ? (nearby ? std::format("на этаже {} · рядом {}", n, nearby) : std::format("на этаже {}", n))
                       : std::string("нет на этаже");
            cats.rows.push_back(r);
        }
        L.push_back(cats);
        // виды предметов: какие показывать
        MCard ks{"Виды предметов", "", {}};
        for (const auto& [n, c] : kinds(snap)) {
            MRow r;
            r.t = T::Toggle;
            r.title = cap_first(n);
            r.desc = c ? std::format("на этаже: {}", c) : std::string();
            r.on = !cfg_.kind_hidden(n);
            const std::string name = n;
            r.act = [this, name](int) { cfg_.toggle_kind(name); };
            ks.rows.push_back(r);
        }
        Rt.push_back(ks);
        cols[1].preview = 5;
        cols[1].preview_h = 300;
    } else if (sec == 0) {   // ---- Визуалы › Транспорт ----
        L.push_back({"Лифт", "", {tog("elevator", "Лифт и машина игроков", "на дороге уезжают на машине — метка у неё", C_OBJ)}});
        L.push_back({"Машины", "",
                     {tog("t_vehicle", "Враждебные машины", "красная метка и точка на радаре", C_THREAT),
                      tog("t_road", "Пески и грязь", "машина в них вязнет"),
                      slider("Предупреждать о машине за", {"8 м", "13 м", "20 м", "30 м"}, cfg_.i("veh_alert"),
                             pick_int("veh_alert"))}});
        cols[1].preview = 3;
    } else if (sec == 1) {   // ---- Персонаж ----
        L.push_back({"Выживание", "",
                     {tog("godmode", "Бессмертие", "здоровье всегда полное", C_FRIEND),
                      tog("nofall", "Без урона от падения", "прыгай с любой высоты"),
                      tog("flashlight", "Вечный фонарик", "заряд не садится")}});
        L.push_back({"Движение", "",
                     {slider("Скорость бега", xs(SPEED_STEPS), cfg_.i("speed_mult"), pick_int("speed_mult")),
                      slider("Сила прыжка", xs(JUMP_STEPS), cfg_.i("jump_mult"), pick_int("jump_mult")),
                      tog("noslow", "Без замедлений", "ни оружие, ни слизь, ни холод, ни эффекты не замедляют")}});
        L.push_back({"Полёт", "",
                     {tog("noclip", "Полёт сквозь стены", "WASD — движение, пробел — вверх, Ctrl — вниз"),
                      slider("Скорость полёта", {"6 м/с", "12 м/с", "20 м/с", "35 м/с", "60 м/с"}, cfg_.i("clip_speed"),
                             pick_int("clip_speed")),
                      slider("Ускорение на Shift", xs(CLIP_BOOST_STEPS), cfg_.i("clip_boost"), pick_int("clip_boost")),
                      tog("clip_look", "Лететь по взгляду", "W ведёт туда, куда смотрит камера, — и вверх, и вниз"),
                      tog("car_noclip", "Машина сквозь стены", "за рулём — тот же полёт, A и D поворачивают")}});
        L.push_back({"Экран", "",
                     {tog("novfx", "Без экранных эффектов", "опьянение, тряска, безумие, виньетка; обводка остаётся")}});
        // состояние: здоровье и то, что сейчас считает игра (скорость с эффектами и нашим множителем)
        MCard st{"Состояние", "", {}};
        if (ti.hp_cur && ti.hp_max && proc_) {
            const float hp = proc_->f32(ti.hp_cur), mx = proc_->f32(ti.hp_max);
            const float fr = mx > 0 ? hp / mx : 0;
            st.rows.push_back(bar("Здоровье", std::format("{:.0f} / {:.0f}", hp, mx), fr,
                                  fr >= 0.999f ? C_FRIEND : fr > 0.35f ? C_GOLD : C_THREAT));
        } else {
            st.rows.push_back(stat("Здоровье", snap.host ? "—" : "чужая сессия", T_TXT2));
        }
        if (ti.cr_speed && proc_) {
            const float cur = proc_->f32(ti.cr_speed + 0xC), base = proc_->f32(ti.cr_speed + 8);
            if (std::isfinite(cur) && std::isfinite(base) && base > 0) {
                const bool slow = cur < base - 1, fast = cur > base + 1;
                st.rows.push_back(stat("Скорость бега", std::format("{:.1f} м/с{}", cur / 100, slow ? " · замедление" : ""),
                                       slow ? mix(C_THREAT, 0xffffff, 0.35f) : fast ? ACC_SOFT : T_TXT));
            }
        }
        if (ti.cr_jump && proc_) {
            const float j = proc_->f32(ti.cr_jump + 0xC);
            if (std::isfinite(j)) st.rows.push_back(stat("Сила прыжка", std::format("×{:.2f}", j), j > 1.001f ? ACC_SOFT : T_TXT));
        }
        Rt.push_back(st);
        Rt.push_back({"Снаряжение", "",
                      {slider("Грузоподъёмность", xs(WEIGHT_STEPS), cfg_.i("weight_mult"), pick_int("weight_mult")),
                       slider("Размер инвентаря", {"как в игре", "30", "50", "99"}, cfg_.i("inv_size"), pick_int("inv_size")),
                       slider("Дальность взаимодействия", {"как в игре", "5 м", "10 м", "20 м", "40 м"}, cfg_.i("reach"),
                              pick_int("reach")),
                       slider("Скорость обезвреживания", xs(DEFUSE_STEPS), cfg_.i("defuse_mult"), pick_int("defuse_mult")),
                       slider("Удача", xs(LUCK_STEPS), cfg_.i("luck_mult"), pick_int("luck_mult"))}});
    } else if (sec == 2) {   // ---- Оружие ----
        L.push_back({"Стрельба", "",
                     {tog("nospread", "Без разброса", "пули летят точно в прицел"),
                      tog("norecoil", "Без отдачи", "прицел не уводит при стрельбе"),
                      tog("infammo", "Бесконечные патроны", "выстрел не тратит патроны"),
                      tog("noheat", "Без перегрева", "ствол не клинит от нагрева")}});
        L.push_back({"Урон", "",
                     {slider("Множитель урона", xs(DMG_STEPS), cfg_.i("dmg_mult"), pick_int("dmg_mult")),
                      tog("onehit", "Один удар", "любой враг и любая преграда — с первого раза", C_THREAT),
                      tog("fastpunch", "Быстрые удары", "ближний бой без пауз между замахами")}});
        L.push_back({"Прочность", "",
                     {tog("nobreak", "Вещи не ломаются", "оружие, инструменты и одежда не изнашиваются", C_UPGRADE)}});
        MCard now{"В руках", "", {}};
        // наше значение — акцентом, игровое — «как в игре»
        auto ours = [&](const char* t, bool on, const char* yes) {
            now.rows.push_back(stat(t, on ? yes : "как в игре", on ? ACC_SOFT : T_TXT));
        };
        now.rows.push_back(stat("Оружие", ti.weapon.empty() ? std::string("—") : cap_first(ti.weapon)));
        ours("Разброс", fl_.nospread, "нет");
        ours("Патроны", fl_.infammo, "не тратятся");
        ours("Нагрев", fl_.noheat, "не клинит");
        ours("Прочность", fl_.nobreak, "не тратится");
        const float dm = step_of(DMG_STEPS, cfg_.i("dmg_mult"));
        const bool oh = cfg_.b("onehit");
        now.rows.push_back(stat("Урон", oh ? std::string("один удар") : dm == 1.f ? std::string("как в игре") : std::format("×{:g}", dm),
                                oh || dm != 1.f ? ACC_SOFT : T_TXT));
        if (!ti.list.empty()) now.rows.push_back(div());
        for (const auto& it : ti.list) {
            const float fr = it.max > 0 ? float(it.cur) / float(it.max) : 0;
            now.rows.push_back(bar(cap_first(it.name), std::format("{} / {}", it.cur, it.max), fr,
                                   fr >= 0.999f ? C_UPGRADE : fr > 0.35f ? C_GOLD : C_THREAT));
        }
        Rt.push_back(now);
    } else if (sec == 3) {   // ---- Навигация ----
        L.push_back({"Радар", "",
                     {tog("radar", "Мини-радар", "в левом верхнем углу"),
                      seg("Радиус", {"25 м", "40 м", "60 м", "100 м"}, ((cfg_.i("radar_range") % 4) + 4) % 4,
                          pick_int("radar_range")),
                      tog("radar_loot", "Ящики и шкафы на радаре")}});
        L.push_back({"Стрелки", "",
                     {tog("arrows", "Стрелки к целям", "сейфы, монументы, лифт, апгрейды за краем экрана"),
                      tog("arrow_enemies", "Стрелки к врагам", "к тем, кто ближе 30 м")}});
        L.push_back({"Тревога", "",
                     {tog("alert", "Враг рядом", "плашка сверху и рамка по краю экрана"),
                      slider("Срабатывать ближе чем", {"5 м", "8 м", "12 м", "20 м"}, ((cfg_.i("alert_dist") % 4) + 4) % 4,
                             pick_int("alert_dist"))}});
        L.push_back({"Маршрут", "", {tog("route", "Маршрут сбора", "номера по порядку от тебя")}});
        Rt.push_back({"План этажа", "", {button("Весь этаж сверху", key_hint("map"), {{"Открыть", act_btn("map")}})}});
        MCard wp{"Метки", "", {button("Поставить метку здесь", key_hint("waypoint"), {{"Поставить", act_btn("waypoint")}})}};
        for (size_t k = 0; k < wps_.size(); ++k) {
            const Wp w = wps_[k];
            std::vector<std::pair<std::string, std::function<void()>>> b;
            if (snap.can_tp)
                b.push_back({"Телепорт", [this, w] {
                                 want_tp = true;
                                 tp_to = {w.loc.x, w.loc.y, w.loc.z + 100};
                             }});
            b.push_back({"Удалить", [this, id = w.id] { std::erase_if(wps_, [&](const Wp& x) { return x.id == id; }); }});
            wp.rows.push_back(button(std::format("Метка {}", w.id), meters(dist(w.loc)), b));
        }
        if (wps_.size() > 1) wp.rows.push_back(button("Удалить все", "", {{"Удалить", [this] { wps_.clear(); }}}));
        Rt.push_back(wp);
        Rt.push_back({"Телепорт", "",
                      {button("К лифту", snap.can_tp ? key_hint("tp_lift") : std::string("только при внедрении в игру"),
                              snap.can_tp ? std::vector<std::pair<std::string, std::function<void()>>>{{"Телепорт", act_btn("tp_lift")}}
                                          : std::vector<std::pair<std::string, std::function<void()>>>{})}});
    } else if (sec == 4) {   // ---- Автоматизация ----
        L.push_back({"Автоподбор", "",
                     {tog("autoloot", "Собирать выбранное",
                          snap.host ? "вещи из списка справа в радиусе собираются сами"
                                    : "на чужом хосте — только вплотную, клавишей E",
                          C_FRIEND),
                      slider("Радиус", {"5 м", "10 м", "20 м", "40 м"}, cfg_.i("magnet_r"), pick_int("magnet_r"))}});
        L.push_back({"Шкафы", "",
                     {tog("autoopen", "Открывать вплотную", "шкафы, холодильники и полки — не больше двух попыток")}});
        MCard what{"Что подбирать", "", {}};
        for (const auto& [n, c] : kinds(snap)) {
            MRow r;
            r.t = T::Toggle;
            r.title = cap_first(n);
            r.desc = c ? std::format("на этаже: {}", c) : std::string();
            r.on = fl_.loot_kinds.contains(n);
            const std::string name = n;
            r.act = [this, name](int) {
                nlohmann::json arr = nlohmann::json::array();
                bool had = false;
                for (const auto& k : cfg_.j["autoloot_kinds"])
                    if (k.is_string() && k.get<std::string>() == name)
                        had = true;
                    else
                        arr.push_back(k);
                if (!had) arr.push_back(name);
                cfg_.set("autoloot_kinds", arr);
            };
            what.rows.push_back(r);
        }
        if (what.rows.empty()) what.rows.push_back(note("На этаже пока нет предметов — список появится сам."));
        Rt.push_back(what);
    } else if (sec == 5 && tab == 0) {   // ---- Этаж › Сейчас ----
        L.push_back({"Сводка", "",
                     {tog("stats", "Сводка этажа", "карточка в углу: что осталось и сколько стоит"),
                      tog("summary", "Ценность лута", "сколько ₽ лежит на этаже"),
                      tog("checklist", "Чек-лист этажа", "апгрейды и монументы; у лифта напомнит о забытом", C_UPGRADE),
                      tog("runlog", "Журнал забегов", "для вкладки «История»")}});
        L.push_back({"Лифт", "",
                     {tog("cage_fuel", "Топливо не тратится", "", C_GOLD),
                      tog("cage_fix", "Лифт не ломается", "техсостояние всегда полное", C_FRIEND),
                      slider("Скорость лифта", xs(CAGE_SPEED_STEPS), cfg_.i("cage_speed"), pick_int("cage_speed")),
                      slider("Сила сканера", xs(CAGE_SCAN_STEPS), cfg_.i("cage_scan"), pick_int("cage_scan"))}});
        L.push_back({"Машина", "",
                     {slider("Мощность и управление", xs(VEH_STEPS), cfg_.i("veh_power"), pick_int("veh_power"))}});
        if (snap.cage.ok) {   // клеть: топливо, техсостояние, груз
            const CageInfo& c = snap.cage;
            auto frac = [](float v, float m) { return m > 0 ? std::clamp(v / m, 0.f, 1.f) : 0.f; };
            auto tone = [](float f) { return f > 0.5f ? C_FRIEND : f > 0.2f ? C_GOLD : C_THREAT; };
            MCard lift{"Лифт сейчас", "", {}};
            const float ff = frac(c.fuel, c.fuel_max), tf = frac(c.tech, c.tech_max);
            lift.rows.push_back(bar("Топливо", std::format("{:.0f} / {:.0f}", c.fuel, c.fuel_max), ff, tone(ff)));
            lift.rows.push_back(bar("Техсостояние", std::format("{:.0f} / {:.0f}", c.tech, c.tech_max), tf, tone(tf)));
            if (c.weight_max > 0) {
                const float wf = frac(c.weight, c.weight_max);
                lift.rows.push_back(bar("Груз", std::format("{:.0f} / {:.0f}", c.weight, c.weight_max), wf,
                                        wf < 0.8f ? C_OBJ : wf < 1.f ? C_GOLD : C_THREAT));
            }
            L.push_back(lift);
        }
        if (!snap.quests.empty()) {
            MCard qs{"Задания этажа", "", {}};
            for (const auto& q : snap.quests) {
                if (q.target > 0)
                    qs.rows.push_back(bar(cap_first(q.title), std::format("{:.0f} / {:.0f}", q.cur, q.target), q.cur / q.target,
                                          q.cur >= q.target ? C_FRIEND : C_GOLD));
                else
                    qs.rows.push_back(stat(cap_first(q.title), "активно"));
            }
            L.push_back(qs);
        }
        cols[1].preview = 4;
    } else if (sec == 5) {   // ---- Этаж › История ----
        const auto& hs = history();
        if (hs.empty()) {
            L.push_back({"История", "", {note("Журнал пока пуст — он пишется, пока включён «Журнал забегов».")}});
        } else {
            int shown = 0, total_n = 0, total_v = 0, floors = 0;
            const HistFloor* best = nullptr;
            for (auto s = hs.rbegin(); s != hs.rend() && shown < 30; ++s) {
                MCard c{"Сеанс " + s->date, "", {}};
                for (auto f = s->floors.rbegin(); f != s->floors.rend() && shown < 30; ++f, ++shown) {
                    std::string v = std::format("{} шт · {} ₽", f->n, f->v);
                    if (f->done) v += " · " + f->dur;
                    c.rows.push_back(stat(f->title + (f->time.empty() ? "" : " · " + f->time), v, f->done ? T_TXT : C_GOLD));
                }
                L.push_back(c);
            }
            const auto& last = hs.back();
            for (const auto& f : last.floors) {
                ++floors;
                total_n += f.n;
                total_v += f.v;
                if (!best || f.v > best->v) best = &f;
            }
            MCard sum{"Последний сеанс", last.date, {stat("Этажей", std::to_string(floors)), stat("Подобрано", std::format("{} шт", total_n)),
                                                     stat("Ценность", std::format("{} ₽", total_v), C_GOLD)}};
            if (best && best->v > 0) sum.rows.push_back(stat("Лучший этаж", std::format("{} · {} ₽", best->title, best->v), C_GOLD));
            sum.rows.push_back(stat("Сеансов в журнале", std::to_string(hs.size())));
            Rt.push_back(sum);
        }
    } else if (sec == 6) {   // ---- Веселье ----
        L.push_back({"Тело", "",
                     {slider("Размер: гном ↔ великан", xs(SCALE_STEPS), cfg_.i("body_scale"), pick_int("body_scale")),
                      slider("Гравитация", {"обычная", "Марс", "Луна", "космос"}, cfg_.i("gravity"), pick_int("gravity")),
                      tog("ceiling", "Потолочник", "гравитация вверх — ходишь по потолку (эксперимент)"),
                      tog("ice", "Каток", "ноги не держат: скользишь до первой стены"),
                      slider("Скорость анимаций", {"×0.3 драма", "×0.5", "×1", "×2", "×3 Бенни Хилл"}, cfg_.i("anim_rate"),
                             pick_int("anim_rate"))}});
        L.push_back({"Драка", "",
                     {tog("vampire", "Вампир", "удары лечат тебя", C_FRIEND),
                      tog("hedgehog", "Ёж", "кто бьёт тебя — получает своё обратно"),
                      tog("kick", "Пинок в стратосферу", "удар отбрасывает в 25 раз сильнее", C_THREAT),
                      tog("boom", "Взрывные кулаки", "удар задевает всех вокруг", C_GOLD)}});
        L.push_back({"Камера", "",
                     {tog("third", "Вид от третьего лица", "штатный режим камеры игры — видно себя целиком"),
                      slider("Поле зрения", {"как в игре", "80°", "90°", "105°", "115°", "125°"}, cfg_.i("fov"), pick_int("fov")),
                      tog("drunk", "Пьяная камера", "взгляд мягко качает — мышь работает как обычно")}});
        MCard ch{"Режим хаоса", "", {tog("chaos", "Режим хаоса", "раз в минуту на тебя падает случайный эффект", C_UPGRADE)}};
        if (cfg_.b("chaos")) {
            const double left = CHAOS_PERIOD - std::fmod(now_, CHAOS_PERIOD);
            ch.rows.push_back(stat("Сейчас", ti.chaos_fx >= 0 ? std::string(CHAOS_NAMES[ti.chaos_fx]) : std::string("—"), ACC_SOFT));
            ch.rows.push_back(bar("Следующий эффект", std::format("0:{:02}", int(std::ceil(left))), float(left / CHAOS_PERIOD), acc()));
        }
        ch.rows.push_back(button("Мне повезёт", key_hint("chaos_roll"), {{"Крутить", act_btn("chaos_roll")}}));
        Rt.push_back(ch);
        Rt.push_back({"Следы", "",
                      {tog("crumbs", "Хлебные крошки", "светящийся след — дорога назад к лифту"),
                       slider("Длина следа", {"150 м", "300 м", "600 м", "весь этаж"}, cfg_.i("crumb_len"), pick_int("crumb_len")),
                       tog("deaths", "Метки смерти", "где и от чего ты умер на этом этаже"),
                       button("Стереть следы", "крошки и метки смерти этого этажа", {{"Стереть", [this] {
                                                                                          crumbs_.clear();
                                                                                          deaths_.clear();
                                                                                      }}})}});
        Rt.push_back({"Телепорт", "",
                      {button("Куда смотришь", snap.can_tp ? key_hint("tp_look") : std::string("только при внедрении в игру"),
                              snap.can_tp ? std::vector<std::pair<std::string, std::function<void()>>>{{"Телепорт", act_btn("tp_look")}}
                                          : std::vector<std::pair<std::string, std::function<void()>>>{})}});
    } else if (tab == 0) {   // ---- Настройки › Общие ----
        const std::string pr = cfg_.s("preset");
        int cur = -1;
        for (int k = 0; k < 4; ++k)
            if (pr == PRESET_NAMES[k]) cur = k;
        L.push_back({"Пресет", "",
                     {seg("", {PRESET_NAMES[0], PRESET_NAMES[1], PRESET_NAMES[2], PRESET_NAMES[3]}, cur,
                          [this](int i) { cfg_.apply_preset(PRESET_NAMES[std::clamp(i, 0, 3)]); })}});
        L.push_back({"Поведение", "",
                     {tog("autohide", "Прятать вне игры", "игра не в фокусе или открыт инвентарь"),
                      tog("hud", "Панель HUD", "счётчики, этаж и статус"),
                      tog("client_mode", "Тренер в чужой игре", "когда хостит друг: только твой персонаж; что считает хост — может не держаться")}});
        MCard prof{"Профили", "", {}};
        for (int k = 1; k <= 3; ++k) {
            const std::string saved = prof_saved(k);
            std::vector<std::pair<std::string, std::function<void()>>> b;
            b.push_back({"Сохранить", [this, k] {
                             nlohmann::json j = cfg_.j;
                             j["_saved"] = local_time("%d.%m %H:%M");
                             write_utf8_file(prof_path(k), j.dump(1, ' ', false));
                             toast_local = std::format("Профиль {} сохранён", k);
                             toast_local_t = now_s();
                         }});
            if (!saved.empty())
                b.push_back({"Загрузить", [this, k] {
                                 if (cfg_.load(prof_path(k))) {
                                     toast_local = std::format("Профиль {} загружен", k);
                                     toast_local_t = now_s();
                                 }
                             }});
            prof.rows.push_back(button(std::format("Слот {}", k), saved.empty() ? std::string("пусто") : "сохранён " + saved, b));
        }
        L.push_back(prof);
        MCard keys{"Клавиши", "", {}};
        MRow ins;
        ins.t = T::Kbd;
        ins.value = "INS";
        ins.title = "Меню";
        keys.rows.push_back(ins);
        MRow end;
        end.t = T::Kbd;
        end.value = "END";
        end.title = "Выгрузить";
        keys.rows.push_back(end);
        keys.rows.push_back(div());
        for (int k = 0; k < BIND_ACTIONS_N; ++k) {
            MRow r;
            r.t = T::Bind;
            r.title = BIND_ACTIONS[k].title;
            r.bind = BIND_ACTIONS[k].id;
            r.act = [this, id = r.bind](int) { mbind_ = id; };
            keys.rows.push_back(r);
        }
        Rt.push_back(keys);
    } else {   // ---- Настройки › Оформление ----
        MRow sw;
        sw.t = T::Swatches;
        sw.n = 7;
        sw.cur = std::clamp(cfg_.i("accent"), 0, 6);
        sw.set = pick_int("accent");
        {
            const int c = sw.cur;
            auto set = sw.set;
            sw.act = [c, set](int dir) { set(((c + dir) % 7 + 7) % 7); };
        }
        L.push_back({"Акцент", "", {sw, tog("accent_out", "Акцент вне меню", "радар, HUD и курсор того же цвета")}});
        L.push_back({"Цвета меток", "",
                     {seg("", {PALETTES[0], PALETTES[1], PALETTES[2]}, ((cfg_.i("palette") % 3) + 3) % 3, pick_int("palette"))}});
        Rt.push_back({"Размер", "",
                      {slider("Масштаб интерфейса", {"85%", "100%", "115%", "130%", "150%"}, ((cfg_.i("font_step") % 5) + 5) % 5,
                              pick_int("font_step"))}});
        Rt.push_back({"Движение", "",
                      {tog("menu_anim", "Анимации меню", "выключи — всё переключается сразу, без переходов"),
                       slider("Скорость анимаций", {"плавнее", "обычно", "быстрее"}, cfg_.i("menu_anim_speed"), pick_int("menu_anim_speed"))}});
    }
    return cols;
}

// поиск: подходящие настройки из всех разделов, по карточке на раздел
std::vector<Ui::MCol> Ui::search_model(const Snapshot& snap) {
    std::vector<MCol> cols(2);
    const std::string q = lower_ru(msearch_);
    int count = 0;
    size_t hl = 0, hr = 0;
    for (int s = 0; s < NSEC; ++s) {
        const int nt = std::max<int>(1, int(SEC_TABS[s].size()));
        for (int t = 0; t < nt; ++t) {
            const auto m = menu_model(snap, s, t);
            MCard res;
            res.title = SEC_TABS[s].empty() ? std::string(SEC_NAMES[s]) : std::string(SEC_NAMES[s]) + " › " + SEC_TABS[s][t];
            for (const auto& c : m)
                for (const auto& cd : c.cards)
                    for (const auto& r : cd.rows) {
                        if (!r.focusable()) continue;
                        const std::string hay = lower_ru(r.title + " " + r.desc + " " + cd.title);
                        if (hay.find(q) == std::string::npos) continue;
                        MRow copy = r;
                        if (copy.title.empty()) copy.title = cd.title;   // сегмент без подписи — подпись карточки
                        res.rows.push_back(copy);
                        ++count;
                    }
            if (res.rows.empty()) continue;
            const bool left = hl <= hr;
            (left ? hl : hr) += res.rows.size() + 2;
            (left ? cols[0] : cols[1]).cards.push_back(std::move(res));
        }
    }
    if (!count) {
        MCard none{"Ничего не нашлось", "", {}};
        MRow n;
        n.t = MRow::Note;
        n.title = "Попробуй другое слово: «урон», «радар», «метка», «бинд».";
        none.rows.push_back(n);
        cols[0].cards.push_back(none);
    }
    return cols;
}

// PgUp/PgDn: по кругу через все вкладки всех разделов
void Ui::menu_step(int dir) {
    std::vector<std::pair<int, int>> all;
    for (int s = 0; s < NSEC; ++s) {
        const int n = std::max<int>(1, int(SEC_TABS[s].size()));
        for (int t = 0; t < n; ++t) all.emplace_back(s, t);
    }
    int i = 0;
    for (int k = 0; k < int(all.size()); ++k)
        if (all[k].first == msec_ && all[k].second == mtab_[msec_]) i = k;
    const int n = int(all.size());
    i = ((i + dir) % n + n) % n;
    msec_ = all[i].first;
    mtab_[msec_] = all[i].second;
    msearch_on_ = false;
    msearch_.clear();
    mfocus_ = -1;
    mscroll_[0] = mscroll_[1] = 0;
}

float Ui::anim(uint64_t key, float target, float rate) {
    if (anim_.size() > 8192) anim_.clear();   // ключи разделов, которых давно не видно
    auto [it, fresh] = anim_.try_emplace(key, target);
    float& v = it->second;
    if (!motion_) v = target;
    if (!fresh) {
        v += (target - v) * (1.f - std::exp(-rate * adt_));
        if (std::fabs(target - v) < 1e-3f * std::max(1.f, std::fabs(target))) v = target;
    }
    return v;
}

float Ui::spring(uint64_t key, float target, float freq, float damp, float* vel) {
    if (spring_.size() > 8192) spring_.clear();
    auto [it, fresh] = spring_.try_emplace(key, std::pair<float, float>{target, 0.f});
    float& x = it->second.first;
    float& v = it->second.second;
    if (!motion_) x = target, v = 0;
    if (!fresh) {   // полунеявный Эйлер с подшагами по 8 мс — устойчиво при любом кадре
        const float w = 2 * float(PI) * freq;
        const int n = std::max(1, int(std::ceil(adt_ / 0.008f)));
        const float h = adt_ / float(n);
        for (int i = 0; i < n; ++i) {
            v += (-w * w * (x - target) - 2 * damp * w * v) * h;
            x += v * h;
        }
        if (std::fabs(x - target) < 1e-3f * std::max(1.f, std::fabs(target)) && std::fabs(v) < 1e-2f * std::max(1.f, std::fabs(target)))
            x = target, v = 0;
    }
    if (vel) *vel = v;
    return x;
}

bool Ui::mouse_in(float x0, float y0, float x1, float y1) const {
    return mouse.active && mouse.x >= x0 && mouse.x < x1 && mouse.y >= y0 && mouse.y < y1;
}

bool Ui::mouse_click(float x0, float y0, float x1, float y1) {
    if (!mouse.click || !mouse_in(x0, y0, x1, y1)) return false;
    mouse.click = false;   // одно нажатие — одно действие
    cfg_dirty = true;
    return true;
}

// Свой курсор: игра свой прячет, а системный она же и двигает.
void Ui::draw_cursor(ImDrawList* dl) const {
    if (!mouse.active) return;
    const float x = mouse.x, y = mouse.y, s = px(12);
    const ImVec2 p[3] = {P(x, y), P(x, y + s * 1.3f), P(x + s * 0.8f, y + s * 0.95f)};
    dl->AddTriangleFilled(p[0], p[1], p[2], col(0x000000, 0.8f));
    const ImVec2 q[3] = {P(x + 1, y + 2), P(x + 1, y + s * 1.12f), P(x + s * 0.62f, y + s * 0.86f)};
    dl->AddTriangleFilled(q[0], q[1], q[2], col(mouse.down ? acc() : 0xffffff));
    if (mcur_move_) {   // над шапкой: окно можно взять — значок «переместить»
        const float mx = x + s * 1.3f, my = y + s * 1.5f, a = px(5.5f), c = px(2.2f);
        dl->AddCircleFilled(P(mx, my), a + px(4), col(0x000000, 0.55f), 20);
        dl->AddLine(P(mx - a, my), P(mx + a, my), col(0xffffff), px(1.3f));
        dl->AddLine(P(mx, my - a), P(mx, my + a), col(0xffffff), px(1.3f));
        chevron(dl, mx + a - c, my, 1, 0, c, col(0xffffff), px(1.3f));
        chevron(dl, mx - a + c, my, -1, 0, c, col(0xffffff), px(1.3f));
        chevron(dl, mx, my + a - c, 0, 1, c, col(0xffffff), px(1.3f));
        chevron(dl, mx, my - a + c, 0, -1, c, col(0xffffff), px(1.3f));
    }
}

// ============================== превью справа ==============================
// Живое превью: та же графика, что в игре, и она слушается переключателей своего раздела —
// выключил скелеты, и они плавно гаснут; сдвинул дальность — дальняя цель пропадает или появляется.
// Персонажи — объёмные манекены из суставов: враг ходит и осматривается на поворотном круге
// (тяни мышью — повернётся), тиммейт дышит и машет, вдали патруль, у ног бегает крыса.
namespace {

// многоугольник по часовой (как ждёт сглаживание ImGui): при обратном обходе — развернуть
void poly_fill(ImDrawList* dl, ImVec2* v, int n, ImU32 c) {
    float a = 0;
    for (int i = 0; i < n; ++i) a += v[i].x * v[(i + 1) % n].y - v[(i + 1) % n].x * v[i].y;
    if (a < 0) std::reverse(v, v + n);
    dl->AddConvexPolyFilled(v, n, c);
}

// капсула на экране: два круга и перемычка между касательными
void capsule(ImDrawList* dl, ImVec2 a, ImVec2 b, float ra, float rb, ImU32 c) {
    dl->AddCircleFilled(a, ra, c, std::clamp(int(ra * 1.6f), 10, 28));
    dl->AddCircleFilled(b, rb, c, std::clamp(int(rb * 1.6f), 10, 28));
    const float dx = b.x - a.x, dy = b.y - a.y, L = std::sqrt(dx * dx + dy * dy);
    if (L < 0.5f) return;
    const float nx = -dy / L, ny = dx / L;
    ImVec2 q[4] = {P(a.x + nx * ra, a.y + ny * ra), P(b.x + nx * rb, b.y + ny * rb), P(b.x - nx * rb, b.y - ny * rb),
                   P(a.x - nx * ra, a.y - ny * ra)};
    poly_fill(dl, q, 4, c);
}

float frac(float x) { return x - std::floor(x); }
float smooth01(float x) {
    x = std::clamp(x, 0.f, 1.f);
    return x * x * (3 - 2 * x);
}

}  // namespace

void Ui::menu_preview(ImDrawList* dl, int kind, float x0, float y0, float w, float h, const Snapshot& snap) {
    if (kind == 4) {   // сводка этажа — настоящая, с текущего этажа
        floor_card(dl, snap, x0, y0, w, false);
        return;
    }
    // координаты макета 391×608 (у лута — 391×300) -> колонка
    const float sx = w / 391.f, sy = h / (kind == 5 ? 300.f : 608.f);
    auto Q = [&](float x, float y) { return P(x0 + x * sx, y0 + y * sy); };
    auto line = [&](std::initializer_list<ImVec2> pts, uint32_t c, float a, float th, bool closed = false) {
        std::vector<ImVec2> v(pts);
        dl->AddPolyline(v.data(), int(v.size()), col(c, a), closed ? ImDrawFlags_Closed : 0, px(th));
    };
    auto stage = [&](float cx, float cy, float r1x, float r1y, float r2x, float r2y, float r3x, float r3y) {
        dl->AddEllipse(Q(cx, cy), ImVec2(r1x * sx, r1y * sy), col(0x17191f), 0, 64, 1.0f);
        dl->AddEllipse(Q(cx, cy), ImVec2(r2x * sx, r2y * sy), col(0x1c1f27), 0, 64, 1.0f);
        if (r3x > 0) {
            dl->AddEllipseFilled(Q(cx, cy), ImVec2(r3x * sx, r3y * sy), col(T_STAGE), 0, 48);
            dl->AddEllipse(Q(cx, cy), ImVec2(r3x * sx, r3y * sy), col(0x21242c), 0, 48, 1.0f);
        }
        // «скан»: от центра сцены раз в 2.6 с расходится кольцо цвета акцента
        const float ph = float(std::fmod(now_, 2.6) / 2.6), k = 0.2f + 0.95f * ease_out3(ph);
        dl->AddEllipse(Q(cx, cy), ImVec2(r2x * sx * k, r2y * sy * k), col(acc(), 0.22f * (1 - ph)), 0, 64, px(1.2f));
    };
    // элемент превью: плавно появляется (с подъёмом) и гаснет вслед за своим переключателем
    auto show = [&](const char* name, bool on, auto&& draw_fn) {
        const float a = anim(hkey("pv", name, uint64_t(kind)), on ? 1.f : 0.f, 12.f);
        if (a < 0.01f) return;
        const int v0 = dl->VtxBuffer.Size;
        draw_fn();
        fx_verts(dl, v0, a, 0, px(6) * (1 - a));
    };
    auto on = [&](const char* k) { return cfg_.b(k); };
    const uint32_t red = pal(C_THREAT);
    const float t = float(std::fmod(now_, 3600.0));
    dl->PushClipRect(P(x0 - px(4), y0 - px(4)), P(x0 + w + px(4), y0 + h + px(4)), true);
    {   // пылинки: медленно поднимаются в свете сцены
        const uint32_t dc = mix(acc(), 0xffffff, 0.6f);
        for (int i = 0; i < 22; ++i) {
            const float sp = 0.035f + 0.03f * frac(i * 0.7548f), ph = frac(t * sp + i * 0.3819f);
            const float dx = x0 + w * (0.06f + 0.88f * frac(i * 0.6180f)) + px(6) * std::sin(t * 0.7f + i);
            const float dy = y0 + h * (0.96f - 0.8f * ph);
            dl->AddCircleFilled(P(dx, dy), px(0.6f + 0.7f * frac(i * 0.33f)), col(dc, 0.22f * std::sin(float(PI) * ph)), 8);
        }
    }

    if (kind == 0) {   // персонажи: враг на поворотном круге, тиммейт, дальний патруль, крыса
        using namespace fig;
        const bool en = on("enemies"), pl = on("players"), sk = on("skeleton");
        const int full = cfg_.i("card_full"), edist = cfg_.i("enemy_dist");
        const uint32_t green = pal(C_FRIEND);
        // поворот главной фигуры: тянуть мышью (с инерцией); без рук — медленно крутится сама
        const bool phov = mouse_in(x0, y0 + h * 0.18f, x0 + w, y0 + h);
        if (mouse.click && phov) {
            pv_drag_ = true;
            pv_last_x_ = mouse.x;
            mouse.click = false;
        }
        if (pv_drag_ && mouse.active && mouse.down) {
            const float d = (mouse.x - pv_last_x_) * 0.012f / s_;
            pv_last_x_ = mouse.x;
            pv_yaw_ += d;
            if (adt_ > 0) pv_vel_ = 0.5f * pv_vel_ + 0.5f * std::clamp(d / adt_, -14.f, 14.f);
            pv_touch_t_ = now_;
        } else {
            pv_drag_ = false;
            const bool alone = now_ - pv_touch_t_ > 2.5;
            pv_vel_ += ((alone ? 0.32f : 0.f) - pv_vel_) * (1 - std::exp(-(alone ? 0.7f : 2.2f) * adt_));
            pv_yaw_ += pv_vel_ * adt_;
        }
        if (demo_clock) pv_yaw_ = 0.5f + 0.32f * t;
        pv_yaw_ = float(std::remainder(double(pv_yaw_), 2 * PI));

        Cam cam;
        cam.f = 1.68f * h;
        {   // ступни главной фигуры — в точку макета (200, 478)
            const ImVec2 o = cam.proj({0, 0, 0}), want = Q(200, 478);
            cam.ox = want.x - o.x;
            cam.oy = want.y - o.y;
        }
        auto pr = [&](V p) { return cam.proj(p); };
        auto ring = [&](V c, float r, ImU32 u, float th, bool fill = false, float a0 = 0) {
            ImVec2 v[64];
            for (int k = 0; k < 64; ++k) v[k] = pr(c + rot_y(V{r, 0, 0}, a0 + float(k) * float(2 * PI) / 64));
            if (fill)
                poly_fill(dl, v, 64, u);
            else
                dl->AddPolyline(v, 64, u, ImDrawFlags_Closed, th);
        };

        // ---- позы ----
        // главная: 6 с идёт на месте, 4 с стоит и осматривается
        const float cyc = std::fmod(t, 10.f);
        const float ww = smooth01(std::min(cyc / 0.7f, (6.4f - cyc) / 0.7f));
        const Pose foe = solve(fig::mix(idle(t, 0.f), walk(t * float(2 * PI) / 1.05f), ww), {0, 0, 0}, pv_yaw_);
        // тиммейт: дышит, оглядывается, раз в 7.5 с машет
        const float wu = std::fmod(t + 3.f, 7.5f);
        const float wv = smooth01(std::min((wu - 0.3f) / 0.45f, (2.9f - wu) / 0.45f));
        const Pose mate = solve(wave(idle(t, 1.7f), t, wv), {-118, 0, -260}, 0.42f);
        // дальний враг: патруль справа, на краях разворачивается лицом к нам
        float fxp, fyaw, fwk;
        {
            const float u = std::fmod(t, 7.f) / 7.f;
            if (u < 0.42f) {
                fxp = 250 + 120 * smooth01(u / 0.42f), fyaw = float(PI / 2), fwk = 1;
            } else if (u < 0.5f) {
                const float k = smooth01((u - 0.42f) / 0.08f);
                fxp = 370, fyaw = float(PI / 2 - PI * k), fwk = 1 - 0.8f * std::sin(float(PI) * k);
            } else if (u < 0.92f) {
                fxp = 370 - 120 * smooth01((u - 0.5f) / 0.42f), fyaw = float(-PI / 2), fwk = 1;
            } else {
                const float k = smooth01((u - 0.92f) / 0.08f);
                fxp = 250, fyaw = float(-PI / 2 + PI * k), fwk = 1 - 0.8f * std::sin(float(PI) * k);
            }
        }
        const Pose patrol = solve(fig::mix(idle(t, 3.1f), walk(t * float(2 * PI) / 0.95f), fwk), {fxp, 0, -1800}, fyaw);
        // крыса: перебежками по кругу у ног
        const float ra = t * 1.1f + 0.55f * std::sin(t * 2.3f);
        const V rat{50 + 30 * std::cos(ra), 0, 110 + 18 * std::sin(ra)};
        const V rdir = [&] {
            const V n{50 + 30 * std::cos(ra + 0.05f), 0, 110 + 18 * std::sin(ra + 0.05f)};
            const V d = n - rat;
            const float L = std::sqrt(d.x * d.x + d.z * d.z);
            return L > 1e-4f ? d * (1 / L) : V{1, 0, 0};
        }();

        // ---- сцена: кольца пола, поворотный круг крутится вместе с фигурой, скан ----
        ring({0, 0, 0}, 175, col(0x15171d), 1.0f);
        ring({0, 0, 0}, 125, col(0x1a1c23), 1.0f);
        ring({0, 0, 0}, 78, col(T_STAGE), 0, true);
        ring({0, 0, 0}, 78, col(0x262a33), 1.0f);
        for (int k = 0; k < 24; ++k) {
            const V d = rot_y(V{1, 0, 0}, pv_yaw_ + float(k) * float(2 * PI) / 24);
            const bool big = k % 6 == 0;
            dl->AddLine(pr(d * (big ? 60.f : 69.f)), pr(d * 76.f), col(big ? 0x4a5060 : 0x2b2f38), big ? px(1.3f) : 1.f);
        }
        {
            const float ph = float(std::fmod(now_, 2.6) / 2.6);
            ring({0, 0, 0}, 70 + 150 * ease_out3(ph), col(acc(), 0.24f * (1 - ph)), px(1.2f));
        }
        auto shadow = [&](V at, float r, float a) {
            ImVec2 v[32];
            for (int k = 0; k < 32; ++k) v[k] = pr(at + rot_y(V{r, 0, 0}, float(k) * float(2 * PI) / 32));
            poly_fill(dl, v, 32, col(0x000000, a));
        };

        // ---- манекен: капсулы от дальних к ближним, у каждой своя кромка — видно, что рука перед телом ----
        struct Cap {
            int a, b;
            float ra, rb;
        };
        static constexpr Cap CAPS[] = {{PELVIS, CHEST, 13.5f, 15.5f}, {SH_L, SH_R, 6.5f, 6.5f}, {HIP_L, HIP_R, 8.5f, 8.5f},
                                       {CHEST, NECK, 5.5f, 5.f},      {SH_L, EL_L, 5.6f, 4.6f}, {EL_L, HA_L, 4.4f, 3.4f},
                                       {SH_R, EL_R, 5.6f, 4.6f},      {EL_R, HA_R, 4.4f, 3.4f}, {HIP_L, KN_L, 8.f, 6.f},
                                       {KN_L, AN_L, 5.8f, 4.2f},      {AN_L, TOE_L, 4.f, 3.f},  {HIP_R, KN_R, 8.f, 6.f},
                                       {KN_R, AN_R, 5.8f, 4.2f},      {AN_R, TOE_R, 4.f, 3.f}};
        auto mannequin = [&](const Pose& p, float a) {
            struct It {
                float d;
                int i;
            } ord[16];
            int n = 0;
            for (int i = 0; i < 14; ++i) ord[n++] = {(cam.depth(p.j[CAPS[i].a]) + cam.depth(p.j[CAPS[i].b])) / 2, i};
            ord[n++] = {cam.depth(p.j[HEAD]), -1};
            std::sort(ord, ord + n, [](const It& x, const It& y) { return x.d > y.d; });
            const float o = std::max(1.f, px(1.1f));
            const float d0 = cam.depth(p.j[PELVIS]);
            for (int q = 0; q < n; ++q) {
                // ближние части чуть светлее — объём без освещения
                const float nr = std::clamp((d0 - ord[q].d) / 30.f, -1.f, 1.f);
                const ImU32 fill = col(mix(0x15181f, 0x1d2129, 0.5f + 0.5f * nr), a);
                const ImU32 rim = col(mix(0x343a47, 0x58607a, 0.5f + 0.5f * nr), a);
                if (ord[q].i < 0) {
                    const ImVec2 c = pr(p.j[HEAD]);
                    const float r = p.head_r * cam.scale_at(p.j[HEAD]);
                    dl->AddCircleFilled(c, r + o, rim, 32);
                    dl->AddCircleFilled(c, r, fill, 32);
                    // визор: дуга на лице — по ней видно, куда фигура смотрит; со спины не видна
                    const V side = rot_y(p.face, float(PI / 2));
                    const V to_cam = V{0, cam.eye_h, cam.dist} - p.j[HEAD];
                    ImVec2 arc[11];
                    int na = 0;
                    for (int k = 0; k <= 10; ++k) {
                        const float u = -1.05f + 2.1f * float(k) / 10;
                        const V d = p.face * std::cos(u) + side * std::sin(u);
                        if (d.x * to_cam.x + d.y * to_cam.y + d.z * to_cam.z <= 0) {
                            if (na > 1) dl->AddPolyline(arc, na, col(0x8a93ab, a * 0.85f), 0, std::max(1.f, px(1.2f)));
                            na = 0;
                            continue;
                        }
                        arc[na++] = pr(p.j[HEAD] + d * (p.head_r * 0.93f) + V{0, 1.5f, 0});
                    }
                    if (na > 1) dl->AddPolyline(arc, na, col(0x8a93ab, a * 0.85f), 0, std::max(1.f, px(1.2f)));
                    continue;
                }
                const Cap& cp = CAPS[ord[q].i];
                const ImVec2 pa = pr(p.j[cp.a]), pb = pr(p.j[cp.b]);
                const float ra = cp.ra * cam.scale_at(p.j[cp.a]), rb = cp.rb * cam.scale_at(p.j[cp.b]);
                capsule(dl, pa, pb, ra + o, rb + o, rim);
                capsule(dl, pa, pb, ra, rb, fill);
            }
        };
        // скелет ESP — как рисует оверлей в игре
        auto skel = [&](const Pose& p, uint32_t c) {
            const float th = std::clamp(cam.scale_at(p.j[PELVIS]) * 0.9f, std::max(1.f, px(0.9f)), px(1.8f));
            for (const auto& b : BONES) dl->AddLine(pr(p.j[b[0]]), pr(p.j[b[1]]), col(c, 0.92f), th);
            dl->AddCircle(pr(p.j[HEAD]), p.head_r * 0.8f * cam.scale_at(p.j[HEAD]), col(c, 0.92f), 20, th);
            for (int jj : {SH_L, SH_R, EL_L, EL_R, HIP_L, HIP_R, KN_L, KN_R}) dl->AddCircleFilled(pr(p.j[jj]), th * 1.15f, col(c), 8);
        };
        // рамка по суставам; края догоняют плавно — шагающие ноги её не дёргают
        auto box = [&](const Pose& p, const char* id) {
            float b0 = 1e9f, b1 = 1e9f, b2 = -1e9f, b3 = -1e9f;
            for (const V& q : p.j) {
                const ImVec2 s = pr(q);
                b0 = std::min(b0, s.x), b1 = std::min(b1, s.y), b2 = std::max(b2, s.x), b3 = std::max(b3, s.y);
            }
            const ImVec2 hc = pr(p.j[HEAD]);
            const float hr = p.head_r * cam.scale_at(p.j[HEAD]);
            b1 = std::min(b1, hc.y - hr);
            const float hh = b3 - b1, cx = (b0 + b2) / 2, hw = std::max((b2 - b0) / 2, hh * 0.2f) + hh * 0.06f;
            return std::array<float, 4>{anim(hkey("bx", id, 0), cx - hw, 9), anim(hkey("bx", id, 1), b1 - hh * 0.05f, 9),
                                        anim(hkey("bx", id, 2), cx + hw, 9), anim(hkey("bx", id, 3), b3 + hh * 0.03f, 9)};
        };
        auto corners = [&](const std::array<float, 4>& b, uint32_t c) {
            const float L = std::min(b[2] - b[0], b[3] - b[1]) * 0.2f, th = std::clamp((b[3] - b[1]) * 0.008f, px(1.2f), px(2.4f));
            const ImU32 u = col(c);
            const ImVec2 c0[3] = {P(b[0], b[1] + L), P(b[0], b[1]), P(b[0] + L, b[1])};
            const ImVec2 c1[3] = {P(b[2] - L, b[1]), P(b[2], b[1]), P(b[2], b[1] + L)};
            const ImVec2 c2[3] = {P(b[2], b[3] - L), P(b[2], b[3]), P(b[2] - L, b[3])};
            const ImVec2 c3[3] = {P(b[0] + L, b[3]), P(b[0], b[3]), P(b[0], b[3] - L)};
            for (const ImVec2* cc : {c0, c1, c2, c3}) dl->AddPolyline(cc, 3, u, 0, th);
        };

        // ---- мир: дальние раньше ближних ----
        shadow({patrol.j[PELVIS].x, 0, patrol.j[PELVIS].z}, 22, 0.25f);
        mannequin(patrol, 0.75f);
        shadow({mate.j[PELVIS].x, 0, mate.j[PELVIS].z}, 26, 0.3f);
        mannequin(mate, 0.95f);
        shadow({foe.j[PELVIS].x, 0, foe.j[PELVIS].z}, 30, 0.38f);
        mannequin(foe, 1);
        {   // крыса: тело-капсула, голова, лапки мелькают, хвост вьётся
            const V side{-rdir.z, 0, rdir.x};
            shadow(rat, 9, 0.3f);
            const ImU32 rim = col(0x4b5263), fill = col(0x1a1d24);
            const V nose = rat + rdir * 10 + V{0, 4.5f, 0}, tail0 = rat - rdir * 8 + V{0, 4, 0};
            const float sc = cam.scale_at(rat);
            ImVec2 tl[7];
            for (int k = 0; k < 7; ++k)
                tl[k] = pr(tail0 - rdir * (4.5f * float(k)) + side * (std::sin(t * 9.f - float(k) * 0.9f) * 1.6f * float(k)) +
                           V{0, 4 - 0.55f * float(k), 0});
            dl->AddPolyline(tl, 7, rim, 0, std::max(1.f, px(1.1f)));
            for (int k = 0; k < 4; ++k) {   // лапки
                const float sgn = k < 2 ? 1.f : -1.f, fb = k % 2 ? -4.f : 5.f;
                const V base = rat + rdir * fb + side * (3.f * sgn) + V{0, 2.5f, 0};
                const V foot = base + rdir * (2.5f * std::sin(t * 18.f + float(k) * 1.6f)) + side * (1.5f * sgn) + V{0, -2.5f, 0};
                dl->AddLine(pr(base), pr(foot), rim, std::max(1.f, px(1.f)));
            }
            capsule(dl, pr(tail0), pr(nose), 5.2f * sc + 1, 3.6f * sc + 1, rim);
            capsule(dl, pr(tail0), pr(nose), 5.2f * sc, 3.6f * sc, fill);
            dl->AddCircleFilled(pr(nose + rdir * 2 + V{0, 1, 0}), std::max(1.f, 1.1f * sc), col(0x8a93ab), 8);
        }

        // ---- ESP поверх мира ----
        const auto fb = box(foe, "foe"), mb = box(mate, "mate"), rb = box(patrol, "far");
        show("far", en && edist >= 1, [&] {   // дальний: видно, если «Показывать врагов до» не меньше 120 м
            Pill p;
            p.icon = Icon::Enemy;
            p.color = red;
            p.name = "Зэк";
            p.dist = "90 м";
            const float pw = pill_w(p);
            pill(dl, std::clamp((rb[0] + rb[2]) / 2 - pw / 2, x0, x0 + w - pw), rb[1] - pill_h() - px(5), p);
        });
        show("mate_sk", pl && sk, [&] { skel(mate, green); });
        show("mate", pl, [&] {
            corners(mb, green);
            LCard lc;
            lc.color = green;
            lc.title = "Шурик";
            lc.dist = "9 м";
            lc.chips = {{"тиммейт", green}};
            lc.hp = 0.62f;
            lc.hpv = "62";
            lc.w = px(124);
            lcard(dl, std::clamp((mb[0] + mb[2]) / 2 - lc.w / 2, x0, x0 + w - lc.w), mb[1] - px(8) - lcard_h(lc), lc);
        });
        show("rat", on("animals"), [&] {
            Pill p;
            p.color = pal(C_ANIMAL);
            p.name = "Крыса";
            p.dist = "6 м";
            const ImVec2 rp = pr(rat + V{0, 14, 0});
            const float pw = pill_w(p);
            pill(dl, std::clamp(rp.x - pw / 2, x0, x0 + w - pw), rp.y - pill_h(), p);
        });
        show("foe_sk", en && sk, [&] { skel(foe, red); });
        show("foe", en, [&] { corners(fb, red); });
        show("foe_card", en && full >= 1, [&] {   // 18 м: полная карточка, если «Полная карточка до» ≥ 25 м
            LCard lc;
            lc.color = red;
            lc.title = "Надзиратель";
            lc.dist = "18 м";
            lc.chips = {{"враг", red}, {"за стеной", 0}};
            lc.hp = 0.7f;
            lc.hpv = "70";
            lc.w = px(178);
            lcard(dl, std::clamp((fb[0] + fb[2]) / 2 - lc.w / 2, x0, x0 + w - lc.w), fb[1] - px(8) - lcard_h(lc), lc);
        });
        show("foe_pill", en && full < 1, [&] {
            Pill p;
            p.icon = Icon::Enemy;
            p.color = red;
            p.tint = true;
            p.name = "Надзиратель";
            p.dist = "18 м";
            const float pw = pill_w(p);
            pill(dl, std::clamp((fb[0] + fb[2]) / 2 - pw / 2, x0, x0 + w - pw), fb[1] - px(6) - pill_h(), p);
        });
        show("boss", on("boss_bar"), [&] {   // полоска босса сверху экрана
            const float bx0 = Q(60, 0).x, bx1 = Q(331, 0).x, by = Q(0, 20).y;
            const std::string tt = "ПАЛАЧ", v = "640 / 1000";
            text(dl, f_bold_, px(11), (bx0 + bx1) / 2 - tw(f_bold_, px(11), tt, 0.12f) / 2, by, mix(red, 0xffffff, 0.55f), 1, tt, 0.12f);
            const float yb = by + px(20);
            const float hp = 0.64f + 0.015f * std::sin(t * 1.3f);   // босса потихоньку бьют
            dl->AddRectFilled(P(R(bx0), R(yb)), P(R(bx1), R(yb + px(5))), col(T_BAR), px(2.5f));
            const int gv = dl->VtxBuffer.Size;
            dl->AddRectFilled(P(R(bx0), R(yb)), P(R(bx0 + (bx1 - bx0) * hp), R(yb + px(5))), col(red), px(2.5f));
            grad_verts(dl, gv, bx0, bx1, mix(red, 0x000000, 0.25f), mix(red, 0xffffff, 0.15f), true);
            text(dl, f_mono_, px(10), (bx0 + bx1) / 2 - tw(f_mono_, px(10), v) / 2, yb + px(9), T_TXT2, 1, v);
        });
        {   // подсказка: появляется на наведении, пока не тянут
            const float ha = anim(hkey("pv_hint"), phov && !pv_drag_ && mouse.active ? 1.f : 0.f, 10);
            if (ha > 0.01f) {
                const std::string ht = "тяни — повернуть";
                const float hx = x0 + px(2), hy = y0 + h - px(14);
                const ImU32 hc = col(T_DESC, ha);
                const float r = px(5), cx = hx + r, cy = hy + px(1);
                dl->PathArcTo(P(cx, cy), r, float(PI) * 0.15f, float(PI) * 1.25f, 14);
                dl->PathStroke(hc, 0, px(1.2f));
                chevron(dl, cx + r * std::cos(float(PI) * 0.15f), cy + r * std::sin(float(PI) * 0.15f), 0.196f, -0.98f, px(2.2f), hc, px(1.2f));
                text(dl, f_reg_, px(10.5f), hx + 2 * r + px(6), hy - px(6.5f), T_DESC, ha, ht);
            }
        }
    } else if (kind == 1) {   // ловушки: мина, растяжка, капкан, слизь и обводка игры
        const bool tr = on("traps"), outl = on("outline");
        const int td = cfg_.i("trap_dist");   // 30 / 60 / 100 м / без огр.
        const bool mine = tr && on("t_mine"), wire = tr && on("t_wire"), bear = tr && on("t_bear") && td >= 1,
                   slime = tr && on("t_slime");
        stage(195, 430, 190, 90, 140, 62, 90, 38);
        // модели на полу видны всегда — это сам мир
        dl->AddEllipseFilled(Q(128, 452), ImVec2(14 * sx, 5 * sy), col(0x2a2d36), 0, 24);
        dl->AddEllipse(Q(128, 452), ImVec2(14 * sx, 5 * sy), col(0x5d6270), 0, 24, 1.0f);
        if (std::fmod(t, 1.1f) < 0.16f) {   // огонёк мины мигает
            dl->AddCircleFilled(Q(128, 449), px(4.5f), col(red, 0.25f), 12);
            dl->AddCircleFilled(Q(128, 449), px(1.8f), col(mix(red, 0xffffff, 0.3f)), 10);
        }
        line({Q(236, 380), Q(236, 422)}, T_WIRE, 1, 1.4f);
        line({Q(332, 398), Q(332, 440)}, T_WIRE, 1, 1.4f);
        dl->AddEllipse(Q(300, 494), ImVec2(24 * sx, 8 * sy), col(0x5d6270), 0, 28, px(1.2f));   // капкан
        line({Q(280, 494), Q(285, 487), Q(290, 494), Q(295, 487), Q(300, 494), Q(305, 487), Q(310, 494), Q(315, 487), Q(320, 494)},
             0x5d6270, 1, 1.1f);
        dl->AddEllipseFilled(Q(96, 518), ImVec2(30 * sx, 9 * sy), col(0x6fd17a, 0.07f), 0, 32);   // лужа слизи
        dl->AddEllipse(Q(96, 518), ImVec2(30 * sx, 9 * sy), col(0x48614d), 0, 32, 1.0f);
        for (int k = 0; k < 2; ++k) {   // по слизи расходятся круги
            const float ph = frac(t * 0.45f + k * 0.5f);
            dl->AddEllipse(Q(96, 518), ImVec2(30 * sx * ph, 9 * sy * ph), col(0x6fd17a, 0.3f * (1 - ph)), 0, 32, 1.0f);
        }
        // обводка игры — яркий контур поверх стен у видимых ловушек; дышит
        const float glow = 0.75f + 0.25f * std::sin(t * 3.f);
        show("mine_out", outl && mine, [&] {
            dl->AddEllipse(Q(128, 452), ImVec2(17 * sx, 7 * sy), col(red, 0.95f), 0, 28, px(2.0f));
            dl->AddEllipse(Q(128, 452), ImVec2(21 * sx, 10 * sy), col(red, 0.22f * glow), 0, 28, px(3.5f));
        });
        show("bear_out", outl && bear, [&] {
            dl->AddEllipse(Q(300, 494), ImVec2(27 * sx, 11 * sy), col(red, 0.9f), 0, 28, px(2.0f));
            dl->AddEllipse(Q(300, 494), ImVec2(31 * sx, 14 * sy), col(red, 0.2f * glow), 0, 28, px(3.5f));
        });
        Pill a;
        a.icon = Icon::Hazard;
        a.color = red;
        a.tint = true;
        show("mine", mine, [&] {
            dl->AddEllipseFilled(Q(128, 452), ImVec2(58 * sx, 18 * sy), col(red, 0.07f), 0, 40);
            dashed_ellipse(dl, Q(128, 452), 58 * sx, 18 * sy, col(red, 0.9f), px(1.4f));
            a.name = "Мина взрывная";
            a.dist = "7 м";
            pill(dl, Q(52, 0).x, Q(0, 360).y, a);
        });
        show("wire", wire, [&] {   // растяжка: «бегущий» пунктир — как натянутая леска
            dashed(dl, Q(236, 412), Q(332, 430), col(red, 0.9f), px(1.4f), px(3), px(4), px(7) * frac(t * 1.2f));
            a.name = "Растяжка";
            a.dist = "12 м";
            pill(dl, Q(196, 0).x, Q(0, 318).y, a);
        });
        show("bear", bear, [&] {   // 45 м: видно, если «Показывать ловушки до» не меньше 60 м
            a.name = "Капкан";
            a.dist = "45 м";
            pill(dl, std::min(Q(300, 0).x - pill_w(a) / 2, x0 + w - pill_w(a)), Q(0, 476).y - pill_h(), a);
        });
        show("slime", slime, [&] {
            Pill p;
            p.icon = Icon::Hazard;
            p.color = pal(C_ANIMAL);
            p.name = "Слизь";
            p.dist = "9 м";
            pill(dl, std::max(x0, Q(96, 0).x - pill_w(p) / 2), Q(0, 502).y - pill_h(), p);
        });
    } else if (kind == 2) {   // контейнеры: шкаф (с содержимым или без), сейф, монумент, ящик
        const bool inside = on("cont_inside");
        stage(195, 450, 190, 80, 130, 52, 0, 0);
        line({Q(40, 300), Q(100, 284), Q(100, 440), Q(40, 456)}, T_WIRE, 1, 1.3f, true);
        line({Q(100, 284), Q(132, 296), Q(132, 452), Q(100, 440)}, T_WIRE, 1, 1.3f);
        line({Q(70, 292), Q(70, 448)}, T_WIRE, 1, 1.3f);
        line({Q(252, 380), Q(310, 366), Q(346, 380), Q(288, 394)}, T_WIRE, 1, 1.3f, true);
        line({Q(252, 380), Q(252, 444), Q(288, 458), Q(288, 394)}, T_WIRE, 1, 1.3f);
        line({Q(288, 458), Q(346, 444), Q(346, 380)}, T_WIRE, 1, 1.3f);
        {   // сейф: кодовый диск крутят туда-сюда
            const ImVec2 dc = Q(270, 420);
            dl->AddCircle(dc, 9 * sy, col(C_GOLD), 20, px(1.4f));
            const float an = 2.2f * std::sin(t * 0.9f) + 0.6f * std::sin(t * 2.3f);
            dl->AddLine(dc, P(dc.x + std::cos(an) * 7 * sy, dc.y + std::sin(an) * 7 * sy), col(C_GOLD), px(1.4f));
        }
        {   // монумент мерцает
            const float g = 0.5f + 0.5f * std::sin(t * 2.f);
            line({Q(186, 520), Q(192, 404), Q(198, 380), Q(204, 404), Q(210, 520)}, C_MONU, 0.12f + 0.18f * g, 4.f, true);
            line({Q(186, 520), Q(192, 404), Q(198, 380), Q(204, 404), Q(210, 520)}, C_MONU, 0.9f, 1.3f, true);
            dl->AddCircleFilled(Q(198, 372 - 6 * g), px(1.6f), col(C_MONU, 0.4f + 0.5f * g), 8);
        }
        line({Q(176, 522), Q(220, 522)}, C_MONU, 0.9f, 1.3f);
        line({Q(138, 492), Q(166, 492), Q(166, 522), Q(138, 522)}, T_WIRE, 1, 1.2f, true);   // ящик
        line({Q(138, 492), Q(146, 484), Q(174, 484), Q(166, 492)}, T_WIRE, 1, 1.2f);
        line({Q(174, 484), Q(174, 514), Q(166, 522)}, T_WIRE, 1, 1.2f);
        show("locker", on("c_locker") && !inside, [&] {
            Pill p;
            p.icon = Icon::Locker;
            p.name = "Шкаф";
            p.count = "×3";
            p.dist = "4 м";
            pill(dl, Q(22, 0).x, Q(0, 246).y, p);
        });
        show("locker_in", on("c_locker") && inside, [&] {   // «Что внутри закрытых» — список прямо на метке
            LCard c;
            c.icon = Icon::Locker;
            c.title = "Шкаф";
            c.dist = "4 м";
            c.sub = "отмычка · бутылка ×2";
            c.w = px(170);
            lcard(dl, Q(16, 0).x, Q(0, 272).y - lcard_h(c), c);
        });
        show("safe", on("c_safe"), [&] {
            LCard s;
            s.color = pal(C_GOLD);
            s.icon = Icon::Safe;
            s.title = "Сейф";
            s.dist = "18 м";
            s.w = px(140);
            lcard(dl, Q(226, 0).x, Q(0, 316).y, s);
        });
        show("mon", on("c_monument"), [&] {
            LCard m;
            m.color = pal(C_MONU);
            m.title = "Монумент";
            m.dist = "21 м";
            m.sub = "смена перков";
            m.w = px(168);
            lcard(dl, Q(112, 0).x, Q(0, 140).y, m);
        });
        show("crate", on("c_crate"), [&] {
            Pill p;
            p.icon = Icon::Crate;
            p.name = "Ящик";
            p.dist = "6 м";
            pill(dl, Q(152, 0).x - pill_w(p) / 2, Q(0, 532).y, p);
        });
    } else if (kind == 3) {   // лифт, машины, пески
        const bool car = on("t_vehicle");
        stage(200, 440, 190, 96, 140, 66, 0, 0);
        dl->AddEllipseFilled(Q(84, 522), ImVec2(58 * sx, 15 * sy), col(0xc9a46a, 0.06f), 0, 40);   // пески
        dl->AddEllipse(Q(84, 522), ImVec2(58 * sx, 15 * sy), col(0x4d4536), 0, 40, 1.0f);
        for (int k = 0; k < 9; ++k) {   // песок пересыпается
            const float ph = frac(t * 0.25f + k * 0.13f), xx = 40 + 88 * frac(k * 0.618f) + 10 * ph;
            dl->AddCircleFilled(Q(xx, 522 - 9 * std::sin(float(PI) * ph) - 4 * frac(k * 0.41f)), px(0.9f),
                                col(0xd8b07a, 0.45f * std::sin(float(PI) * ph)), 6);
        }
        const float bob = std::sin(t * 7.f) * 0.8f;   // машина на ходу: кузов чуть покачивает
        line({Q(84, 418 + bob), Q(112, 386 + bob), Q(178, 372 + bob), Q(238, 382 + bob), Q(312, 404 + bob), Q(326, 418 + bob),
              Q(306, 446 + bob), Q(236, 462 + bob), Q(114, 440 + bob)},
             T_WIRE, 1, 1.2f, true);
        line({Q(150, 380 + bob), Q(170, 352 + bob), Q(236, 360 + bob), Q(262, 386 + bob)}, T_WIRE, 1, 1.2f);
        for (const auto& wh : {std::array<float, 4>{128, 438, 15, 11}, {238, 462, 15, 11}, {300, 440, 13, 10}}) {   // колёса крутятся
            const ImVec2 c = Q(wh[0], wh[1]);
            dl->AddEllipse(c, ImVec2(wh[2] * sx, wh[3] * sy), col(T_WIRE), 0, 24, px(1.2f));
            for (int k = 0; k < 3; ++k) {
                const float an = t * 5.f + float(k) * float(2 * PI / 3);
                dl->AddLine(c, P(c.x + std::cos(an) * wh[2] * sx * 0.75f, c.y + std::sin(an) * wh[3] * sy * 0.75f), col(T_WIRE, 0.6f), 1.f);
            }
        }
        show("road", on("t_road"), [&] {
            const uint32_t sand = 0xd8b07a;
            dashed_ellipse(dl, Q(84, 522), 58 * sx, 15 * sy, col(sand, 0.85f), px(1.3f));
            Pill p;
            p.color = sand;
            p.name = "Пески";
            p.dist = "8 м";
            pill(dl, std::max(x0, Q(84, 0).x - pill_w(p) / 2), Q(0, 500).y - pill_h(), p);
        });
        show("car", car, [&] {
            const ImVec2 bf[4] = {Q(60, 430 + bob), Q(240, 480 + bob), Q(340, 428 + bob), Q(160, 382 + bob)};
            dl->AddConvexPolyFilled(bf, 4, col(red, 0.06f));
            line({Q(60, 430 + bob), Q(240, 480 + bob), Q(340, 428 + bob)}, red, 1, 1.4f);
            line({Q(60, 360 + bob), Q(240, 410 + bob), Q(340, 358 + bob), Q(160, 312 + bob)}, red, 1, 1.4f, true);
            line({Q(60, 430 + bob), Q(60, 360 + bob)}, red, 1, 1.4f);
            line({Q(240, 480 + bob), Q(240, 410 + bob)}, red, 1, 1.4f);
            line({Q(340, 428 + bob), Q(340, 358 + bob)}, red, 1, 1.4f);
            line({Q(340, 428 + bob), Q(160, 382 + bob), Q(60, 430 + bob)}, red, 0.35f, 1.0f);
            line({Q(160, 382 + bob), Q(160, 312 + bob)}, red, 0.35f, 1.0f);
            LCard v;
            v.color = red;
            v.title = "Машина";
            v.dist = "11 м";
            v.chips = {{"опасность", red}, {"едет к тебе", 0}};
            v.w = px(172);
            lcard(dl, Q(118, 0).x, Q(0, 222).y, v);
        });
        show("elev", on("elevator"), [&] {
            Pill l;
            l.color = C_OBJ;
            l.name = "Лифт";
            l.dist = "26 м";
            l.chev_left = true;
            pill(dl, Q(16, 0).x, Q(0, 140).y, l);
        });
        show("valert", car && cfg_.i("veh_alert") >= 1, [&] {   // 11 м: тревога, если порог не меньше 13 м
            const std::string tt = "МАШИНА РЯДОМ", d = "11 м";
            const float bw = px(34) + tw(f_bold_, px(11), tt, 0.08f) + px(12) + tw(f_mono_, px(11), d) + px(16), bh = px(30);
            const float bx = Q(195, 0).x - bw / 2, by = Q(0, 40).y;
            const float pulse = 0.55f + 0.35f * std::sin(float(now_) * 4.f);
            dl->AddRectFilled(P(R(bx), R(by)), P(R(bx + bw), R(by + bh)), col(mix(T_GLASS, red, 0.18f), 0.94f), bh / 2);
            dl->AddRect(P(R(bx) + 0.5f, R(by) + 0.5f), P(R(bx + bw) - 0.5f, R(by + bh) - 0.5f), col(red, pulse), bh / 2, 0, 1.0f);
            icon(dl, Icon::Hazard, bx + px(19), by + bh / 2, px(14), red);
            float tx = bx + px(34);
            text(dl, f_bold_, px(11), tx, by + bh / 2 - px(8), mix(red, 0xffffff, 0.7f), 1, tt, 0.08f);
            tx += tw(f_bold_, px(11), tt, 0.08f) + px(12);
            text(dl, f_mono_, px(11), tx, by + bh / 2 - px(8), mix(red, 0xffffff, 0.35f), 1, d);
        });
    } else if (kind == 5) {   // лут: вещи на полу слушаются фильтров, категорий, видов, дальности и поиска
        struct It {
            float x, y;
            const char *label, *cat, *rar;
            int price;
            const char *cnt, *dist;
            int kind;   // 0 обычная, 1 апгрейд, 2 в закрытом шкафу, 3 дальняя (120 м)
        };
        static const It ITEMS[] = {
            {104, 226, "отмычка", "инструмент", "Rare", 30, "", "6 м", 0},
            {262, 240, "бутылка", "разное", "", 3, "×3", "4 м", 0},
            {322, 182, "патроны", "патроны", "", 12, "", "12 м", 0},
            {74, 166, "куртка", "одежда", "Legendary", 45, "", "21 м", 0},
            {200, 128, "шестерня", "апгрейд", "", 0, "", "27 м", 1},
            {330, 276, "чифир", "разное", "", 8, "", "3 м", 2},
            {214, 76, "водка", "разное", "", 5, "", "120 м", 3},
        };
        const bool items = on("items"), rare = on("rare_only"), upg = on("upgrades"), closed = on("items_closed"),
                   far_names = on("far_names");
        const int ds = cfg_.i("dist_step");   // 40 / 80 / 150 м / без огр.
        stage(195, 200, 188, 96, 128, 62, 0, 0);
        line({Q(306, 258), Q(354, 258), Q(354, 294), Q(306, 294)}, T_WIRE, 0.8f, 1.1f, true);   // шкаф с чифиром
        int idx = 0;
        for (const It& it : ITEMS) {
            // вещи чуть покачиваются — каждая в своём ритме; в шкафу — нет
            const float bob = it.kind == 2 ? 0.f : 2.2f * std::sin(t * 1.7f + float(idx++) * 1.3f);
            dl->AddRect(Q(it.x - 6, it.y - 4 + bob), Q(it.x + 6, it.y + 4 + bob), col(T_WIRE), px(2), 0, px(1.1f));
            const std::string_view rar = it.rar;
            if (rar == "Legendary") {   // легендарное поблёскивает
                const float tw4 = std::max(0.f, std::sin(t * 2.4f));
                const ImVec2 c = Q(it.x + 7, it.y - 7 + bob);
                const float r = px(4) * tw4;
                dl->AddLine(P(c.x - r, c.y), P(c.x + r, c.y), col(C_GOLD, tw4), 1.f);
                dl->AddLine(P(c.x, c.y - r), P(c.x, c.y + r), col(C_GOLD, tw4), 1.f);
            }
            const bool hit = !fl_.search.empty() && fl_.search == it.label;
            bool vis = items && cfg_.b((std::string("cat:") + it.cat).c_str()) && !cfg_.kind_hidden(it.label) &&
                       (!rare || rar == "Rare" || rar == "Legendary");
            if (it.kind == 1) vis = vis || upg;       // апгрейды — мимо фильтров
            if (it.kind == 2) vis = vis && closed;    // лут внутри закрытого
            if (it.kind == 3) vis = vis && ds >= 2;   // дальше 80 м
            show(it.label, vis || hit, [&] {
                if (it.kind == 3 && ds == 3 && !far_names && !hit) {   // без огр. и без названий дальних — точка
                    dl->AddCircleFilled(Q(it.x, it.y - 12 + bob), px(3), col(C_STEEL), 12);
                    return;
                }
                Pill p;
                p.name = cap_first(it.label);
                p.count = it.kind == 2 ? "в шкафу" : it.cnt;
                p.dist = it.dist;
                if (it.price) p.price = rub(it.price);
                p.icon = hit ? Icon::Search : it.kind == 1 ? Icon::Upgrade : Icon::Diamond;
                p.color = hit ? C_SEARCH : it.kind == 1 ? pal(C_UPGRADE) : rar == "Legendary" ? pal(C_GOLD) : rar == "Rare" ? pal(C_RARE) : C_STEEL;
                p.tint = hit || it.kind == 1;
                p.filled = rar == "Legendary";
                if (it.kind == 1) p.tag = "АПГРЕЙД";
                const float pw = pill_w(p), px0 = std::clamp(Q(it.x, 0).x - pw / 2, x0, x0 + w - pw);
                pill(dl, px0, Q(0, it.y + bob).y - px(10) - pill_h(), p);
                if (hit) {   // искомое: кольца, как в игре, — и пульсируют
                    const float ph = frac(t * 0.8f);
                    dl->AddCircle(Q(it.x, it.y + bob), px(12), col(C_SEARCH, 0.9f), 32, px(1.5f));
                    dl->AddCircle(Q(it.x, it.y + bob), px(14 + 16 * ph), col(C_SEARCH, 0.45f * (1 - ph)), 40, 1.0f);
                }
            });
        }
    }
    dl->PopClipRect();
}

// ============================== меню ==============================
namespace {

// бинд действия; та же клавиша у другого действия снимается
void set_bind(Settings& cfg, const std::string& id, int vk) {
    auto& b = cfg.j["binds"];
    if (!b.is_object()) b = nlohmann::json::object();
    if (vk)
        for (auto it = b.begin(); it != b.end(); ++it)
            if (it.key() != id && it->is_number_integer() && it->get<int>() == vk) *it = 0;
    b[id] = vk;
    ++cfg.rev;
}

std::string bind_title(const std::string& id) {
    for (int k = 0; k < BIND_ACTIONS_N; ++k)
        if (id == BIND_ACTIONS[k].id) return BIND_ACTIONS[k].title;
    return id;
}

std::string g_bind_seen;   // для какого действия уже снят «исходный» снимок клавиш
bool g_ctrl_f = false, g_esc = false;

}  // namespace

void Ui::draw_menu(ImDrawList* dl, const Snapshot& snap) {
    // время кадра для анимаций; окно появляется и исчезает за 0.18 с
    static constexpr float MOTION_SPEED[3] = {0.7f, 1.f, 1.5f};   // плавнее / обычно / быстрее
    motion_ = cfg_.b("menu_anim");
    if (rip_.size() > 64) rip_.clear();   // «рябь» строк, которых давно не видно
    adt_ = float(std::clamp(now_ - anim_t_, 0.0, 0.1)) * MOTION_SPEED[std::clamp(cfg_.i("menu_anim_speed"), 0, 2)];
    anim_t_ = now_;
    const float p_prev = menu_p_;
    menu_p_ = motion_ ? std::clamp(menu_p_ + (menu_open ? 1.f : -1.f) * adt_ / 0.18f, 0.f, 1.f) : (menu_open ? 1.f : 0.f);
    if (menu_p_ <= 0) {
        mdrag_ = false;
        return;
    }
    if (p_prev <= 0) msw_t_ = now_;   // только открыли — карточки въезжают по очереди
    const float ap = 1 - (1 - menu_p_) * (1 - menu_p_) * (1 - menu_p_);
    dl->AddRectFilled(P(0, 0), P(W_, H_), col(0x04050a, 0.24f * ap));   // игра за окном чуть уходит в тень
    const int vtx0 = dl->VtxBuffer.Size, cmd0 = dl->CmdBuffer.Size;
    const float saved = s_;
    // окно 880×720 в масштабе экрана, но не больше самого экрана
    s_ = std::min(s_, std::min((H_ - 40) / 720.f, (W_ - 40) / 880.f));
    const uint32_t A = acc(), A_TXT = mix(A, 0xffffff, 0.4f);
    const float WW = px(880), WH = px(720);
    // место окна: центр экрана + сдвиг, заданный перетаскиванием; окно всегда целиком на экране
    if (mdrag_ && mouse.active && mouse.down) {
        mdx_ = mouse.x - mgrab_x_;
        mdy_ = mouse.y - mgrab_y_;
    } else if (mdrag_) {   // отпустили — запомнить место
        mdrag_ = false;
        cfg_.set("menu_x", int(std::lround(mdx_)));
        cfg_.set("menu_y", int(std::lround(mdy_)));
        cfg_dirty = true;
    } else {
        mdx_ = float(cfg_.i("menu_x"));
        mdy_ = float(cfg_.i("menu_y"));
    }
    const float lim_x = std::max(0.f, (W_ - WW) / 2), lim_y = std::max(0.f, (H_ - WH) / 2);
    mdx_ = std::clamp(mdx_, -lim_x, lim_x);
    mdy_ = std::clamp(mdy_, -lim_y, lim_y);
    const float x0 = R((W_ - WW) / 2 + mdx_), y0 = R((H_ - WH) / 2 + mdy_), x1 = x0 + WW, y1 = y0 + WH;
    const float RAIL = px(56), HEAD = px(52), FOOT = px(30);
    const bool moved = std::fabs(mouse.x - mlast_mx_) > 0.5f || std::fabs(mouse.y - mlast_my_) > 0.5f;
    mlast_mx_ = mouse.x, mlast_my_ = mouse.y;
    const bool searching = msearch_on_ && !msearch_.empty();
    auto leave_search = [&] {
        msearch_on_ = false;
        msearch_.clear();
    };

    // окно
    for (int k = 0; k < 4; ++k) {   // мягкая тень в несколько слоёв
        const float e = px(5.f + 7.f * k);
        dl->AddRectFilled(P(x0 - e * 0.5f, y0 + px(4) - e * 0.25f), P(x1 + e * 0.5f, y1 + px(8) + e), col(0x000000, 0.09f), px(22) + e);
    }
    {   // окно и колонка разделов: сверху чуть светлее — как стекло под верхним светом
        const int gv = dl->VtxBuffer.Size;
        dl->AddRectFilled(P(x0, y0), P(x1, y1), col(T_WIN), px(22));
        grad_verts(dl, gv, y0, y1, 0x0f1117, 0x0a0b0e);
        const int rv = dl->VtxBuffer.Size;
        dl->AddRectFilled(P(x0, y0), P(x0 + RAIL, y1), col(T_RAIL), px(22), ImDrawFlags_RoundCornersLeft);
        grad_verts(dl, rv, y0, y1, 0x111319, 0x0b0c10);
    }
    {   // мягкий отсвет акцента в левом верхнем углу шапки
        const int gv = dl->VtxBuffer.Size;
        dl->AddRectFilled(P(x0 + RAIL, y0), P(x0 + RAIL + px(320), y0 + px(52)), col(A, 0.05f), 0);
        for (int i = gv; i < dl->VtxBuffer.Size; ++i) {   // гаснет вправо
            ImDrawVert& v = dl->VtxBuffer.Data[i];
            const float k = 1 - std::clamp((v.pos.x - x0 - RAIL) / px(320), 0.f, 1.f);
            v.col = (v.col & ~IM_COL32_A_MASK) | (uint32_t(float((v.col >> IM_COL32_A_SHIFT) & 0xFF) * k) << IM_COL32_A_SHIFT);
        }
    }
    dl->AddLine(P(x0 + RAIL + 0.5f, y0), P(x0 + RAIL + 0.5f, y1), col(T_LINE));
    dl->AddRect(P(x0 + 0.5f, y0 + 0.5f), P(x1 - 0.5f, y1 - 0.5f), col(T_WIN_LINE), px(22), 0, 1.0f);
    dl->AddLine(P(x0 + px(22), y0 + 1.5f), P(x1 - px(22), y0 + 1.5f), col(0xffffff, 0.06f), 1.0f);   // блик кромки

    // ---- колонка разделов ----
    for (int k = 3; k >= 1; --k)   // мягкое свечение акцента за значком
        dl->AddCircleFilled(P(x0 + px(28), y0 + px(28)), px(8.f + 8.f * k), col(A, 0.03f), 32);
    cage_mark(dl, x0 + px(14), y0 + px(14), px(28), A, px(8));
    {   // по значку раз в 6 с пробегает блик (обрезка с отступом 3 — не вылезает за скругления)
        const float ph = float(std::fmod(now_, 6.0) / 0.9);
        if (ph < 1) {
            const float lx = x0 + px(14), ly = y0 + px(14), ls = px(28);
            dl->PushClipRect(P(lx + px(3), ly + px(3)), P(lx + ls - px(3), ly + ls - px(3)), true);
            const float bxp = lx - ls + ph * ls * 2.2f;
            ImVec2 band[4] = {P(bxp, ly + ls), P(bxp + ls, ly), P(bxp + ls + px(7), ly), P(bxp + px(7), ly + ls)};
            dl->AddConvexPolyFilled(band, 4, col(0xffffff, 0.25f));
            dl->PopClipRect();
        }
    }
    // подсветка выбранного раздела переезжает к новому пружиной; полоска слева на ходу вытягивается; в поиске гаснет
    float rvel = 0;
    const float rsel = spring(hkey("rail"), float(msec_), 3.4f, 0.72f, &rvel), rsel_a = anim(hkey("rail_a"), searching ? 0.f : 1.f, 16);
    if (rsel_a > 0.01f) {
        const float bx = x0 + px(10), by = y0 + px(62) + rsel * px(46), bs = px(36);
        const int gv = dl->VtxBuffer.Size;
        dl->AddRectFilled(P(R(bx), R(by)), P(R(bx + bs), R(by + bs)), col(A, 0.2f * rsel_a), px(10));
        grad_verts(dl, gv, by, by + bs, mix(A, 0xffffff, 0.12f), mix(A, 0x000000, 0.2f));
        dl->AddRect(P(R(bx) + 0.5f, R(by) + 0.5f), P(R(bx + bs) - 0.5f, R(by + bs) - 0.5f), col(A, 0.22f * rsel_a), px(10), 0, 1.0f);
        const float stretch = std::min(px(18), std::fabs(rvel) * px(5));
        dl->AddRectFilled(P(R(x0), R(by + px(10) - stretch / 2)), P(R(x0 + px(3)), R(by + px(26) + stretch / 2)), col(A, rsel_a), px(1.5f));
    }
    float tip_a[NSEC] = {};   // подписи разделов рисуем в самом конце — поверх карточек
    for (int k = 0; k < NSEC; ++k) {
        const float bx = x0 + px(10), by = y0 + px(62) + k * px(46), bs = px(36);
        const bool cur = k == msec_ && !searching;
        const bool hov = mouse_in(bx, by, bx + bs, by + bs);
        if (mouse_click(bx, by, bx + bs, by + bs)) {
            msec_ = k;
            mfocus_ = -1;
            mscroll_[0] = mscroll_[1] = 0;
            leave_search();
            cfg_dirty = false;   // смена раздела — не изменение настроек
        }
        const float hv = anim(hkey("rail_h", {}, uint64_t(k)), hov && !cur ? 1.f : 0.f, 18);
        if (hv > 0.01f) dl->AddRectFilled(P(R(bx), R(by)), P(R(bx + bs), R(by + bs)), col(0xffffff, 0.05f * hv), px(10));
        const float sel = std::clamp(1 - std::fabs(rsel - float(k)), 0.f, 1.f) * rsel_a;
        // значок на наведении чуть растёт, при нажатии — «проседает»
        const float sc = spring(hkey("rail_s", {}, uint64_t(k)), hov ? (mouse.down ? 0.92f : 1.12f) : 1.f, 4.f, 0.55f);
        const int iv = dl->VtxBuffer.Size;
        rail_icon(dl, k, bx + bs / 2, by + bs / 2, px(19), col(mix(mix(T_DESC, T_TXT_SOFT, hv), A_TXT, sel)));
        fx_verts(dl, iv, 1, 0, 0, sc, bx + bs / 2, by + bs / 2);
        tip_a[k] = anim(hkey("rail_tip", {}, uint64_t(k)), hov ? 1.f : 0.f, 16);
    }
    // где мы: своя игра / в гостях / нет игры — точка внизу колонки, подпись на наведении
    float st_tip_a = 0;
    std::string st_tip;
    {
        const float dcx = x0 + RAIL / 2, dcy = y1 - px(28);
        uint32_t c = T_TXT3;
        if (!snap.ready) {
            st_tip = "игра не найдена";
        } else if (snap.host) {
            c = C_FRIEND;
            st_tip = "своя игра — всё работает";
        } else {
            c = C_GOLD;
            st_tip = cfg_.b("client_mode") ? "в гостях — тренер только для себя" : "в гостях — тренер выключен";
        }
        const float ph = float(std::fmod(now_, 2.2) / 2.2);
        if (snap.ready) dl->AddCircle(P(dcx, dcy), px(3.5f) + px(7) * ease_out3(ph), col(c, 0.45f * (1 - ph)), 20, px(1.2f));
        dl->AddCircleFilled(P(dcx, dcy), px(3.5f), col(c), 14);
        st_tip_a = anim(hkey("st_tip"), mouse_in(dcx - px(14), dcy - px(14), dcx + px(14), dcy + px(14)) ? 1.f : 0.f, 16);
    }

    // ---- тело: модель (раздел или найденное) ----
    const auto cols = searching ? search_model(snap) : menu_model(snap, msec_, mtab_[msec_]);
    const int skey = searching ? 1000 : msec_ * 10 + mtab_[msec_];
    if (skey != msw_key_) {
        msw_key_ = skey;
        msw_t_ = now_;
    }
    auto card_in = [&](int idx) {   // 0..1: карточка idx въехала (у каждой следующей — задержка 40 мс)
        if (!motion_) return 1.f;
        const float sp = MOTION_SPEED[std::clamp(cfg_.i("menu_anim_speed"), 0, 2)];
        const float p = std::clamp((float(now_ - msw_t_) * sp - float(idx) * 0.04f) / 0.28f, 0.f, 1.f);
        return 1 - (1 - p) * (1 - p) * (1 - p);
    };

    // ---- шапка ----
    const float hx0 = x0 + RAIL, hcy = y0 + HEAD / 2;
    if (msec_ != msec_prev_) {   // сменили раздел — название и вкладки въезжают
        msec_prev_ = msec_;
        msec_t_ = now_;
    }
    const int head_v0 = dl->VtxBuffer.Size;
    if (msearch_on_) {
        text(dl, f_semi_, px(14), hx0 + px(16), hcy - px(9), T_TXT, 1, "Поиск");
        if (!msearch_.empty()) {
            int found = 0;
            for (const auto& c : cols)
                for (const auto& cd : c.cards)
                    for (const auto& r : cd.rows) found += r.focusable();
            const std::string cnt = found ? std::format("{} {}", found, plural(found, "совпадение", "совпадения", "совпадений"))
                                          : std::string("ничего");
            text(dl, f_reg_, px(11.5f), hx0 + px(16) + tw(f_semi_, px(14), "Поиск") + px(12), hcy - px(7.5f), T_DESC, 1, cnt);
        }
    } else {
        text(dl, f_semi_, px(14), hx0 + px(16), hcy - px(9), T_TXT, 1, SEC_NAMES[msec_]);
        const float tx = hx0 + px(16) + tw(f_semi_, px(14), SEC_NAMES[msec_]) + px(16);
        const auto& tabs = SEC_TABS[msec_];
        mtab_[msec_] = std::clamp(mtab_[msec_], 0, std::max(0, int(tabs.size()) - 1));
        if (!tabs.empty()) {
            float tw_all = px(6);
            for (const char* t : tabs) tw_all += tw(f_reg_, px(11.5f), t) + px(22) + px(2);
            const float th = px(32), ty = hcy - th / 2;
            dl->AddRectFilled(P(R(tx), R(ty)), P(R(tx + tw_all), R(ty + th)), col(T_SEG), px(12));
            dl->AddRect(P(R(tx) + 0.5f, R(ty) + 0.5f), P(R(tx + tw_all) - 0.5f, R(ty + th) - 0.5f), col(T_CARD_LINE), px(12), 0, 1.0f);
            // подложка выбранной вкладки переезжает к новой — и по месту, и по ширине
            std::vector<std::pair<float, float>> tb;   // от начала полосы: x и ширина вкладки
            for (float bx = px(3); const char* t : tabs) {
                const float bw = tw(f_reg_, px(11.5f), t) + px(22);
                tb.push_back({bx, bw});
                bx += bw + px(2);
            }
            const int ct = mtab_[msec_];
            const float ax = spring(hkey("tab_x", {}, uint64_t(msec_)), tb[ct].first, 3.6f, 0.7f);
            const float aw = spring(hkey("tab_w", {}, uint64_t(msec_)), tb[ct].second, 3.6f, 0.8f);
            const float bh = px(26), by = hcy - bh / 2;
            {
                const int gv = dl->VtxBuffer.Size;
                dl->AddRectFilled(P(R(tx + ax), R(by)), P(R(tx + ax + aw), R(by + bh)), col(A, 0.2f), px(9));
                grad_verts(dl, gv, by, by + bh, mix(A, 0xffffff, 0.15f), mix(A, 0x000000, 0.15f));
                dl->AddRect(P(R(tx + ax) + 0.5f, R(by) + 0.5f), P(R(tx + ax + aw) - 0.5f, R(by + bh) - 0.5f), col(A, 0.25f), px(9), 0, 1.0f);
            }
            for (int k = 0; k < int(tabs.size()); ++k) {
                const float bx = tx + tb[k].first, bw = tb[k].second;
                const bool hov = mouse_in(bx, by, bx + bw, by + bh);
                if (mouse_click(bx, by, bx + bw, by + bh)) {
                    mtab_[msec_] = k;
                    mfocus_ = -1;
                    mscroll_[0] = mscroll_[1] = 0;
                    cfg_dirty = false;
                }
                const float hv = anim(hkey("tab_h", tabs[k], uint64_t(msec_)), hov && k != ct ? 1.f : 0.f, 18);
                if (hv > 0.01f) dl->AddRectFilled(P(R(bx), R(by)), P(R(bx + bw), R(by + bh)), col(0xffffff, 0.04f * hv), px(9));
                const float sel = std::clamp(1 - std::fabs(ax - tb[k].first) / std::max(1.f, tb[k].second), 0.f, 1.f);
                text(dl, f_reg_, px(11.5f), bx + px(11), hcy - px(7.5f), mix(mix(T_TXT2, T_TXT, hv), A_TXT, sel), 1, tabs[k]);
            }
        }
    }
    {
        const float he = motion_ ? ease_out3(float(now_ - msec_t_) / 0.34f) : 1.f;
        if (he < 1) fx_verts(dl, head_v0, he, px(12) * (1 - he));
    }
    {   // справа: закрыть и поиск (fps — в подвале, чтобы не налезал на вкладки)
        const float cb = px(32), cx0 = x1 - px(12) - cb, cy0 = hcy - cb / 2;
        const bool hov = mouse_in(cx0, cy0, cx0 + cb, cy0 + cb);
        const float hv = anim(hkey("close"), hov ? 1.f : 0.f, 18);
        if (hv > 0.01f) dl->AddCircleFilled(P(cx0 + cb / 2, hcy), cb / 2, col(C_THREAT, 0.12f * hv), 24);
        {   // крестик на наведении поворачивается на четверть оборота и краснеет
            const float xs = px(5) * 1.41421f, an = float(PI / 4) + hv * float(PI / 2);
            const float ca = std::cos(an) * xs, sa = std::sin(an) * xs, ccx = cx0 + cb / 2;
            const ImU32 xc = col(mix(T_TXT2, mix(C_THREAT, 0xffffff, 0.35f), hv));
            dl->AddLine(P(ccx - ca, hcy - sa), P(ccx + ca, hcy + sa), xc, px(1.6f));
            dl->AddLine(P(ccx + sa, hcy - ca), P(ccx - sa, hcy + ca), xc, px(1.6f));
        }
        if (mouse_click(cx0, cy0, cx0 + cb, cy0 + cb)) {
            menu_open = false;
            cfg_dirty = false;
        }
        // поиск только там, где можно вводить текст (внутренний режим): иконка, активный — поле
        if (mouse.active || msearch_on_) {
            const float sx1 = cx0 - px(8);
            if (msearch_on_) {   // поле поиска; вкладки в это время скрыты — места достаточно
                const float sw = px(220), sh = px(30), sx0 = sx1 - sw, sy0 = hcy - sh / 2;
                dl->AddRectFilled(P(R(sx0), R(sy0)), P(R(sx1), R(sy0 + sh)), col(T_FIELD), px(10));
                dl->AddRect(P(R(sx0) + 0.5f, R(sy0) + 0.5f), P(R(sx1) - 0.5f, R(sy0 + sh) - 0.5f), col(mix(T_FIELD_LINE, A, 0.7f)), px(10), 0, 1.0f);
                icon(dl, Icon::Search, sx0 + px(16), hcy, px(12), A_TXT);
                const float tx0 = sx0 + px(30);
                const float qx = sx1 - px(14), q = px(3.5f);
                const bool qh = mouse_in(qx - px(10), sy0, sx1, sy0 + sh);
                dl->AddLine(P(qx - q, hcy - q), P(qx + q, hcy + q), col(qh ? T_TXT : T_DESC), px(1.4f));
                dl->AddLine(P(qx + q, hcy - q), P(qx - q, hcy + q), col(qh ? T_TXT : T_DESC), px(1.4f));
                if (mouse_click(qx - px(10), sy0, sx1, sy0 + sh)) {   // крестик — закрыть поиск
                    msearch_on_ = false;
                    msearch_.clear();
                    cfg_dirty = false;
                }
                const std::string shown = msearch_.empty() ? std::string() : fit(f_reg_, px(12), msearch_, sw - px(58));
                if (msearch_.empty())
                    text(dl, f_reg_, px(12), tx0, hcy - px(8), T_DESC, 1, "Что ищем?");
                else
                    text(dl, f_reg_, px(12), tx0, hcy - px(8), T_TXT, 1, shown);
                if (std::fmod(now_, 1.0) < 0.6) {   // каретка
                    const float kx = tx0 + tw(f_reg_, px(12), shown) + px(1);
                    dl->AddLine(P(R(kx) + 0.5f, hcy - px(7)), P(R(kx) + 0.5f, hcy + px(7)), col(A_TXT), 1.0f);
                }
            } else {   // иконка-кнопка лупы
                const float bx0 = sx1 - cb;
                const bool sh2 = mouse_in(bx0, cy0, bx0 + cb, cy0 + cb);
                if (sh2) dl->AddCircleFilled(P(bx0 + cb / 2, hcy), cb / 2, col(0xffffff, 0.05f), 24);
                icon(dl, Icon::Search, bx0 + cb / 2, hcy, px(12), sh2 ? T_TXT : T_DESC);
                if (mouse_click(bx0, cy0, bx0 + cb, cy0 + cb)) {
                    msearch_on_ = true;
                    mfocus_ = -1;
                    cfg_dirty = false;
                }
            }
        }
    }
    dl->AddLine(P(hx0, y0 + HEAD + 0.5f), P(x1, y0 + HEAD + 0.5f), col(T_LINE));
    // ---- перетаскивание: пустое место шапки и значок — ручка окна ----
    const bool head_drag_hov = mouse_in(x0 + RAIL, y0, x1, y0 + HEAD) || mouse_in(x0, y0, x0 + RAIL, y0 + px(56));
    if (mouse.click && head_drag_hov && !mdrag_) {   // вкладки и кнопки шапки нажатие уже забрали
        mdrag_ = true;
        mgrab_x_ = mouse.x - mdx_;
        mgrab_y_ = mouse.y - mdy_;
        mouse.click = false;
    }
    {   // «ручка» сверху по центру: светлеет и растёт, когда окно можно взять или его тащат
        const float gh = anim(hkey("grip"), (mdrag_ || head_drag_hov) ? 1.f : 0.f, 16);
        const float gw = px(34) + px(16) * gh, gx = (x0 + RAIL + x1) / 2;
        dl->AddRectFilled(P(R(gx - gw / 2), R(y0 + px(4))), P(R(gx + gw / 2), R(y0 + px(7))), col(mix(0x2a2d36, A, 0.85f * gh)), px(2));
    }

    // ---- подвал: клавиши; при захвате бинда и в поиске — подсказка слева ----
    {
        const float fy = y1 - FOOT, cy = fy + FOOT / 2;
        dl->AddLine(P(hx0, fy + 0.5f), P(x1, fy + 0.5f), col(T_LINE));
        std::string hint;
        if (!mbind_.empty())
            hint = "«" + bind_title(mbind_) + "»: нажми клавишу · Del — снять · Esc — отмена";
        else if (msearch_on_)
            hint = "Esc — закрыть поиск · ↑↓ — выбор · ←→ — изменить";
        if (!hint.empty())
            text(dl, f_reg_, px(10.5f), hx0 + px(16), cy - px(7), mbind_.empty() ? T_DESC : A_TXT, 1, hint);
        else {
            const std::string perf = std::format("{:.0f} fps · {:.1f} мс", fps, frame_ms);
            text(dl, f_mono_, px(10), hx0 + px(16), cy - px(6.5f), T_TXT3, 1, perf);
        }
        struct H {
            const char* k;
            const char* t;
        };
        const H hs[2] = {{"INS", "Меню"}, {"END", "Выгрузить"}};
        float w = 0;
        for (const auto& h : hs) w += tw(f_mono_, px(10), h.k) + px(5) + tw(f_reg_, px(10.5f), h.t) + px(14);
        float fx = x1 - px(14) - w + px(14);
        for (const auto& h : hs) {
            text(dl, f_mono_, px(10), fx, cy - px(6.5f), T_TXT_SOFT, 1, h.k);
            fx += tw(f_mono_, px(10), h.k) + px(5);
            text(dl, f_reg_, px(10.5f), fx, cy - px(7), T_DESC, 1, h.t);
            fx += tw(f_reg_, px(10.5f), h.t) + px(14);
        }
    }

    // ---- тело: две колонки карточек ----
    const float bx0 = x0 + RAIL + px(14), by0 = y0 + HEAD + px(14), bw = WW - RAIL - px(28), bh = WH - HEAD - FOOT - px(28);
    const float cw = (bw - px(14)) / 2;
    auto wrap = [&](ImFont* f, float sz, const std::string& s, float maxw) {
        std::vector<std::string> lines;
        std::string cur;
        size_t i = 0;
        while (i <= s.size()) {
            const size_t j = s.find(' ', i);
            const std::string word = s.substr(i, j == std::string::npos ? std::string::npos : j - i);
            const std::string cand = cur.empty() ? word : cur + " " + word;
            if (!cur.empty() && tw(f, sz, cand) > maxw) {
                lines.push_back(cur);
                cur = word;
            } else {
                cur = cand;
            }
            if (j == std::string::npos) break;
            i = j + 1;
        }
        if (!cur.empty()) lines.push_back(cur);
        return lines;
    };
    const float inner = cw - px(28);
    auto row_h = [&](const MRow& r) -> float {
        switch (r.t) {
        case MRow::Toggle: return r.desc.empty() ? px(32) : px(42);
        case MRow::Select: return px(60);
        case MRow::Slider: return px(52);
        case MRow::Seg: return r.title.empty() ? px(42) : px(62);
        case MRow::Swatches: return px(46);
        case MRow::Field: return px(60);
        case MRow::Count: return px(25);
        case MRow::Stat: return px(28);
        case MRow::Bar: return px(32);
        case MRow::Kbd: return px(30);
        case MRow::Note: return px(16) * float(wrap(f_reg_, px(11), r.title, inner).size()) + px(10);
        case MRow::Div: return px(13);
        case MRow::Button: return r.desc.empty() ? px(36) : px(44);
        case MRow::Bind: return px(32);
        }
        return px(30);
    };
    auto card_h = [&](const MCard& c) {
        float h = px(12) + px(20) + (c.sub.empty() ? 0 : px(16)) + px(8);
        for (const auto& r : c.rows) h += row_h(r);
        return h;
    };
    // кнопка-«пилюля» справа; возвращает true по нажатию
    auto pill_btn = [&](float bx1, float cy, const std::string& label, int kind, bool live, float& out_x0, uint64_t key) {
        const float w = tw(f_med_, px(11), label) + px(22), h = px(26), bx0 = bx1 - w, by = cy - h / 2;
        out_x0 = bx0;
        const bool hov = live && mouse_in(bx0, by, bx1, by + h);
        const float hv = anim(key ^ 0xB7700ull, hov ? 1.f : 0.f, 18);
        const float sc = spring(key ^ 0xB7701ull, hov && mouse.down ? 0.94f : 1.f, 5.f, 0.5f);   // нажали — «проседает»
        const int v0 = dl->VtxBuffer.Size;
        uint32_t fill = T_FIELD, tc = mix(T_TXT2, T_TXT, hv);
        float fa = 1;
        if (kind == 1) fill = A, fa = 0.18f + 0.14f * hv, tc = A_TXT;                                       // главная
        if (kind == 2) fill = C_THREAT, fa = 0.12f + 0.12f * hv, tc = mix(C_THREAT, 0xffffff, 0.35f);       // удалить
        dl->AddRectFilled(P(R(bx0), R(by)), P(R(bx1), R(by + h)), col(kind == 0 ? mix(T_FIELD, 0x20232b, hv) : fill, fa), px(8));
        if (kind == 1) grad_verts(dl, v0, by, by + h, mix(A, 0xffffff, 0.18f), mix(A, 0x000000, 0.1f));
        dl->AddRect(P(R(bx0) + 0.5f, R(by) + 0.5f), P(R(bx1) - 0.5f, R(by + h) - 0.5f),
                    kind == 0 ? col(mix(T_FIELD_LINE, 0x3d4250, hv)) : col(fill, 0.22f + 0.2f * hv), px(8), 0, 1.0f);
        text(dl, f_med_, px(11), bx0 + px(11), cy - px(7.5f), tc, 1, label);
        if (sc != 1) fx_verts(dl, v0, 1, 0, 0, sc, (bx0 + bx1) / 2, cy);
        return live && mouse_click(bx0, by, bx1, by + h);
    };
    // чип клавиши (бинд): bound — клавиша, capture — ждём нажатия, иначе «+ клавиша»
    auto bind_chip = [&](float bx1, float cy, int vk, bool capture, bool hint, const char* none, bool live, float& out_x0) -> bool {
        std::string t = capture ? std::string("нажми клавишу…") : vk ? vk_name(vk) : hint ? std::string(none) : std::string();
        if (t.empty()) {
            out_x0 = bx1;
            return false;
        }
        ImFont* f = vk && !capture ? f_mono_ : f_reg_;
        const float sz = vk && !capture ? px(10) : px(10.5f);
        const float w = tw(f, sz, t) + px(14), h = px(20), bx0 = bx1 - w, by = cy - h / 2;
        out_x0 = bx0;
        const bool hv = live && mouse_in(bx0, by, bx1, by + h);
        if (capture) {
            dl->AddRectFilled(P(R(bx0), R(by)), P(R(bx1), R(by + h)), col(A, 0.16f), px(6));
            dl->AddRect(P(R(bx0) + 0.5f, R(by) + 0.5f), P(R(bx1) - 0.5f, R(by + h) - 0.5f),
                        col(A, 0.55f + 0.45f * std::sin(float(now_) * 6.f)), px(6), 0, 1.0f);
        } else {
            dl->AddRectFilled(P(R(bx0), R(by)), P(R(bx1), R(by + h)), col(T_FIELD), px(6));
            dl->AddRect(P(R(bx0) + 0.5f, R(by) + 0.5f), P(R(bx1) - 0.5f, R(by + h) - 0.5f), col(hv ? 0x3a3e4b : T_CHIP_LINE), px(6), 0, 1.0f);
            if (vk) dl->AddLine(P(R(bx0) + px(3), R(by + h) - 1), P(R(bx1) - px(3), R(by + h) - 1), col(T_CHIP_LINE), 1.5f);
        }
        text(dl, f, sz, bx0 + px(7), cy - sz / 2 - px(1.5f), capture ? A_TXT : vk ? T_TXT : T_DESC, 1, t);
        return live && mouse_click(bx0, by, bx1, by + h);
    };
    // сквозная нумерация интерактивных строк: левая колонка, потом правая
    int nfocus = 0;
    for (const auto& c : cols)
        for (const auto& cd : c.cards)
            for (const auto& r : cd.rows) nfocus += r.focusable();
    if (mfocus_ >= nfocus) mfocus_ = nfocus - 1;

    int fidx = 0;
    for (int ci = 0; ci < 2; ++ci) {
        const MCol& col_ = cols[ci];
        const float cx0 = bx0 + ci * (cw + px(14)), cx1 = cx0 + cw;
        float by0c = by0, bhc = bh;   // где у колонки карточки (под превью — ниже него)
        int cidx = ci;                // номер карточки для очереди въезда
        if (col_.preview >= 0) {
            const float ph = col_.preview_h > 0 ? std::min(bh, px(col_.preview_h)) : bh;
            const int pv0 = dl->VtxBuffer.Size;
            menu_preview(dl, col_.preview, cx0, by0, cw, ph, snap);
            const float e = card_in(cidx++);
            fx_verts(dl, pv0, e, 0, px(14) * (1 - e));
            if (col_.preview_h <= 0) continue;
            by0c = by0 + ph + px(14);
            bhc = bh - ph - px(14);
        }
        float content = 0;
        for (const auto& cd : col_.cards) content += card_h(cd) + px(14);
        content = std::max(0.f, content - px(14));
        const float maxs = std::max(0.f, content - bhc);
        float& scroll = mscroll_[ci];
        if (mouse.wheel != 0 && mouse_in(cx0, by0c, cx1, by0c + bhc)) {
            scroll -= mouse.wheel * px(72) / s_;
            mscroll_t_[ci] = now_;
        }
        // клавиатура: прокрутить к строке под фокусом
        if (mfocus_kb_) {
            float yy = 0;
            int fi = fidx;
            for (const auto& cd : col_.cards) {
                yy += px(12) + px(20) + (cd.sub.empty() ? 0 : px(16));
                for (const auto& r : cd.rows) {
                    const float rh = row_h(r);
                    if (r.focusable()) {
                        if (fi == mfocus_) {
                            if (yy - scroll * s_ < 0) scroll = yy / s_ - 8;
                            if (yy + rh - scroll * s_ > bhc) scroll = (yy + rh - bhc) / s_ + 8;
                        }
                        ++fi;
                    }
                    yy += rh;
                }
                yy += px(8) + px(14);
            }
        }
        scroll = std::clamp(scroll, 0.f, maxs / s_);
        // видимая прокрутка догоняет цель плавно (ключ — свой у раздела: при смене раздела не едет)
        const float sv = anim(hkey("scroll", {}, uint64_t(skey) * 2 + uint64_t(ci)), scroll, 16);
        mscroll_vis_[ci] = sv;
        dl->PushClipRect(P(cx0 - px(2), by0c), P(cx1 + px(6), by0c + bhc), true);
        // подсветка строки под фокусом скользит от строки к строке (цель — с прошлого кадра);
        // появилась заново — сразу на месте, без полёта через пол-колонки
        const uint64_t hk_y = hkey("hl_y", {}, uint64_t(ci)), hk_h = hkey("hl_h", {}, uint64_t(ci));
        const float hl_a = anim(hkey("hl_a", {}, uint64_t(ci)), mhl_on_[ci] ? 1.f : 0.f, 18);
        if (hl_a < 0.05f) {
            spring_[hk_y] = {mhl_y_[ci], 0.f};
            spring_[hk_h] = {mhl_h_[ci], 0.f};
        }
        const float hl_y = spring(hk_y, mhl_y_[ci], 5.5f, 0.85f), hl_h = spring(hk_h, mhl_h_[ci], 5.5f, 0.9f);
        bool hl_seen = false;
        float y = by0c - sv * s_;
        for (const auto& cd : col_.cards) {
            const float ch = card_h(cd);
            const bool vis = y + ch >= by0c && y <= by0c + bhc;
            const int cv0 = dl->VtxBuffer.Size;
            const uint64_t ckey = hkey(cd.title, {}, uint64_t(skey) * 2 + uint64_t(ci));
            // карточка под мышью чуть светлеет, кромка уходит в акцент
            const float chov = anim(ckey, mouse_in(cx0, std::max(y, by0c), cx1, std::min(y + ch, by0c + bhc)) ? 1.f : 0.f, 14);
            if (vis) {
                const int gv = dl->VtxBuffer.Size;
                dl->AddRectFilled(P(R(cx0), R(y)), P(R(cx1), R(y + ch)), col(T_CARD), px(14));
                grad_verts(dl, gv, y, y + std::min(ch, px(160)), mix(0x16181f, 0x1a1c24, chov), mix(T_CARD, 0x15171d, chov));
                dl->AddRect(P(R(cx0) + 0.5f, R(y) + 0.5f), P(R(cx1) - 0.5f, R(y + ch) - 0.5f),
                            col(mix(T_CARD_LINE, mix(0x353948, A, 0.35f), chov)), px(14), 0, 1.0f);
                dl->AddLine(P(R(cx0 + px(14)), R(y) + 1.5f), P(R(cx1 - px(14)), R(y) + 1.5f), col(0xffffff, 0.035f + 0.03f * chov), 1.0f);
                text(dl, f_semi_, px(12), cx0 + px(14), y + px(12), T_TXT, 1, fit(f_semi_, px(12), cd.title, inner));
                if (!cd.sub.empty()) text(dl, f_reg_, px(10.5f), cx0 + px(14), y + px(30), T_DESC, 1, fit(f_reg_, px(10.5f), cd.sub, inner));
                // скользящая подсветка — внутри той карточки, где сейчас её середина
                const float hc = hl_y + hl_h / 2;
                if (hl_a > 0.01f && hc >= y && hc <= y + ch) {
                    const float a0 = std::max(hl_y + px(1), y + px(3)), a1 = std::min(hl_y + hl_h - px(1), y + ch - px(3));
                    if (a1 > a0) {
                        dl->AddRectFilled(P(R(cx0 + px(8)), R(a0)), P(R(cx1 - px(8)), R(a1)), col(A, 0.075f * hl_a), px(8));
                        dl->AddRectFilled(P(R(cx0 + px(8)), R(a0 + px(6))), P(R(cx0 + px(10)), R(a1 - px(6))), col(A, 0.7f * hl_a), px(1));
                    }
                }
            }
            float ry = y + px(12) + px(20) + (cd.sub.empty() ? 0 : px(16));
            const float l = cx0 + px(14), r = cx1 - px(14);
            for (const auto& row : cd.rows) {
                const float rh = row_h(row);
                const bool inview = ry + rh > by0c && ry < by0c + bhc && mouse_in(cx0, by0c, cx1, by0c + bhc);
                int my = -1;
                if (row.focusable()) {
                    my = fidx++;
                    if (inview && moved && mouse_in(l - px(6), ry, r + px(6), ry + rh)) {
                        mfocus_ = my;
                        mfocus_kb_ = false;
                    }
                }
                const bool foc = my >= 0 && my == mfocus_;
                if (ry + rh < by0c - px(2) || ry > by0c + bhc) {   // за пределами видимого — не рисуем
                    ry += rh;
                    continue;
                }
                const bool rowhov = inview && mouse_in(l - px(6), ry, r + px(6), ry + rh);
                const uint64_t rkey = hkey(row.title, row.bind, ckey);
                if (foc) {   // цель скользящей подсветки на следующий кадр
                    mhl_y_[ci] = ry, mhl_h_[ci] = rh;
                    hl_seen = true;
                }
                if (auto rp = rip_.find(rkey); rp != rip_.end()) {   // «рябь» от нажатия расходится по строке
                    const float age = float(now_ - rp->second.t) / 0.55f;
                    if (age >= 1 || age < 0 || !motion_) {
                        rip_.erase(rp);
                    } else {
                        dl->PushClipRect(P(l - px(6), ry + px(1)), P(r + px(6), ry + rh - px(1)), true);
                        dl->AddCircleFilled(P(rp->second.x, rp->second.y), (r - l + px(12)) * ease_out3(age), col(A, 0.13f * (1 - age)), 48);
                        dl->PopClipRect();
                    }
                }
                const float cy = ry + rh / 2;
                switch (row.t) {
                case MRow::Toggle: {
                    const float sw_w = px(34), sw_h = px(20), sx = r - sw_w, sy = cy - sw_h / 2;
                    float right = sx - px(10);
                    if (row.sw) {
                        const float q = px(12), qx = sx - px(14) - q;
                        dl->AddRectFilled(P(R(qx - px(3)), R(cy - q / 2 - px(3))), P(R(qx + q + px(3)), R(cy + q / 2 + px(3))), col(T_CARD), px(6));
                        dl->AddRect(P(R(qx - px(3)) + 0.5f, R(cy - q / 2 - px(3)) + 0.5f), P(R(qx + q + px(3)) - 0.5f, R(cy + q / 2 + px(3)) - 0.5f),
                                    col(0x2e313b), px(6), 0, 1.0f);
                        dl->AddRectFilled(P(R(qx), R(cy - q / 2)), P(R(qx + q), R(cy + q / 2)), col(pal(row.sw)), px(4));
                        right = qx - px(3) - px(8);
                    }
                    // чип бинда: клавиша, а на наведении — «+ клавиша»
                    if (!row.bind.empty()) {
                        float bx0c = right;
                        const bool cap = mbind_ == row.bind;
                        if (bind_chip(right, cy, bind_of(row.bind), cap, rowhov || foc, "+ клавиша", inview, bx0c)) {
                            mbind_ = cap ? std::string() : row.bind;
                            cfg_dirty = false;
                        }
                        if (bx0c < right) right = bx0c - px(8);
                    }
                    if (inview && mouse_click(l - px(6), ry, r + px(6), ry + rh)) {
                        rip_[rkey] = {now_, mouse.x, mouse.y};
                        row.act(1);
                    }
                    const float tmax = right - l - px(4);
                    if (row.desc.empty()) {
                        text(dl, f_reg_, px(12), l, cy - px(8), T_TXT, 1, fit(f_reg_, px(12), row.title, tmax));
                    } else {
                        text(dl, f_reg_, px(12), l, ry + px(5), T_TXT, 1, fit(f_reg_, px(12), row.title, tmax));
                        text(dl, f_reg_, px(10.5f), l, ry + px(22), T_DESC, 1, fit(f_reg_, px(10.5f), row.desc, tmax));
                    }
                    // переключатель: ручка едет пружиной и на ходу вытягивается, дорожка перетекает в акцент,
                    // во включённой ручке проявляется галочка
                    float tvel = 0;
                    const float tsp = spring(rkey, row.on ? 1.f : 0.f, 3.6f, 0.58f, &tvel);
                    const float tg = std::clamp(tsp, 0.f, 1.f);
                    const float th = anim(rkey ^ 0x7091ull, rowhov ? 1.f : 0.f, 16);
                    if (tg > 0.01f)
                        dl->AddRectFilled(P(R(sx) - px(2), R(sy) - px(2)), P(R(sx + sw_w) + px(2), R(sy + sw_h) + px(2)),
                                          col(A, (0.1f + 0.06f * th) * tg), sw_h / 2 + px(2));
                    {
                        const int gv = dl->VtxBuffer.Size;
                        dl->AddRectFilled(P(R(sx), R(sy)), P(R(sx + sw_w), R(sy + sw_h)), col(mix(mix(T_TRACK, 0x30343f, th), A, tg)), sw_h / 2);
                        if (tg > 0.01f)
                            grad_verts(dl, gv, sy, sy + sw_h, mix(mix(T_TRACK, 0x30343f, th), mix(A, 0xffffff, 0.14f), tg),
                                       mix(mix(T_TRACK, 0x2a2d36, th), mix(A, 0x000000, 0.1f), tg));
                    }
                    const float kr = px(7), stretch = std::min(px(6), std::fabs(tvel) * px(1.3f));
                    const float kx = sx + px(3) + kr + (sw_w - px(6) - 2 * kr) * std::clamp(tsp, -0.06f, 1.06f);
                    dl->AddRectFilled(P(kx - kr - stretch / 2, cy - kr + px(1)), P(kx + kr + stretch / 2, cy + kr + px(1)), col(0x000000, 0.22f), kr);
                    dl->AddRectFilled(P(kx - kr - stretch / 2, cy - kr), P(kx + kr + stretch / 2, cy + kr), col(mix(T_KNOB_OFF, T_KNOB_ON, tg)), kr);
                    if (tg > 0.3f) {   // галочка
                        const float q = kr * 0.42f, ga = (tg - 0.3f) / 0.7f;
                        const ImVec2 ck[3] = {P(kx - q, cy + q * 0.05f), P(kx - q * 0.25f, cy + q * 0.75f), P(kx + q * 1.05f, cy - q * 0.7f)};
                        dl->AddPolyline(ck, 3, col(A_TXT, ga), 0, px(1.5f));
                    }
                    break;
                }
                case MRow::Select: {
                    text(dl, f_reg_, px(12), l, ry + px(5), T_TXT, 1, row.title);
                    const float fx0 = l, fy0 = ry + px(24), fx1 = std::min(r, l + px(240)), fy1 = fy0 + px(30);
                    if (inview && mouse_click(fx0, fy0, fx0 + (fx1 - fx0) * 0.3f, fy1)) row.act(-1);
                    if (inview && mouse_click(fx0, fy0, fx1, fy1)) row.act(1);
                    dl->AddRectFilled(P(R(fx0), R(fy0)), P(R(fx1), R(fy1)), col(T_FIELD), px(8));
                    dl->AddRect(P(R(fx0) + 0.5f, R(fy0) + 0.5f), P(R(fx1) - 0.5f, R(fy1) - 0.5f), col(foc ? mix(T_FIELD_LINE, A, 0.6f) : T_FIELD_LINE), px(8), 0, 1.0f);
                    text(dl, f_reg_, px(12), fx0 + px(12), (fy0 + fy1) / 2 - px(8), T_TXT, 1, row.value);
                    const float ax = fx1 - px(14), ay = (fy0 + fy1) / 2;
                    chevron(dl, ax - px(14), ay, -1, 0, px(3.5f), col(T_DESC), px(1.5f));
                    chevron(dl, ax, ay, 1, 0, px(3.5f), col(T_DESC), px(1.5f));
                    break;
                }
                case MRow::Slider: {
                    text(dl, f_reg_, px(12), l, ry + px(6), T_TXT, 1, row.title);
                    const float ty0 = ry + px(30), kr = px(7);
                    const float t0 = l + kr, t1 = r - kr;
                    if (inview && mouse.down && mouse_in(l - px(4), ty0 - px(8), r + px(4), ty0 + px(16)) && row.n > 1) {
                        const int st = std::clamp(int(std::lround((mouse.x - t0) / (t1 - t0) * (row.n - 1))), 0, row.n - 1);
                        if (st != row.cur) {
                            row.set(st);
                            cfg_dirty = true;
                        }
                        mouse.click = false;
                    }
                    const float frac = row.n > 1 ? float(row.cur) / float(row.n - 1) : 0;
                    // ручка доезжает до шага пружиной (с лёгким перелётом), значение вспыхивает акцентом
                    const float fa = spring(rkey, frac, 3.8f, 0.7f), kx = t0 + (t1 - t0) * std::clamp(fa, -0.02f, 1.02f);
                    const float flash = std::clamp(std::fabs(fa - frac) * float(std::max(1, row.n - 1)) * 1.5f, 0.f, 1.f);
                    text(dl, f_mono_, px(11), r - tw(f_mono_, px(11), row.value), ry + px(7), mix(T_TXT, A_TXT, flash), 1, row.value);
                    const bool grab = inview && mouse_in(l - px(4), ty0 - px(8), r + px(4), ty0 + px(16));
                    const float kh = anim(rkey ^ 0x5117ull, grab ? 1.f : 0.f, 18);
                    dl->AddRectFilled(P(R(l), R(ty0 + px(5))), P(R(r), R(ty0 + px(9))), col(T_TRACK), px(2));
                    {
                        const int gv = dl->VtxBuffer.Size;
                        dl->AddRectFilled(P(R(l), R(ty0 + px(5))), P(R(kx), R(ty0 + px(9))), col(A), px(2));
                        grad_verts(dl, gv, l, std::max(l + 1, kx), mix(A, 0x000000, 0.25f), mix(A, 0xffffff, 0.15f), true);
                    }
                    for (int k = 0; k < row.n; ++k) {   // засечки шагов
                        const float st = row.n > 1 ? float(k) / float(row.n - 1) : 0, sx = t0 + (t1 - t0) * st;
                        if (std::fabs(sx - kx) > px(4))
                            dl->AddCircleFilled(P(sx, ty0 + px(7)), px(1.6f), col(st <= fa + 1e-3f ? A_TXT : 0x3a3e4b), 8);
                    }
                    if (kh > 0.01f) dl->AddCircleFilled(P(kx, ty0 + px(7)), kr * (1.f + 0.9f * kh), col(A, 0.16f * kh), 24);   // ореол
                    dl->AddCircleFilled(P(kx, ty0 + px(8.5f)), kr, col(0x000000, 0.3f), 20);
                    dl->AddCircleFilled(P(kx, ty0 + px(7)), kr * (1.f + 0.12f * kh), col(0xf2f3f7), 20);
                    dl->AddCircleFilled(P(kx, ty0 + px(7)), px(2.2f) * kh, col(A), 12);   // на наведении — точка акцента в ручке
                    break;
                }
                case MRow::Seg: {
                    float sy0 = ry + px(5);
                    if (!row.title.empty()) {
                        text(dl, f_reg_, px(12), l, ry + px(5), T_TXT, 1, row.title);
                        sy0 = ry + px(25);
                    }
                    const float sh = px(32), ow = (r - l - px(6) - (row.n - 1) * px(2)) / std::max(1, row.n);
                    dl->AddRectFilled(P(R(l), R(sy0)), P(R(r), R(sy0 + sh)), col(T_FIELD), px(10));
                    dl->AddRect(P(R(l) + 0.5f, R(sy0) + 0.5f), P(R(r) - 0.5f, R(sy0 + sh) - 0.5f), col(T_CARD_LINE), px(10), 0, 1.0f);
                    if (row.cur >= 0) {   // выбранный вариант: подложка переезжает пружиной
                        const float si = spring(rkey, float(row.cur), 3.6f, 0.72f), hx = l + px(3) + si * (ow + px(2));
                        const int gv = dl->VtxBuffer.Size;
                        dl->AddRectFilled(P(R(hx), R(sy0 + px(3))), P(R(hx + ow), R(sy0 + sh - px(3))), col(A, 0.2f), px(8));
                        grad_verts(dl, gv, sy0, sy0 + sh, mix(A, 0xffffff, 0.15f), mix(A, 0x000000, 0.15f));
                        dl->AddRect(P(R(hx) + 0.5f, R(sy0 + px(3)) + 0.5f), P(R(hx + ow) - 0.5f, R(sy0 + sh - px(3)) - 0.5f), col(A, 0.25f), px(8), 0, 1.0f);
                    }
                    for (int k = 0; k < row.n; ++k) {
                        const float ox = l + px(3) + k * (ow + px(2)), oy = sy0 + px(3), oh = sh - px(6);
                        const bool sel = k == row.cur, hov = mouse_in(ox, oy, ox + ow, oy + oh);
                        if (inview && mouse_click(ox, oy, ox + ow, oy + oh)) {
                            rip_[rkey] = {now_, mouse.x, mouse.y};
                            row.set(k);
                        }
                        const std::string t = cap_first(row.opts[k]);
                        const std::string f = fit(f_reg_, px(11), t, ow - px(8));
                        text(dl, f_reg_, px(11), ox + ow / 2 - tw(f_reg_, px(11), f) / 2, oy + oh / 2 - px(7.5f),
                             sel ? A_TXT : hov ? T_TXT : T_TXT2, 1, f);
                    }
                    break;
                }
                case MRow::Swatches: {
                    const float s = px(28);
                    {   // рамка выбранного цвета переезжает пружиной
                        const float si = spring(rkey, float(row.cur), 3.4f, 0.65f), rx = l + si * (s + px(10)), ry0 = cy - s / 2;
                        dl->AddRect(P(R(rx - px(4)), R(ry0 - px(4))), P(R(rx + s + px(4)), R(ry0 + s + px(4))),
                                    col(ACCENTS[std::clamp(row.cur, 0, 6)]), px(12), 0, px(2));
                    }
                    for (int k = 0; k < 7; ++k) {
                        const float sx = l + k * (s + px(10)), sy = cy - s / 2;
                        const bool hov = inview && mouse_in(sx, sy, sx + s, sy + s);
                        if (inview && mouse_click(sx, sy, sx + s, sy + s)) row.set(k);
                        const float sc = spring(rkey + uint64_t(k + 1) * 0x51ull, hov ? (mouse.down ? 0.9f : 1.1f) : 1.f, 4.f, 0.5f);
                        const int v0 = dl->VtxBuffer.Size;
                        dl->AddRectFilled(P(R(sx), R(sy)), P(R(sx + s), R(sy + s)), col(ACCENTS[k]), px(9));
                        grad_verts(dl, v0, sy, sy + s, mix(ACCENTS[k], 0xffffff, 0.18f), mix(ACCENTS[k], 0x000000, 0.12f));
                        if (k == row.cur) {
                            ImVec2 ck[3] = {P(sx + s * 0.28f, sy + s * 0.52f), P(sx + s * 0.44f, sy + s * 0.68f), P(sx + s * 0.74f, sy + s * 0.34f)};
                            dl->AddPolyline(ck, 3, col(T_WIN), 0, px(2.4f));
                        }
                        if (sc != 1) fx_verts(dl, v0, 1, 0, 0, sc, sx + s / 2, sy + s / 2);
                    }
                    break;
                }
                case MRow::Field: {
                    text(dl, f_reg_, px(12), l, ry + px(5), T_TXT, 1, row.title);
                    const float fy0 = ry + px(24), fy1 = fy0 + px(30);
                    if (inview && mouse_click(l, fy0, l + (r - l) * 0.3f, fy1)) row.act(-1);
                    if (inview && mouse_click(l, fy0, r, fy1)) row.act(1);
                    dl->AddRectFilled(P(R(l), R(fy0)), P(R(r), R(fy1)), col(T_FIELD), px(8));
                    dl->AddRect(P(R(l) + 0.5f, R(fy0) + 0.5f), P(R(r) - 0.5f, R(fy1) - 0.5f), col(foc ? mix(T_FIELD_LINE, A, 0.6f) : T_FIELD_LINE), px(8), 0, 1.0f);
                    const float fc = (fy0 + fy1) / 2;
                    icon(dl, Icon::Search, l + px(16), fc, px(12), C_SEARCH);
                    text(dl, f_semi_, px(12), l + px(30), fc - px(8), fl_.search.empty() ? T_TXT3 : C_SEARCH, 1, row.value);
                    if (!row.meta.empty()) text(dl, f_reg_, px(10.5f), r - px(34) - tw(f_reg_, px(10.5f), row.meta), fc - px(7), T_DESC, 1, row.meta);
                    chevron(dl, r - px(14), fc, 1, 0, px(3.5f), col(T_DESC), px(1.5f));
                    break;
                }
                case MRow::Count: break;
                case MRow::Stat: {
                    const bool num = row.value.find_first_of("0123456789") != std::string::npos;
                    ImFont* vf = num ? f_mono_ : f_med_;
                    const float vw = tw(vf, px(12), row.value);
                    text(dl, f_reg_, px(12), l, cy - px(8), T_TXT_SOFT, 1, fit(f_reg_, px(12), row.title, r - l - vw - px(12)));
                    text(dl, vf, px(12), r - vw, cy - px(8), row.sw, 1, row.value);
                    break;
                }
                case MRow::Bar: {
                    text(dl, f_reg_, px(11.5f), l, ry + px(5), T_TXT_SOFT, 1, row.title);
                    text(dl, f_mono_, px(10.5f), r - tw(f_mono_, px(10.5f), row.value), ry + px(6), row.sw, 1, row.value);
                    const float by = ry + px(23);
                    dl->AddRectFilled(P(R(l), R(by)), P(R(r), R(by + px(3))), col(T_BAR), px(1.5f));
                    const float fx = l + (r - l) * std::clamp(anim(rkey, row.frac, 10), 0.f, 1.f);   // полоска доезжает
                    if (fx > l + 1) {
                        const int gv = dl->VtxBuffer.Size;
                        dl->AddRectFilled(P(R(l), R(by)), P(R(fx), R(by + px(3))), col(row.sw), px(1.5f));
                        grad_verts(dl, gv, l, fx, mix(row.sw, 0x000000, 0.3f), row.sw, true);
                        // блик пробегает по полоске раз в 3 с
                        const float ph = float(std::fmod(now_ + double(rkey % 997) * 0.01, 3.0) / 1.2);
                        if (ph < 1) {
                            const float gx = l + (fx - l) * ph, gw = px(18);
                            dl->PushClipRect(P(l, by - 1), P(fx, by + px(3) + 1), true);
                            dl->AddRectFilledMultiColor(P(gx - gw, by), P(gx, by + px(3)), col(0xffffff, 0), col(0xffffff, 0.35f),
                                                        col(0xffffff, 0.35f), col(0xffffff, 0));
                            dl->AddRectFilledMultiColor(P(gx, by), P(gx + gw, by + px(3)), col(0xffffff, 0.35f), col(0xffffff, 0),
                                                        col(0xffffff, 0), col(0xffffff, 0.35f));
                            dl->PopClipRect();
                        }
                    }
                    break;
                }
                case MRow::Kbd: {
                    float kx = l;
                    kbd(dl, kx, cy, row.value.c_str());
                    text(dl, f_reg_, px(12), std::max(kx + px(12), l + px(92)), cy - px(8), T_TXT_SOFT, 1, row.title);
                    break;
                }
                case MRow::Note: {
                    float yy = ry + px(4);
                    for (const auto& ln : wrap(f_reg_, px(11), row.title, inner)) {
                        text(dl, f_reg_, px(11), l, yy, T_TXT2, 1, ln);
                        yy += px(16);
                    }
                    break;
                }
                case MRow::Div:
                    dl->AddLine(P(l, R(cy) + 0.5f), P(r, R(cy) + 0.5f), col(T_BAR));
                    break;
                case MRow::Button: {
                    float bx1 = r;
                    for (int k = int(row.btns.size()) - 1; k >= 0; --k) {
                        const auto& [label, fn] = row.btns[k];
                        const int kind = label == "Удалить" ? 2 : k == 0 ? 1 : 0;
                        float bx0b = bx1;
                        if (pill_btn(bx1, cy, label, kind, inview, bx0b, rkey + uint64_t(k) * 0x9E37ull)) {
                            rip_[rkey] = {now_, mouse.x, mouse.y};
                            fn();
                        }
                        bx1 = bx0b - px(6);
                    }
                    const float tmax = bx1 - l - px(4);
                    if (row.desc.empty()) {
                        text(dl, f_reg_, px(12), l, cy - px(8), T_TXT, 1, fit(f_reg_, px(12), row.title, tmax));
                    } else {
                        text(dl, f_reg_, px(12), l, ry + px(6), T_TXT, 1, fit(f_reg_, px(12), row.title, tmax));
                        text(dl, f_reg_, px(10.5f), l, ry + px(23), T_DESC, 1, fit(f_reg_, px(10.5f), row.desc, tmax));
                    }
                    break;
                }
                case MRow::Bind: {
                    const bool cap = mbind_ == row.bind;
                    const int vk = bind_of(row.bind);
                    float bx0b = r;
                    const bool chip_click = bind_chip(r, cy, vk, cap, true, "нет", inview, bx0b);
                    bool cleared = false;
                    if (vk && !cap && (rowhov || foc)) {   // крестик — снять клавишу
                        const float qx = bx0b - px(14), q = px(3.5f);
                        const bool qh = mouse_in(qx - px(9), cy - px(10), qx + px(9), cy + px(10));
                        dl->AddLine(P(qx - q, cy - q), P(qx + q, cy + q), col(qh ? C_THREAT : T_DESC), px(1.4f));
                        dl->AddLine(P(qx + q, cy - q), P(qx - q, cy + q), col(qh ? C_THREAT : T_DESC), px(1.4f));
                        if (inview && mouse_click(qx - px(9), cy - px(10), qx + px(9), cy + px(10))) {
                            set_bind(cfg_, row.bind, 0);
                            cleared = true;
                        }
                    }
                    if (!cleared && (chip_click || (inview && mouse_click(l - px(6), ry, r + px(6), ry + rh)))) {
                        mbind_ = cap ? std::string() : row.bind;
                        cfg_dirty = false;
                    }
                    text(dl, f_reg_, px(12), l, cy - px(8), cap ? A_TXT : T_TXT, 1, fit(f_reg_, px(12), row.title, bx0b - l - px(30)));
                    break;
                }
                }
                ry += rh;
            }
            const float e = card_in(cidx++);   // въезд карточки после смены раздела: снизу, чуть увеличиваясь
            if (e < 1) fx_verts(dl, cv0, e, 0, px(16) * (1 - e), 0.97f + 0.03f * e, (cx0 + cx1) / 2, y + ch / 2);
            y += ch + px(14);
        }
        dl->PopClipRect();
        mhl_on_[ci] = hl_seen;
        if (maxs > 0) {   // полоса прокрутки: тонкая, ярче и шире, пока над колонкой или крутят
            const bool act = mouse_in(cx0, by0c, cx1 + px(8), by0c + bhc) || now_ - mscroll_t_[ci] < 0.9;
            const float sa = anim(hkey("sb", {}, uint64_t(ci)), act ? 1.f : 0.f, 10);
            const float th = std::max(px(30), bhc * bhc / (content));
            const float ty = by0c + (bhc - th) * std::clamp(sv * s_ / maxs, 0.f, 1.f);
            const float sw = px(3) + px(1.5f) * sa;
            dl->AddRectFilled(P(cx1 + px(4.5f) - sw / 2, ty), P(cx1 + px(4.5f) + sw / 2, ty + th), col(mix(0xffffff, A, 0.4f * sa), 0.1f + 0.16f * sa), px(2));
        }
    }
    mfocus_kb_ = false;
    for (int k = 0; k < NSEC; ++k) {   // подпись раздела рядом с иконкой — выплывает при наведении
        if (tip_a[k] < 0.01f) continue;
        const int v0 = dl->VtxBuffer.Size;
        const float bx = x0 + px(10), by = y0 + px(62) + k * px(46), bs = px(36);
        const char* nm = SEC_NAMES[k];
        const float tw0 = tw(f_med_, px(11), nm) + px(16), th = px(24), tx = bx + bs + px(10), ty = by + bs / 2 - th / 2;
        dl->AddRectFilled(P(R(tx), R(ty)), P(R(tx + tw0), R(ty + th)), col(T_CARD), px(7));
        dl->AddRect(P(R(tx) + 0.5f, R(ty) + 0.5f), P(R(tx + tw0) - 0.5f, R(ty + th) - 0.5f), col(T_CARD_LINE), px(7), 0, 1.0f);
        text(dl, f_med_, px(11), tx + px(8), ty + th / 2 - px(7), T_TXT, 1, nm);
        fx_verts(dl, v0, tip_a[k], -px(6) * (1 - tip_a[k]));
    }
    if (st_tip_a > 0.01f) {   // подпись к точке «где мы»
        const int v0 = dl->VtxBuffer.Size;
        const float tw0 = tw(f_med_, px(11), st_tip) + px(16), th = px(24), tx = x0 + RAIL - px(8), ty = y1 - px(28) - th / 2;
        dl->AddRectFilled(P(R(tx), R(ty)), P(R(tx + tw0), R(ty + th)), col(T_CARD), px(7));
        dl->AddRect(P(R(tx) + 0.5f, R(ty) + 0.5f), P(R(tx + tw0) - 0.5f, R(ty + th) - 0.5f), col(T_CARD_LINE), px(7), 0, 1.0f);
        text(dl, f_med_, px(11), tx + px(8), ty + th / 2 - px(7), T_TXT, 1, st_tip);
        fx_verts(dl, v0, st_tip_a, -px(6) * (1 - st_tip_a));
    }
    // появление и исчезновение всего окна: прозрачность, лёгкое увеличение и подъём
    if (ap < 0.999f) {
        const float sc = 0.965f + 0.035f * ap, cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, dy = px(12) * (1 - ap);
        fx_verts(dl, vtx0, ap, 0, dy, sc, cx, cy);
        for (int i = cmd0; i < dl->CmdBuffer.Size; ++i) {   // обрезка колонок — вместе с окном
            ImVec4& c = dl->CmdBuffer.Data[i].ClipRect;
            if (c.z - c.x >= W_ - 1 && c.w - c.y >= H_ - 1) continue;   // экран целиком — не трогаем
            c = ImVec4(cx + (c.x - cx) * sc, cy + (c.y - cy) * sc + dy, cx + (c.z - cx) * sc, cy + (c.w - cy) * sc + dy);
        }
    }
    mcur_move_ = menu_open && (mdrag_ || head_drag_hov);
    if (menu_open) draw_cursor(dl);
    s_ = saved;
}

// ============================== клавиши ==============================
Ui::Keys Ui::poll_keys(double now, bool active, const Snapshot& snap) {
    Keys out;
    auto pressed = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    auto edge = [&](int vk) {
        const bool d = pressed(vk);
        const bool fire = d && !keys_[vk];
        keys_[vk] = d;
        return fire && active;
    };

    // ---- захват клавиши для бинда ----
    if (!mbind_.empty()) {
        if (!menu_open || !active) {
            mbind_.clear();
        } else if (g_bind_seen != mbind_) {   // первый кадр: запомнить, что уже зажато (Enter, кнопка мыши)
            for (int vk = 1; vk < 255; ++vk) g_bprev[vk] = pressed(vk);
            g_bind_seen = mbind_;
            return out;
        } else {
            int got = 0;
            for (int vk = 1; vk < 255; ++vk) {
                const bool d = pressed(vk);
                const bool fire = d && !g_bprev[vk];
                g_bprev[vk] = d;
                if (!fire || got) continue;
                if (vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_CANCEL) continue;
                if ((vk >= VK_SHIFT && vk <= VK_MENU) || (vk >= VK_LSHIFT && vk <= VK_RMENU) || vk == VK_LWIN || vk == VK_RWIN ||
                    vk == VK_APPS)
                    continue;   // модификаторы сами по себе не биндим
                got = vk;
            }
            if (!got) return out;
            static const int RESERVED[] = {VK_INSERT, VK_END, VK_F10, VK_RETURN, VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_PRIOR, VK_NEXT};
            if (got == VK_ESCAPE) {
                // отмена
            } else if (got == VK_BACK || got == VK_DELETE) {
                set_bind(cfg_, mbind_, 0);
                out.changed = true;
            } else if (std::find(std::begin(RESERVED), std::end(RESERVED), got) != std::end(RESERVED)) {
                toast_local = vk_name(got) + " занята меню — выбери другую";
                toast_local_t = now;
                return out;   // ждём дальше
            } else {
                set_bind(cfg_, mbind_, got);
                keys_[got] = true;   // это нажатие — не срабатывание бинда
                out.changed = true;
            }
            keys_[got] = true;
            mbind_.clear();
            g_bind_seen.clear();
            return out;
        }
    }
    g_bind_seen.clear();

    if (edge(VK_END)) out.quit = true;
    if (edge(VK_INSERT)) menu_open = !menu_open;   // как в привычных меню
    if (edge(VK_F10)) menu_open = !menu_open;
    if (!menu_open) {
        msearch_on_ = false;
        msearch_.clear();
    }
    const bool ctrl = pressed(VK_CONTROL);
    {   // Ctrl+F — поиск по меню (только где есть ввод текста: внутри игры)
        const bool fd = pressed('F');
        if (menu_open && active && mouse.active && ctrl && fd && !g_ctrl_f) {
            msearch_on_ = true;
            mfocus_ = -1;
        }
        g_ctrl_f = fd;
    }
    {   // Esc — закрыть поиск
        const bool ed = pressed(VK_ESCAPE);
        if (ed && !g_esc && active && msearch_on_) {
            msearch_on_ = false;
            msearch_.clear();
        }
        g_esc = ed;
    }
    // бинды действий (не во время набора текста и не с Ctrl)
    if (!typing())
        for (int k = 0; k < BIND_ACTIONS_N; ++k) {
            const int vk = bind_of(BIND_ACTIONS[k].id);
            if (vk <= 0 || vk > 254) continue;
            if (edge(vk) && !ctrl) {
                do_action(BIND_ACTIONS[k].id);
                out.changed = true;
            }
        }
    if (want_dump_) {
        out.dump = true;
        want_dump_ = false;
    }
    if (!menu_open || !active) return out;
    // стрелки: одно нажатие — шаг; удержание — автоповтор
    const int nav[] = {VK_UP, VK_DOWN, VK_PRIOR, VK_NEXT, VK_LEFT, VK_RIGHT, VK_RETURN};
    for (int vk : nav) {
        const bool d = pressed(vk);
        bool fire = false;
        if (d && !keys_[vk]) {
            fire = true;
            rep_[vk] = now + 0.35;
        } else if (d && (vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT) && now >= rep_[vk]) {
            fire = true;
            rep_[vk] = now + 0.07;
        }
        keys_[vk] = d;
        if (!fire) continue;
        if (vk == VK_PRIOR || vk == VK_NEXT) {
            menu_step(vk == VK_NEXT ? 1 : -1);
            continue;
        }
        // интерактивные строки текущей вкладки (или найденного) по порядку
        const auto cols = msearch_on_ && !msearch_.empty() ? search_model(snap) : menu_model(snap, msec_, mtab_[msec_]);
        std::vector<const MRow*> rows;
        for (const auto& c : cols)
            for (const auto& cd : c.cards)
                for (const auto& r : cd.rows)
                    if (r.focusable()) rows.push_back(&r);
        if (rows.empty()) continue;
        const int n = int(rows.size());
        switch (vk) {
        case VK_UP:
            mfocus_ = mfocus_ <= 0 ? n - 1 : mfocus_ - 1;
            mfocus_kb_ = true;
            break;
        case VK_DOWN:
            mfocus_ = mfocus_ < 0 || mfocus_ >= n - 1 ? 0 : mfocus_ + 1;
            mfocus_kb_ = true;
            break;
        default: {
            if (mfocus_ < 0 || mfocus_ >= n) break;
            const MRow& r = *rows[mfocus_];
            const int dir = vk == VK_LEFT ? -1 : 1;
            if (r.act) r.act(dir);
            out.changed = true;
            mfocus_kb_ = true;
            break;
        }
        }
    }
    return out;
}
