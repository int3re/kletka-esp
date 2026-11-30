// Отрисовка оверлея (Dear ImGui draw lists) в стиле макета «KLETKA ESP — новый дизайн»:
// метки в игре, HUD, радар, тревоги — ui.cpp; меню (INS) и клавиши — ui_menu.cpp.
#pragma once
#include "settings.h"
#include "snapshot.h"
#include "ue.h"

#include <array>
#include <deque>
#include <functional>
#include <unordered_map>
#include <unordered_set>

struct ImDrawList;
struct ImFont;
struct ImVec2;

class Ui {
public:
    explicit Ui(Settings& cfg) : cfg_(cfg) {}

    // после ImGui::CreateContext(): шрифты дизайна (+ запасной Segoe UI Symbol)
    bool load_fonts(const std::string& font_dir_u8, std::string& err);

    struct Keys {
        bool quit = false, dump = false, changed = false;
    };
    // active — окно игры в фокусе (или автоскрытие выключено)
    Keys poll_keys(double now, bool active, const Snapshot& snap);

    // proc == nullptr — демо (значения берутся из снимка); cam задаётся только в демо
    void draw(ImDrawList* dl, const Snapshot& snap, const Process* proc, float W, float H, double now,
              const ue::Cam* demo_cam = nullptr);

    bool menu_open = false;
    bool cfg_dirty = false;   // меню изменили мышью — хозяину нужно сохранить настройки
    float fps = 0, frame_ms = 0;
    // Мышь в меню. Заполняет хозяин: внутри игры — из перехваченного ввода (игра его не видит),
    // снаружи мышь не используем, там только клавиши.
    struct Mouse {
        float x = 0, y = 0, wheel = 0;
        bool active = false;   // есть ли вообще мышь у этого хозяина
        bool down = false;     // кнопка зажата
        bool click = false;    // нажали именно в этом кадре
    } mouse;
    // автоматизация: оверлей просит хозяина нажать клавишу (E — подобрать/открыть, цифра — лечение).
    // Сбрасывается в начале каждого кадра; саму игру не трогаем — обычное нажатие.
    int want_vk = 0;
    std::string loot_what;
    // телепорт своей пешки: хозяин передаёт сканеру и сбрасывает флаг
    bool want_tp = false;
    V3 tp_to;
    // автоподбор: собрать вещь штатной функцией игры (хозяин -> Scanner::request_pick)
    bool want_pick = false;
    uint64_t pick_obj = 0;
    bool want_look_tp = false;   // телепорт куда смотришь: хозяин зовёт look_teleport и сбрасывает
    // автоподбор без прицела: какую вещь «взять» (хозяин шлёт событие взаимодействия и сбрасывает)
    uint64_t want_collect = 0;
    bool map_open = false;   // план этажа на весь экран
    // текст с клавиатуры для поиска в меню (внутренний режим; символы из WM_CHAR)
    void type_text(const std::wstring& w);
    bool typing() const { return menu_open && msearch_on_; }
    double prof[14] = {};   // замеры по слоям (мс, накопительно): 0 подготовка, 1 персонажи, 2 сбор подписей,
                           // 3 слияние+карточки, 4 маршрут, 5 стрелки, 6 радар, 7 тревога+HUD+панели;
                           // внутри 3: 8 карточки, 9 их рисование, 10 кучи, 11 блоки, 12 слияние
    std::string toast_local;
    double toast_local_t = 0;
    // демо: строка поиска в меню
    void demo_search(const std::string& q) {
        menu_open = true;
        msearch_on_ = true;
        msearch_ = q;
        menu_p_ = 1, msw_key_ = 1000, msw_t_ = -1e9;   // один кадр — без анимации появления
        msec_prev_ = msec_, msec_t_ = -1e9;
    }
    // демо: открыть нужный раздел и вкладку меню
    void demo_menu(int section, int tab) {
        menu_open = true;
        msec_ = std::clamp(section, 0, 7);
        mtab_[msec_] = std::max(0, tab);
        menu_p_ = 1, msw_key_ = msec_ * 10 + mtab_[msec_], msw_t_ = -1e9;
        msec_prev_ = msec_, msec_t_ = -1e9;
    }
    // демо по кадрам (KLETKA_DEMO_T): поворот превью — от времени, а не от накопленной скорости
    bool demo_clock = false;

    // ---- метки в игре (общие для оверлея и превью в меню) ----
    // пилюля: [значок] [МЕТКА] имя [×N] [цена] дистанция — предметы, ловушки, объекты, стрелки
    struct Pill {
        cls::Icon icon = cls::Icon::None;
        uint32_t color = cls::C_STEEL;
        std::string tag, name, count, price, dist;
        bool tint = false;     // подложка цвета метки (опасность, апгрейд, искомое)
        bool filled = false;   // значок залит (легендарное)
        bool chev_left = false, chev_right = false;   // шеврон к цели за краем экрана
    };
    // карточка: живые и важное — враг, тиммейт, машина, сейф, монумент
    struct LCard {
        uint32_t color = cls::C_STEEL;
        cls::Icon icon = cls::Icon::None;
        std::string title, dist, sub;
        std::vector<std::pair<std::string, uint32_t>> chips;   // текст, цвет (0 — нейтральный)
        float hp = -1;                                          // доля 0..1; < 0 — без полоски
        uint32_t hpc = 0;                                       // цвет полоски (0 — цвет карточки)
        std::string hpv;
        float w = 0;                                            // 0 — по умолчанию
    };

private:
    struct Atom;
    struct Row;
    struct Card;
    struct MRow;
    struct MCard;
    struct MCol;

    // --- кэш настроек: пересобирается только когда Settings::rev изменился ---
    struct Flags {
        uint64_t rev = 0;
        bool items, rare_only, traps, players, enemies, animals, skeleton, route, arrows, arrow_enemies, radar,
            radar_loot, alert, elevator, hud, stats, summary, autohide, items_closed, autoloot;
        bool upgrades, checklist, godmode, nobreak, nospread, infammo, noheat;
        bool accent_out, spread_labels, cont_inside, boss_bar, autoopen;
        double magnet_r = 1000, trap_dist = 6000, enemy_dist = 12000;
        bool far_names = true, fastpunch = false;
        bool crumbs = false, deaths = true, chaos = false;   // хлебные крошки, метки смерти, режим хаоса
        bool client_mode = false;                             // тренер и в чужой игре (только свой персонаж)
        double crumb_len = 30000;
        std::vector<std::pair<std::string, bool>> chips;   // включённые функции тренера: (подпись, считает хост)
        std::unordered_set<std::string> loot_kinds;
        uint32_t accent = 0x7b8cff;
        std::string autoloot_kind;
        int palette = 0;
        float font_scale = 1;
        double item_max = 0, radar_range = 0, alert_dist = 0, card_full = 2500, veh_alert = 1300;
        std::string search;
        std::unordered_map<std::string, bool> groups, cats;
        std::unordered_set<std::string> hidden;
    } fl_;
    void refresh_flags();
    bool item_vis(const ItemRec& it) const;
    V3 smooth_loc(uint64_t obj, const V3& loc);
    bool grp(const std::string& g) const;
    uint32_t acc() const { return fl_.accent; }                                 // акцент меню
    uint32_t acc_out(uint32_t def) const { return fl_.accent_out ? fl_.accent : def; }   // акцент вне меню

    // --- камера ---
    void set_camera(const ue::Cam& c);
    bool w2s(const V3& w, float& sx, float& sy, double* depth = nullptr) const;
    V3 cam_space(const V3& w) const;
    double dist(const V3& w) const { return dist3(w, cl_); }

    // --- чтения (живые или демо) ---
    bool r_alive(uint64_t slot, uint64_t obj) const;
    V3 r_loc(const Recipe& r) const;
    void r_hp(const CharRec& c, float& hp, float& mx) const;
    bool r_cont_gone(const ContRec& c) const;

    // --- примитивы ---
    float px(float v) const { return v * s_; }
    float tw(ImFont* f, float size, std::string_view s, float track = 0) const;
    void text(ImDrawList* dl, ImFont* f, float size, float x, float y, uint32_t col, float a, std::string_view s,
              float track = 0) const;
    std::string fit(ImFont* f, float size, const std::string& s, float maxw, float track = 0) const;
    const std::string& U(const std::string& s);   // ПРОПИСНЫЕ (кэш)
    uint32_t pal(uint32_t c) const;
    void icon(ImDrawList* dl, cls::Icon ic, float cx, float cy, float size, uint32_t col) const;
    void plate(ImDrawList* dl, float x0, float y0, float x1, float y1, uint32_t bg, float bga, uint32_t bc, float ba,
               float r = 3) const;
    void kbd(ImDrawList* dl, float& x, float cy, const char* k) const;   // клавиша-«кнопка»
    float pill_w(const Pill& p) const;
    float pill_h() const { return px(24); }
    void pill(ImDrawList* dl, float x0, float y0, const Pill& p) const;
    float lcard_w(const LCard& c) const { return c.w > 0 ? c.w : px(176); }
    float lcard_h(const LCard& c) const;
    void lcard(ImDrawList* dl, float x0, float y0, const LCard& c) const;

    // --- слои ---
    void status_card(ImDrawList* dl, const std::string& msg);
    int draw_chars(ImDrawList* dl, const std::vector<CharRec>& chars, bool enemy);
    bool skeleton(ImDrawList* dl, const CharRec& c, uint32_t col, float& hx, float& hy);
    void nameplate(ImDrawList* dl, float cx, float bottom, const CharRec& c, float hp, float mx, double d,
                   uint32_t accent, bool alive, bool enemy);
    void item_atoms(ImDrawList* dl, const std::vector<ItemRec>& items, std::vector<Atom>& out);
    void cont_atoms(const std::vector<ContRec>& conts, bool important, std::vector<Atom>& out);
    void trap_atoms(ImDrawList* dl, const std::vector<TrapRec>& traps, std::vector<Atom>& out);
    void elevator_atoms(const std::vector<ElevRec>& elevs, std::vector<Atom>& out);
    void draw_atoms(ImDrawList* dl, const std::vector<Atom>& atoms);
    Card make_card(const std::vector<const Atom*>& g);
    void draw_card(ImDrawList* dl, const Card& c, float x, float y_anchor, const std::vector<const Atom*>& g);
    float place(float x0, float y0, float w, float h);
    void draw_route(ImDrawList* dl, const std::vector<ItemRec>& items);
    void draw_arrows(ImDrawList* dl, const Snapshot& snap);
    void draw_radar(ImDrawList* dl, const Snapshot& snap);
    void draw_alert(ImDrawList* dl, const Snapshot& snap);
    float draw_hud(ImDrawList* dl, const Snapshot& snap, int npl_drawn, int nfoe);
    float draw_stats(ImDrawList* dl, const Snapshot& snap, float y0);
    float floor_card(ImDrawList* dl, const Snapshot& snap, float x0, float y0, float w, bool measure);
    void draw_toast(ImDrawList* dl, const Snapshot& snap, float y0);
    void draw_leave_warn(ImDrawList* dl, const Snapshot& snap);   // «на этаже ещё остались апгрейды»
    bool leave_warn_text(const Snapshot& snap, std::string& out) const;
    void autoloot_tick(const Snapshot& snap);

    // --- меню (ui_menu.cpp) ---
    void draw_menu(ImDrawList* dl, const Snapshot& snap);
    std::vector<MCol> menu_model(const Snapshot& snap, int sec, int tab);
    std::vector<MCol> search_model(const Snapshot& snap);   // найденное по всем разделам
    void do_action(const std::string& id);                  // бинд или кнопка меню
    int bind_of(const std::string& id) const;               // клавиша действия (0 — нет)
    void draw_map(ImDrawList* dl, const Snapshot& snap);    // план этажа
    void draw_boss(ImDrawList* dl, const Snapshot& snap);   // полоска босса сверху
    void draw_waypoints(ImDrawList* dl);                    // свои метки в мире
    void add_waypoint();
    void menu_step(int dir);   // PgUp/PgDn: следующая вкладка/раздел
    void menu_preview(ImDrawList* dl, int kind, float x0, float y0, float w, float h, const Snapshot& snap);
    bool mouse_in(float x0, float y0, float x1, float y1) const;
    bool mouse_click(float x0, float y0, float x1, float y1);   // «съедает» нажатие
    void draw_cursor(ImDrawList* dl) const;
    std::vector<std::pair<std::string, int>> kinds(const Snapshot& snap);

    Settings& cfg_;
    ImFont *f_reg_ = nullptr, *f_med_ = nullptr, *f_semi_ = nullptr, *f_bold_ = nullptr;
    ImFont *f_mono_ = nullptr, *f_mono_semi_ = nullptr;
    const Process* proc_ = nullptr;
    float W_ = 0, H_ = 0, s_ = 1;
    double now_ = 0;
    // камера
    V3 cl_, fwd_, right_, up_;
    double t_ = 1, hw_ = 0, hh_ = 0, asp_ = 1, yaw_ = 0, fov_ = 90;
    // состояние
    std::vector<std::array<float, 4>> placed_;
    // сетка экрана над placed_ для place(): клетка -> номера занятых мест (пересобирается каждый кадр)
    std::vector<std::vector<uint32_t>> pgrid_;
    std::vector<uint32_t> pstamp_, pids_;
    uint32_t pgen_ = 0;
    size_t pindexed_ = 0;
    int pgw_ = 0, pgh_ = 0;
    std::vector<char> ivis_;   // item_vis() по вещам снимка — считается раз за кадр
    std::vector<std::pair<V3, int>> route_;
    double route_t_ = -1e9, loot_t_ = -1e9;
    bool alert_on_ = false;
    std::unordered_map<std::string, std::string> upper_;
    // свои метки (на текущем этаже)
    struct Wp {
        V3 loc;
        int id = 0;
    };
    std::vector<Wp> wps_;
    int wp_floor_ = -1000, wp_next_ = 1;
    // хлебные крошки и метки смерти — свои, на текущем этаже
    std::vector<V3> crumbs_;
    struct Death {
        V3 loc;
        std::string cause, time;
    };
    std::vector<Death> deaths_;
    float last_hp_ = -1;
    std::deque<std::pair<double, double>> zhist_;   // (время, высота камеры) за 3 с — было ли падение
    void track_self(const Snapshot& snap);          // запись следа и смертей
    // новая карта: свои метки, след и смерти — только этой карты
    void level_watch(const Snapshot& snap);
    void new_level();
    double lvl_t_ = -1e9;
    uint64_t lvl_level_ = 0;
    std::unordered_set<uint64_t> lvl_objs_;
    std::unordered_map<uint64_t, std::pair<double, int>> pick_tries_;   // вещь -> (до какого времени пропустить, попыток)
    double combat_t_ = -1e9;   // когда последний раз жали ЛКМ/ПКМ — в бою автоподбор молчит
    void draw_crumbs(ImDrawList* dl);
    void draw_deaths(ImDrawList* dl);
    int last_floor_ = -1;
    std::vector<V3> last_elev_;
    std::string last_tp_note_;
    // магнит: какую вещь тянем, когда, нажали ли уже E; неподдающиеся — пропустить на время
    uint64_t mag_obj_ = 0;
    double mag_t_ = -1e9, mag_pull_t_ = -1e9, punch_t_ = -1e9;
    int mag_try_ = 0;
    bool mag_pressed_ = false;
    std::unordered_map<uint64_t, double> mag_skip_;
    std::unordered_map<uint64_t, std::pair<double, int>> opened_;   // шкаф -> (когда жали E, сколько раз)
    // меню
    std::string msearch_;             // строка поиска (UTF-8)
    bool msearch_on_ = false;
    std::string mbind_;               // какое действие ждёт клавишу
    bool want_dump_ = false;
    int msec_ = 0;                    // раздел
    int mtab_[8] = {};                // вкладка в каждом разделе
    int mfocus_ = -1;                 // строка под фокусом (сквозной номер среди интерактивных)
    bool mfocus_kb_ = false;          // фокус сдвинули клавишами — прокрутить к нему
    float mscroll_[2] = {0, 0};       // прокрутка колонок (в пикселях макета)
    float mlast_mx_ = -1, mlast_my_ = -1;
    std::unordered_map<int, bool> keys_;
    std::unordered_map<int, double> rep_;
    // анимации меню: значение по ключу плавно идёт к цели (экспонента от времени кадра);
    // новый ключ сразу стоит на цели — анимируются только изменения
    float anim(uint64_t key, float target, float rate = 14.f);
    std::unordered_map<uint64_t, float> anim_;
    // пружина: с лёгким перелётом и скоростью (ручки, подложки, подсветка); vel — скорость наружу
    // freq — собственная частота (Гц), damp — затухание (1 — без перелёта)
    float spring(uint64_t key, float target, float freq = 3.2f, float damp = 0.62f, float* vel = nullptr);
    std::unordered_map<uint64_t, std::pair<float, float>> spring_;
    // «рябь» от нажатия: строка -> (когда, где)
    struct Rip {
        double t;
        float x, y;
    };
    std::unordered_map<uint64_t, Rip> rip_;
    // превью персонажей: поворот главной фигуры мышью (с инерцией), иначе сама медленно крутится
    float pv_yaw_ = 0.5f, pv_vel_ = 0, pv_last_x_ = 0;
    bool pv_drag_ = false;
    double pv_touch_t_ = -1e9;
    // плавная прокрутка: видимое положение догоняет цель mscroll_
    float mscroll_vis_[2] = {0, 0};
    double mscroll_t_[2] = {-1e9, -1e9};   // когда крутили — полоса прокрутки ярче
    // подсветка строки под фокусом скользит между строками: цель (y, высота) с прошлого кадра
    float mhl_y_[2] = {0, 0}, mhl_h_[2] = {0, 0};
    bool mhl_on_[2] = {false, false};
    double msec_t_ = -1e9;   // когда сменили раздел — заголовок и вкладки въезжают
    int msec_prev_ = -1;
    double anim_t_ = 0;     // время прошлого кадра меню
    float adt_ = 0;         // шаг времени этого кадра, с (с учётом скорости анимаций)
    bool motion_ = true;    // анимации меню включены; выключены — всё сразу на месте
    float menu_p_ = 0;      // окно открыто на 0..1: появление и исчезновение
    double msw_t_ = -1e9;   // когда сменили раздел/вкладку — карточки въезжают по очереди
    int msw_key_ = -1;      // раздел·10 + вкладка (1000 — поиск) прошлого кадра
    // перетаскивание окна за шапку: сдвиг от центра экрана и точка, за которую взяли
    bool mdrag_ = false, mcur_move_ = false;
    float mdx_ = 0, mdy_ = 0, mgrab_x_ = 0, mgrab_y_ = 0;
    // счётчики для HUD
    int n_items_vis_ = 0;
    // Кэш «адрес -> значение» на один кадр: открытая адресация в одном массиве, очистка — сменой
    // поколения. Обычная хеш-карта выделяла бы память под каждый объект в каждом кадре.
    template <class T>
    struct FrameCache {
        struct E {
            uint64_t k = 0;
            uint32_t gen = 0;
            T v{};
        };
        std::vector<E> t;
        uint32_t gen = 1;
        size_t n = 0;
        void clear() {
            n = 0;
            if (++gen == 0) {   // счётчик обошёл круг — старые записи стереть по-настоящему
                for (auto& e : t) e.gen = 0;
                gen = 1;
            }
        }
        size_t at(uint64_t k) const {
            const size_t m = t.size() - 1;
            size_t i = size_t((k * 0x9E3779B97F4A7C15ull) >> 32) & m;
            while (t[i].gen == gen && t[i].k != k) i = (i + 1) & m;
            return i;
        }
        const T* find(uint64_t k) const {
            if (t.empty()) return nullptr;
            const E& e = t[at(k)];
            return e.gen == gen ? &e.v : nullptr;
        }
        void put(uint64_t k, const T& v) {
            if ((n + 1) * 2 > t.size()) {   // заполнено наполовину — вдвое больше
                std::vector<E> old(std::max<size_t>(64, t.size() * 2));
                old.swap(t);
                n = 0;
                for (const E& e : old)
                    if (e.gen == gen) put(e.k, e.v);
            }
            E& e = t[at(k)];
            if (e.gen != gen) ++n;
            e = {k, gen, v};
        }
    };
    // кэш чтений текущего кадра: одно чтение на объект, сколько бы слоёв его ни рисовали
    mutable FrameCache<V3> loc_cache_;
    mutable FrameCache<bool> alive_cache_;
    mutable FrameCache<std::pair<float, float>> hp_cache_;
    // память по персонажу: последние удачные кости и сглаженная позиция — чтобы рамка
    // не мигала между «скелетом» и «уголками» и не дёргалась от кадра к кадру
    struct CharVis {
        double t_bones = -1e9, t_seen = -1e9;
        std::vector<V3> bones;
        V3 loc;
        bool has_loc = false;
    };
    std::unordered_map<uint64_t, CharVis> vis_;
    double vis_clean_t_ = 0;
    // ширины строк между кадрами (подписи и расстояния повторяются из кадра в кадр)
    mutable std::unordered_map<std::string, float> width_cache_;
};
