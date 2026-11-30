#include "ui.h"

#include "reads.h"
#include "ui_draw.h"

#include <imgui.h>
#include <imgui_freetype.h>

#include <cfloat>
#include <cstring>
#include <map>

using namespace cls;
using namespace uid;

namespace {

constexpr double PLAYER_MAX_DIST = 30000.0, ENEMY_MAX_DIST = 12000.0, MIN_PLAYER_DIST = 150.0;
constexpr double TRAP_MAX_DIST = 6000.0, ARROW_ENEMY_DIST = 3000.0, ALERT_TRAP_DIST = 300.0;
constexpr double LEAVE_WARN_DIST = 1000.0;   // подошёл к лифту ближе 10 м — напомнить про этаж
constexpr double PILE_WORLD_R = 120.0, MAX_BONE_LINK = 250.0;
constexpr int MAX_ITEM_SCAN = 80, PILE_LINES = 8, PILE_NAMED = 3, MAX_BLOCK_LINES = 13;
constexpr int MAX_LABEL_BLOCKS = 40, MAX_CONTAINER_MARKERS = 15, ROUTE_MAX = 10;
constexpr float MAX_LABEL_SHIFT = 130;

}  // namespace

// ============================== структуры ==============================
struct Ui::Atom {
    int kind = 0;   // 0 ловушка/машина, 1 важное (сейф/щиток/монумент/лифт/дверь), 2 предмет, 3 ящик/шкаф
    double d = 0;
    float x = 0, y = 0;
    // label/sub смотрят в снимок или в строковые литералы: снимок жив весь кадр, копировать незачем
    std::string_view label, sub;
    std::string inside;   // что лежит в закрытом шкафу (собирается на кадр)
    uint32_t color = C_STEEL;
    bool big = false;
    Icon icon = Icon::Crate;
    const ItemRec* it = nullptr;
    bool search = false, upg = false, veh = false;
    V3 wloc;
};

struct Ui::Row {
    enum T { Head, Sub, Line, Div } t = Head;
    Icon icon = Icon::None;
    uint32_t color = C_TEXT;
    std::string text, count, price, right;   // right — расстояние (Head) или «×N  3 ₽» (Line)
    float wt = 0, wc = 0, wp = 0, wr = 0;     // ширины (меряются один раз в make_card)
};

struct Ui::Card {
    int form = 2;   // 0 пилюля, 1 карточка-метка, 2 карточка со строками (куча, смешанное)
    Pill pl;
    LCard lc;
    std::vector<Row> rows;
    float w = 0, h = 0, leader = 14;
    int style = 0;   // для form 2: 0 обычная, 1 искомое, 2 опасность, 3 апгрейд
    uint32_t accent = C_STEEL;
    int prio = 3;
};

// ============================== шрифты ==============================
bool Ui::load_fonts(const std::string& dir, std::string& err) {
    ImGuiIO& io = ImGui::GetIO();
    ImFontConfig fc;
    fc.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
    const std::string sym = "C:\\Windows\\Fonts\\seguisym.ttf";
    const bool have_sym = GetFileAttributesA(sym.c_str()) != INVALID_FILE_ATTRIBUTES;
    auto add = [&](const char* file) -> ImFont* {
        const std::string path = dir + "\\" + file;
        ImFont* f = io.Fonts->AddFontFromFileTTF(path.c_str(), 14.0f, &fc);
        if (!f) {
            err = "нет шрифта " + path;
            return nullptr;
        }
        if (have_sym) {   // ★ ◂ ▸ ↑ ↓ и пр. — из Segoe UI Symbol
            ImFontConfig m = fc;
            m.MergeMode = true;
            io.Fonts->AddFontFromFileTTF(sym.c_str(), 14.0f, &m);
        }
        return f;
    };
    // Inter (кириллица есть) — как в макете; цифры — JetBrains Mono
    f_reg_ = add("Inter-Regular.ttf");
    f_med_ = add("Inter-Medium.ttf");
    f_semi_ = add("Inter-SemiBold.ttf");
    f_bold_ = add("Inter-Bold.ttf");
    f_mono_ = add("JetBrainsMono-Regular.ttf");
    f_mono_semi_ = add("JetBrainsMono-SemiBold.ttf");
    return f_reg_ && f_med_ && f_semi_ && f_bold_ && f_mono_ && f_mono_semi_;
}

// ============================== примитивы ==============================
float Ui::tw(ImFont* f, float size, std::string_view s, float track) const {
    if (s.empty()) return 0;
    // ключ: шрифт + размер + разрядка + строка
    static thread_local std::string key;   // один буфер: без выделения памяти на каждую строку
    key.assign(sizeof(void*) + 2 * sizeof(float), '\0');
    memcpy(key.data(), &f, sizeof(void*));
    memcpy(key.data() + sizeof(void*), &size, sizeof(float));
    memcpy(key.data() + sizeof(void*) + sizeof(float), &track, sizeof(float));
    key.append(s);
    if (auto it = width_cache_.find(key); it != width_cache_.end()) return it->second;
    float w = f->CalcTextSizeA(size, FLT_MAX, 0, s.data(), s.data() + s.size()).x;
    if (track) w += track * size * float(cp_count(s) - 1);
    if (width_cache_.size() > 8192) width_cache_.clear();
    width_cache_.emplace(key, w);
    return w;
}

void Ui::text(ImDrawList* dl, ImFont* f, float size, float x, float y, uint32_t c, float a, std::string_view s,
              float track) const {
    if (s.empty()) return;
    x = R(x);
    y = R(y);
    if (!track) {
        dl->AddText(f, size, P(x, y), col(c, a), s.data(), s.data() + s.size());
        return;
    }
    // разрядка (letter-spacing) как в дизайне: по символу
    ImFontBaked* b = f->GetFontBaked(size);
    const char* p = s.data();
    const char* e = p + s.size();
    float cx = x;
    while (p < e) {
        unsigned cp;
        p = next_cp(p, e, cp);
        if (cp > 0xFFFF) cp = '?';
        f->RenderChar(dl, size, P(R(cx), y), col(c, a), ImWchar(cp));
        cx += b->GetCharAdvance(ImWchar(cp)) + track * size;
    }
}

std::string Ui::fit(ImFont* f, float size, const std::string& s, float maxw, float track) const {
    if (tw(f, size, s, track) <= maxw) return s;
    std::vector<size_t> cuts;
    for (size_t i = 0; i < s.size(); ++i)
        if ((s[i] & 0xC0) != 0x80) cuts.push_back(i);
    for (size_t k = cuts.size(); k-- > 1;) {
        std::string t = s.substr(0, cuts[k]) + "…";
        if (tw(f, size, t, track) <= maxw) return t;
    }
    return "…";
}

const std::string& Ui::U(const std::string& s) {
    auto it = upper_.find(s);
    if (it == upper_.end()) {
        if (upper_.size() > 4000) upper_.clear();
        it = upper_.emplace(s, upper(s)).first;
    }
    return it->second;
}

uint32_t Ui::pal(uint32_t c) const {
    switch (fl_.palette) {
    case 1: return mix(c, 0xffffff, 0.3f);    // ярче
    case 2: return mix(c, 0x7a7f88, 0.45f);   // приглушённее
    default: return c;
    }
}

void Ui::plate(ImDrawList* dl, float x0, float y0, float x1, float y1, uint32_t bg, float bga, uint32_t bc, float ba,
               float r) const {
    x0 = R(x0), y0 = R(y0), x1 = R(x1), y1 = R(y1);
    dl->AddRectFilled(P(x0, y0), P(x1, y1), col(bg, bga), px(r));
    if (ba > 0) dl->AddRect(P(x0 + 0.5f, y0 + 0.5f), P(x1 - 0.5f, y1 - 0.5f), col(bc, ba), px(r), 0, 1.0f);
}

void Ui::icon(ImDrawList* dl, Icon ic, float cx, float cy, float size, uint32_t c) const {
    const float k = size / 12.f, ox = cx - size / 2, oy = cy - size / 2, th = std::max(1.0f, 1.3f * k);
    const ImU32 u = col(c);
    auto p = [&](float x, float y) { return P(ox + x * k, oy + y * k); };
    switch (ic) {
    case Icon::Hazard: {
        ImVec2 t[3] = {p(6, 1.2f), p(11.2f, 10.6f), p(0.8f, 10.6f)};
        dl->AddPolyline(t, 3, u, ImDrawFlags_Closed, th);
        dl->AddLine(p(6, 4.6f), p(6, 7.2f), u, th);
        dl->AddCircleFilled(p(6, 8.9f), 0.8f * k, u);
        break;
    }
    case Icon::Crate:
        dl->AddRect(p(1.5f, 3), p(10.5f, 10.5f), u, k, 0, th);
        dl->AddLine(p(1.5f, 5.5f), p(10.5f, 5.5f), u, th);
        break;
    case Icon::Locker:
        dl->AddRect(p(2.5f, 1), p(9.5f, 11), u, k, 0, th);
        dl->AddLine(p(6, 1), p(6, 11), u, th);
        break;
    case Icon::Safe:
        dl->AddRect(p(1.5f, 1.5f), p(10.5f, 10.5f), u, k, 0, th);
        dl->AddCircle(p(6, 6), 2.3f * k, u, 16, th);
        break;
    case Icon::Lever: {   // молния: щитки и рычаги
        ImVec2 b[6] = {p(7, 1), p(3, 6.8f), p(6, 6.8f), p(5, 11), p(9, 5.2f), p(6, 5.2f)};
        dl->AddPolyline(b, 6, u, ImDrawFlags_Closed, th);
        break;
    }
    case Icon::Monument: {
        ImVec2 m[5] = {p(4.2f, 10.5f), p(4.8f, 3.2f), p(6, 1.2f), p(7.2f, 3.2f), p(7.8f, 10.5f)};
        dl->AddPolyline(m, 5, u, 0, th);
        dl->AddLine(p(2.5f, 10.8f), p(9.5f, 10.8f), u, th);
        break;
    }
    case Icon::Door:
        dl->AddRect(p(2, 5.5f), p(10, 11), u, k, 0, th);
        dl->PathArcTo(p(6, 4), 2 * k, float(PI), float(2 * PI), 10);
        dl->PathLineTo(p(8, 5.5f));
        dl->PathStroke(u, 0, th);
        dl->AddLine(p(4, 4), p(4, 5.5f), u, th);
        break;
    case Icon::Elevator:
        dl->AddRect(p(1.5f, 1.5f), p(10.5f, 10.5f), u, k, 0, th);
        dl->AddTriangleFilled(p(6, 2.8f), p(8.2f, 5.2f), p(3.8f, 5.2f), u);
        dl->AddTriangleFilled(p(3.8f, 6.8f), p(8.2f, 6.8f), p(6, 9.2f), u);
        break;
    case Icon::Diamond: {
        ImVec2 d[4] = {p(6, 1), p(11, 6), p(6, 11), p(1, 6)};
        dl->AddPolyline(d, 4, u, ImDrawFlags_Closed, th);
        break;
    }
    case Icon::Search:
        dl->AddCircle(p(6, 6), 4 * k, u, 20, th);
        dl->AddLine(p(6, 0.5f), p(6, 3), u, th);
        dl->AddLine(p(6, 9), p(6, 11.5f), u, th);
        dl->AddLine(p(0.5f, 6), p(3, 6), u, th);
        dl->AddLine(p(9, 6), p(11.5f, 6), u, th);
        break;
    case Icon::Upgrade: {   // двойная «галка» вверх — апгрейд
        ImVec2 a1[3] = {p(2, 7), p(6, 3), p(10, 7)};
        ImVec2 a2[3] = {p(2, 10.6f), p(6, 6.6f), p(10, 10.6f)};
        dl->AddPolyline(a1, 3, u, 0, th * 1.3f);
        dl->AddPolyline(a2, 3, u, 0, th * 1.3f);
        break;
    }
    case Icon::Enemy: dl->AddCircleFilled(p(6, 6), 3.2f * k, u); break;
    case Icon::Friend: dl->AddCircle(p(6, 6), 3.5f * k, u, 16, th); break;
    default: break;
    }
}

// клавиша: моноширинный текст на тёмной «кнопке» с утолщённым низом
void Ui::kbd(ImDrawList* dl, float& x, float cy, const char* k) const {
    const float sz = px(10), w = tw(f_mono_, sz, k) + px(12), h = px(18), y0 = cy - h / 2;
    dl->AddRectFilled(P(R(x), R(y0)), P(R(x + w), R(y0 + h)), col(T_FIELD), px(5));
    dl->AddRect(P(R(x) + 0.5f, R(y0) + 0.5f), P(R(x + w) - 0.5f, R(y0 + h) - 0.5f), col(T_CHIP_LINE), px(5), 0, 1.0f);
    dl->AddLine(P(R(x) + px(3), R(y0 + h) - 1), P(R(x + w) - px(3), R(y0 + h) - 1), col(T_CHIP_LINE), 1.5f);
    text(dl, f_mono_, sz, x + px(6), cy - sz / 2 - px(1), T_TXT, 1, k);
    x += w;
}

// ---------------- метки: пилюля и карточка ----------------
float Ui::pill_w(const Pill& p) const {
    float w = p.chev_left ? px(6) + px(14) + px(2) : px(8);
    if (p.icon != Icon::None) w += px(12) + px(6);
    if (!p.tag.empty()) w += tw(f_bold_, px(9.5f), p.tag, 0.06f) + px(6);
    w += tw(f_semi_, px(11), p.name);
    if (!p.count.empty()) w += px(4) + tw(f_med_, px(10), p.count);
    if (!p.price.empty()) w += px(6) + tw(f_mono_, px(10), p.price);
    if (!p.dist.empty()) w += px(6) + tw(f_mono_, px(10), p.dist);
    w += p.chev_right ? px(2) + px(14) + px(6) : px(10);
    return R(w);
}

void Ui::pill(ImDrawList* dl, float x0, float y0, const Pill& p) const {
    const float h = pill_h(), w = pill_w(p), x1 = x0 + w, cy = y0 + h / 2;
    const uint32_t c = p.color;
    const bool steel = c == C_STEEL;
    x0 = R(x0), y0 = R(y0);
    dl->AddRectFilled(P(x0, y0), P(R(x1), y0 + h), col(p.tint ? mix(T_GLASS, c, 0.14f) : T_GLASS, 0.93f), h / 2);
    dl->AddRect(P(x0 + 0.5f, y0 + 0.5f), P(R(x1) - 0.5f, y0 + h - 0.5f), steel ? col(0x3a3e4b) : col(c, 0.62f), h / 2,
                0, 1.0f);
    float x = x0 + (p.chev_left ? px(6) : px(8));
    if (p.chev_left) {
        chevron(dl, x + px(7), cy, -1, 0, px(4), col(c), px(1.8f));
        x += px(14) + px(2);
    }
    if (p.icon != Icon::None) {
        if (p.filled) {   // легендарное: залитый ромб
            const float r = px(5);
            dl->AddQuadFilled(P(x + px(6), cy - r), P(x + px(6) + r, cy), P(x + px(6), cy + r), P(x + px(6) - r, cy), col(c));
        } else {
            icon(dl, p.icon, x + px(6), cy, px(12), c);
        }
        x += px(12) + px(6);
    }
    if (!p.tag.empty()) {
        text(dl, f_bold_, px(9.5f), x, cy - px(9.5f) / 2 - px(1.5f), c, 1, p.tag, 0.06f);
        x += tw(f_bold_, px(9.5f), p.tag, 0.06f) + px(6);
    }
    const uint32_t name_c = steel ? T_TXT : mix(c, 0xffffff, 0.62f);
    text(dl, f_semi_, px(11), x, cy - px(11) / 2 - px(1.5f), name_c, 1, p.name);
    x += tw(f_semi_, px(11), p.name);
    if (!p.count.empty()) {
        x += px(4);
        text(dl, f_med_, px(10), x, cy - px(5) - px(1.5f), T_TXT2, 1, p.count);
        x += tw(f_med_, px(10), p.count);
    }
    if (!p.price.empty()) {
        x += px(6);
        text(dl, f_mono_, px(10), x, cy - px(5) - px(1.5f), C_GOLD, 1, p.price);
        x += tw(f_mono_, px(10), p.price);
    }
    if (!p.dist.empty()) {
        x += px(6);
        text(dl, f_mono_, px(10), x, cy - px(5) - px(1.5f), steel ? T_TXT2 : c, 1, p.dist);
        x += tw(f_mono_, px(10), p.dist);
    }
    if (p.chev_right) chevron(dl, x + px(2) + px(7), cy, 1, 0, px(4), col(c), px(1.8f));
}

float Ui::lcard_h(const LCard& c) const {
    float h = px(7) + px(15);
    if (!c.sub.empty()) h += px(2) + px(13);
    if (!c.chips.empty()) h += px(6) + px(18);
    if (c.hp >= 0) h += px(7) + px(9);
    return R(h + px(8));
}

void Ui::lcard(ImDrawList* dl, float x0, float y0, const LCard& c) const {
    x0 = R(x0), y0 = R(y0);
    const float w = lcard_w(c), h = lcard_h(c), x1 = R(x0 + w), y1 = y0 + h, rr = px(8);
    dl->AddRectFilled(P(x0, y0), P(x1, y1), col(T_GLASS, 0.94f), rr);
    dl->AddRect(P(x0 + 0.5f, y0 + 0.5f), P(x1 - 0.5f, y1 - 0.5f), col(c.color, 0.45f), rr, 0, 1.0f);
    dl->AddRectFilled(P(x0 + 1, y0 + px(6)), P(x0 + 1 + px(2), y1 - px(6)), col(c.color), px(1));   // полоса смысла
    const float l = x0 + px(11), r = x1 - px(9);
    float x = l, y = y0 + px(7);
    if (c.icon != Icon::None) {
        icon(dl, c.icon, x + px(6), y + px(7.5f), px(13), c.color);
        x += px(13) + px(7);
    }
    const float dw = c.dist.empty() ? 0 : tw(f_mono_, px(10), c.dist);
    const bool tinted = c.color == C_GOLD || c.color == C_MONU || c.color == C_OBJ;
    const uint32_t tcol = tinted ? mix(c.color, 0xffffff, 0.55f) : T_TXT;
    text(dl, f_semi_, px(12), x, y, tcol, 1, fit(f_semi_, px(12), c.title, r - dw - px(6) - x));
    if (dw) text(dl, f_mono_, px(10), r - dw, y + px(2), mix(c.color, T_TXT2, 0.6f), 1, c.dist);
    y += px(15);
    if (!c.sub.empty()) {
        y += px(2);
        text(dl, f_reg_, px(10.5f), l, y, mix(c.color, T_TXT2, 0.5f), 1, fit(f_reg_, px(10.5f), c.sub, r - l));
        y += px(13);
    }
    if (!c.chips.empty()) {
        y += px(6);
        float cx = l;
        for (const auto& [t, cc] : c.chips) {
            const float cw = tw(f_med_, px(10), t) + px(14), ch = px(18);
            if (cx + cw > r) break;
            const ImU32 bg = cc ? col(cc, 0.12f) : col(T_CHIP), br = cc ? col(cc, 0.5f) : col(T_CHIP_LINE);
            dl->AddRectFilled(P(R(cx), R(y)), P(R(cx + cw), R(y + ch)), bg, ch / 2);
            dl->AddRect(P(R(cx) + 0.5f, R(y) + 0.5f), P(R(cx + cw) - 0.5f, R(y + ch) - 0.5f), br, ch / 2, 0, 1.0f);
            text(dl, f_med_, px(10), cx + px(7), y + ch / 2 - px(5) - px(1.5f), cc ? mix(cc, 0xffffff, 0.45f) : T_TXT_SOFT, 1, t);
            cx += cw + px(4);
        }
        y += px(18);
    }
    if (c.hp >= 0) {
        y += px(7);
        const uint32_t hc = c.hpc ? c.hpc : c.color;
        const float vw = tw(f_mono_, px(10), c.hpv), bx1 = r - vw - px(6), by = y + px(3);
        dl->AddRectFilled(P(R(l), R(by)), P(R(bx1), R(by) + px(3)), col(T_BAR), px(1.5f));
        const float fx = l + (bx1 - l) * std::clamp(c.hp, 0.f, 1.f);
        if (fx > l + 1) dl->AddRectFilled(P(R(l), R(by)), P(R(fx), R(by) + px(3)), col(hc), px(1.5f));
        text(dl, f_mono_, px(10), r - vw, y - px(2), mix(hc, 0xffffff, 0.4f), 1, c.hpv);
    }
}

// ============================== кэш настроек ==============================
void Ui::refresh_flags() {
    if (fl_.rev == cfg_.rev) return;
    fl_.rev = cfg_.rev;
    const Settings& c = cfg_;
    fl_.items = c.b("items"), fl_.rare_only = c.b("rare_only"), fl_.traps = c.b("traps");
    fl_.players = c.b("players"), fl_.enemies = c.b("enemies"), fl_.animals = c.b("animals");
    fl_.skeleton = c.b("skeleton"), fl_.route = c.b("route"), fl_.arrows = c.b("arrows");
    fl_.arrow_enemies = c.b("arrow_enemies"), fl_.radar = c.b("radar"), fl_.radar_loot = c.b("radar_loot");
    fl_.alert = c.b("alert"), fl_.elevator = c.b("elevator");
    fl_.hud = c.b("hud"), fl_.stats = c.b("stats"), fl_.summary = c.b("summary"), fl_.autohide = c.b("autohide");
    fl_.items_closed = c.b("items_closed");
    fl_.upgrades = c.b("upgrades"), fl_.checklist = c.b("checklist");
    fl_.godmode = c.b("godmode"), fl_.nobreak = c.b("nobreak");
    fl_.nospread = c.b("nospread"), fl_.infammo = c.b("infammo"), fl_.noheat = c.b("noheat");
    fl_.accent = ACCENTS[std::clamp(c.i("accent"), 0, 6)];
    fl_.accent_out = c.b("accent_out"), fl_.spread_labels = c.b("spread_labels");
    fl_.cont_inside = c.b("cont_inside"), fl_.boss_bar = c.b("boss_bar");
    fl_.autoopen = c.b("autoopen");
    fl_.magnet_r = step_of(MAGNET_STEPS, c.i("magnet_r"));
    fl_.trap_dist = TRAP_DIST_STEPS[std::clamp(c.i("trap_dist"), 0, 3)];
    fl_.enemy_dist = ENEMY_DIST_STEPS[std::clamp(c.i("enemy_dist"), 0, 3)];
    fl_.far_names = c.b("far_names");
    fl_.fastpunch = c.b("fastpunch");
    fl_.crumbs = c.b("crumbs"), fl_.deaths = c.b("deaths"), fl_.chaos = c.b("chaos");
    fl_.client_mode = c.b("client_mode");
    fl_.crumb_len = step_of(CRUMB_STEPS, c.i("crumb_len"));
    {   // фишки HUD: что из тренера включено (порядок — как в меню)
        auto& ch = fl_.chips;
        ch.clear();
        auto on = [&](const char* k, const char* t) {
            if (c.b(k)) ch.push_back({t, host_only(k)});
        };
        auto mult = [&](const char* k, const auto& steps, const char* t) {
            const float v = step_of(steps, c.i(k));
            if (v != 1.f) ch.push_back({std::format("{} ×{:g}", t, v), host_only(k)});
        };
        on("nofall", "без падения");
        mult("speed_mult", SPEED_STEPS, "бег");
        mult("jump_mult", JUMP_STEPS, "прыжок");
        on("noslow", "без замедлений");
        on("noclip", "полёт");
        on("car_noclip", "машина летает");
        on("novfx", "чистый экран");
        on("flashlight", "фонарик");
        on("nospread", "без разброса");
        on("norecoil", "без отдачи");
        on("infammo", "патроны ∞");
        on("noheat", "без перегрева");
        if (c.b("onehit"))
            ch.push_back({"один удар", true});
        else
            mult("dmg_mult", DMG_STEPS, "урон");
        on("fastpunch", "быстрые удары");
        // веселье
        if (const float sc = step_of(SCALE_STEPS, c.i("body_scale")); sc != 1.f) ch.push_back({sc < 1.f ? "гном" : "великан", false});
        if (c.b("ceiling"))
            ch.push_back({"потолок", false});
        else if (const int g = std::clamp(c.i("gravity"), 0, 3); g) {
            static const char* const G[4] = {"", "Марс", "Луна", "космос"};
            ch.push_back({G[g], false});
        }
        on("ice", "каток");
        if (const float a = step_of(ANIM_STEPS, c.i("anim_rate")); a != 1.f) ch.push_back({a > 1.f ? "Бенни Хилл" : "драма", false});
        on("vampire", "вампир");
        on("hedgehog", "ёж");
        on("kick", "пинок");
        on("boom", "взрыв");
        on("drunk", "пьяный");
        on("third", "3-е лицо");
        if (const float f = step_of(FOV_STEPS, c.i("fov")); f > 0) ch.push_back({std::format("обзор {:g}°", f), false});
        on("crumbs", "крошки");
    }
    fl_.loot_kinds.clear();
    for (const auto& k : cfg_.j["autoloot_kinds"])
        if (k.is_string()) fl_.loot_kinds.insert(k.get<std::string>());
    fl_.card_full = CARD_FULL_STEPS[std::clamp(c.i("card_full"), 0, 3)];
    fl_.veh_alert = VEH_ALERT_STEPS[std::clamp(c.i("veh_alert"), 0, 3)];
    fl_.autoloot = c.b("autoloot");
    fl_.autoloot_kind = c.s("autoloot_kind");
    fl_.palette = c.i("palette");
    fl_.font_scale = c.font_scale();
    fl_.item_max = c.item_max_dist(), fl_.radar_range = c.radar_range(), fl_.alert_dist = c.alert_dist();
    fl_.search = c.s("search");
    fl_.groups.clear();
    for (const auto& g : CONT_GROUPS) fl_.groups[g.key] = c.b(g.key);
    for (const auto& g : TRAP_GROUPS) fl_.groups[g.key] = c.b(g.key);
    fl_.cats.clear();
    for (const char* k : ITEM_CATS) fl_.cats[k] = c.b((std::string("cat:") + k).c_str());
    fl_.hidden.clear();
    for (const auto& k : cfg_.j["hidden_kinds"])
        if (k.is_string()) fl_.hidden.insert(k.get<std::string>());
}

bool Ui::item_vis(const ItemRec& it) const {
    if (it.upgrade && fl_.upgrades) return true;   // апгрейды мимо всех фильтров: их нельзя пропустить
    if (!fl_.items || fl_.hidden.contains(it.label)) return false;
    if (it.in_closed && !fl_.items_closed) return false;   // лежит в закрытом шкафу
    if (auto c = fl_.cats.find(it.cat.empty() ? std::string("разное") : it.cat); c != fl_.cats.end() && !c->second)
        return false;
    return !fl_.rare_only || it.rarity == "Rare" || it.rarity == "Legendary";
}

// Позиция персонажа между кадрами: лёгкое сглаживание убирает дрожь от рывков в данных,
// но при большом скачке (телепорт, респавн) берём новое значение сразу.
V3 Ui::smooth_loc(uint64_t obj, const V3& loc) {
    CharVis& v = vis_[obj];
    v.t_seen = now_;
    if (!v.has_loc || dist3(v.loc, loc) > 150.0) {
        v.loc = loc;
        v.has_loc = true;
        return loc;
    }
    const double k = 0.45;
    v.loc = {v.loc.x + (loc.x - v.loc.x) * k, v.loc.y + (loc.y - v.loc.y) * k, v.loc.z + (loc.z - v.loc.z) * k};
    return v.loc;
}

bool Ui::grp(const std::string& g) const {
    auto it = fl_.groups.find(g);
    return it == fl_.groups.end() || it->second;
}

// ============================== камера ==============================
void Ui::set_camera(const ue::Cam& c) {
    const double rp = c.rot.x * PI / 180, ry = c.rot.y * PI / 180, rr = c.rot.z * PI / 180;
    const double CP = std::cos(rp), SP = std::sin(rp), CY = std::cos(ry), SY = std::sin(ry), CR = std::cos(rr),
                 SR = std::sin(rr);
    fwd_ = {CP * CY, CP * SY, SP};
    right_ = {SR * SP * CY - CR * SY, SR * SP * SY + CR * CY, -SR * CP};
    up_ = {-(CR * SP * CY + SR * SY), CY * SR - CR * SP * SY, CR * CP};
    cl_ = c.loc;
    t_ = std::tan(c.fov * PI / 360);
    hw_ = W_ / 2.0;
    hh_ = H_ / 2.0;
    asp_ = W_ / double(H_);
    yaw_ = ry;
    fov_ = c.fov;
}

V3 Ui::cam_space(const V3& w) const {
    const V3 d = w - cl_;
    return {d.x * right_.x + d.y * right_.y + d.z * right_.z, d.x * up_.x + d.y * up_.y + d.z * up_.z,
            d.x * fwd_.x + d.y * fwd_.y + d.z * fwd_.z};
}

bool Ui::w2s(const V3& w, float& sx, float& sy, double* depth) const {
    const V3 c = cam_space(w);
    if (c.z <= 1) return false;
    sx = float(hw_ * (1 + c.x / c.z / t_));
    sy = float(hh_ * (1 - c.y / c.z / t_ * asp_));
    if (depth) *depth = c.z;
    return std::isfinite(sx) && std::isfinite(sy);
}

// ============================== чтения ==============================
bool Ui::r_alive(uint64_t slot, uint64_t obj) const {
    if (!proc_ || !slot) return true;
    if (const bool* c = alive_cache_.find(slot)) return *c;
    uint8_t b[16];
    bool ok = false;
    if (proc_->read(slot, b, 16)) {
        uint32_t fl;
        uint64_t o;
        memcpy(&fl, b + 4, 4);
        memcpy(&o, b + 8, 8);
        ok = o == obj && !(fl & ue::DEAD_FLAGS);
    }
    alive_cache_.put(slot, ok);
    return ok;
}

V3 Ui::r_loc(const Recipe& r) const {
    if (proc_ && r.rc) {
        const uint64_t key = r.rc + r.rel;
        if (const V3* c = loc_cache_.find(key)) return *c;
        V3 v;
        if (proc_->read(key, &v, 24) && sane(v) && (v.x != 0 || v.y != 0 || v.z != 0)) {
            loc_cache_.put(key, v);
            return v;
        }
        loc_cache_.put(key, r.loc);
    }
    return r.loc;
}

void Ui::r_hp(const CharRec& c, float& hp, float& mx) const {
    if (!proc_) {
        hp = c.hp_val;
        mx = c.mx_val;
        return;
    }
    if (const auto* c2 = hp_cache_.find(c.hp)) {
        hp = c2->first;
        mx = c2->second;
        return;
    }
    bool done = false;
    if (c.mx > c.hp && c.mx - c.hp <= 64) {   // HP и MaxHP рядом — одно чтение
        uint8_t b[72];
        if (proc_->read(c.hp, b, size_t(c.mx - c.hp + 4))) {
            memcpy(&hp, b, 4);
            memcpy(&mx, b + (c.mx - c.hp), 4);
            done = true;
        }
    }
    if (!done) {
        hp = proc_->f32(c.hp);
        mx = c.mx ? proc_->f32(c.mx) : 100.f;
    }
    hp_cache_.put(c.hp, {hp, mx});
}

bool Ui::r_cont_gone(const ContRec& c) const {
    if (!proc_) return false;
    return !r_alive(c.slot, c.obj) || cont_broken(*proc_, c.hp, c.mx) || flags_done(*proc_, c.flags);
}

// ============================== кадр ==============================
void Ui::draw(ImDrawList* dl, const Snapshot& snap, const Process* proc, float W, float H, double now,
              const ue::Cam* demo_cam) {
    proc_ = proc;
    W_ = W;
    H_ = H;
    now_ = now;
    want_vk = 0;   // запрос нажатия живёт один кадр
    want_collect = 0;
    want_pick = false;
    refresh_flags();
    s_ = fl_.font_scale * std::clamp(H / 860.f, 1.0f, 1.8f);
    placed_.clear();
    for (auto& c : pgrid_) c.clear();   // память клеток остаётся на следующий кадр
    pindexed_ = 0;
    loc_cache_.clear();
    alive_cache_.clear();
    hp_cache_.clear();
    if (now - vis_clean_t_ > 5.0) {   // забыть персонажей, которых давно не видно
        vis_clean_t_ = now;
        for (auto it = vis_.begin(); it != vis_.end();)
            it = (now - it->second.t_seen > 10.0) ? vis_.erase(it) : std::next(it);
    }
    if (!snap.ready) {
        status_card(dl, snap.state);
        if (menu_open || menu_p_ > 0) draw_menu(dl, snap);
        return;
    }
    ue::Cam cam;
    if (demo_cam) {
        cam = *demo_cam;
    } else if (!proc || !ue::read_camera(*proc, snap.cam_base, cam)) {
        status_card(dl, "меню — ждём уровень");
        if (menu_open || menu_p_ > 0) draw_menu(dl, snap);
        return;
    }
    set_camera(cam);
    // этаж сменился — свои метки остались на старом
    if (snap.floor >= 0 && snap.floor != wp_floor_) {
        wp_floor_ = snap.floor;
        new_level();
    }
    level_watch(snap);
    track_self(snap);
    last_floor_ = snap.floor;
    last_elev_.clear();
    for (const auto& e : snap.elevators) last_elev_.push_back(r_loc(e));
    if (!snap.tp_note.empty() && snap.tp_note != last_tp_note_) {   // ответ сканера на телепорт
        last_tp_note_ = snap.tp_note;
        toast_local = snap.tp_note;
        toast_local_t = now_;
    }
    double pt = now_s();
    auto lap = [&](int k) {
        const double t = now_s();
        prof[k] += (t - pt) * 1000;
        pt = t;
    };
    n_items_vis_ = 0;
    ivis_.resize(snap.items.size());
    for (size_t k = 0; k < snap.items.size(); ++k) n_items_vis_ += ivis_[k] = item_vis(snap.items[k]);
    // открыто меню/инвентарь игры (виден курсор) — мир не рисуем, только HUD
    if (fl_.autohide && proc && read_flag(*proc, snap.cursor)) {
        const float y = draw_hud(dl, snap, 0, 0);
        draw_toast(dl, snap, y);
        if (menu_open || menu_p_ > 0) draw_menu(dl, snap);
        return;
    }
    {   // место под нижнее напоминание и верхнюю тревогу занимаем заранее — подписи их обойдут
        std::string warn;
        if (leave_warn_text(snap, warn))
            placed_.push_back({(W_ - px(440)) / 2, H_ - px(209), (W_ + px(440)) / 2, H_ - px(159)});
    }
    lap(0);
    draw_crumbs(dl);                                          // след — под всеми подписями
    if (fl_.route && fl_.items) draw_route(dl, snap.items);   // под подписями
    lap(4);
    // порядок = приоритет при раздвигании подписей: персонажи > ловушки > сейфы > предметы > ящики
    const int nfoe = (fl_.enemies || fl_.animals) ? draw_chars(dl, snap.enemies, true) : 0;
    const int npl = fl_.players ? draw_chars(dl, snap.players, false) : 0;
    lap(1);
    std::vector<Atom> atoms;
    atoms.reserve(snap.items.size() + snap.containers.size() + snap.traps.size() + snap.elevators.size());
    if (fl_.traps) trap_atoms(dl, snap.traps, atoms);
    cont_atoms(snap.containers, true, atoms);
    if (fl_.elevator) elevator_atoms(snap.elevators, atoms);
    if (fl_.items || !fl_.search.empty() || fl_.upgrades) item_atoms(dl, snap.items, atoms);
    cont_atoms(snap.containers, false, atoms);
    lap(2);
    draw_atoms(dl, atoms);
    draw_waypoints(dl);
    draw_deaths(dl);
    lap(3);
    if (fl_.arrows) draw_arrows(dl, snap);
    lap(5);
    if (fl_.radar && !menu_open) draw_radar(dl, snap);
    lap(6);
    autoloot_tick(snap);
    if (fl_.alert) draw_alert(dl, snap);
    draw_boss(dl, snap);
    draw_leave_warn(dl, snap);
    if (!menu_open) {   // с открытым меню HUD и сводка торчали бы из-под окна
        float y = draw_hud(dl, snap, npl, nfoe);
        y = draw_stats(dl, snap, y);
        draw_toast(dl, snap, y);
    }
    if (map_open) draw_map(dl, snap);
    lap(7);
    if (menu_open || menu_p_ > 0) draw_menu(dl, snap);
}

void Ui::status_card(ImDrawList* dl, const std::string& msg) {
    const float w = std::max(px(360), tw(f_reg_, px(12), msg) + px(48)), h = px(58);
    const float x0 = W_ / 2 - w / 2, y0 = px(24);
    plate(dl, x0, y0, x0 + w, y0 + h, C_PANEL, 0.90f, T_CARD_LINE, 1.0f, 14);
    const std::string t = "KLETKA ESP";
    const float tt = tw(f_bold_, px(11.5f), t, 0.04f), lx = W_ / 2 - (tt + px(26)) / 2;
    dl->AddRectFilled(P(R(lx), R(y0 + px(11))), P(R(lx + px(18)), R(y0 + px(29))), col(acc_out(0x7b8cff)), px(5));
    for (int k = 0; k < 3; ++k)
        dl->AddLine(P(R(lx + px(5) + k * px(4)), R(y0 + px(14))), P(R(lx + px(5) + k * px(4)), R(y0 + px(26))), col(T_WIN), px(1.6f));
    text(dl, f_bold_, px(11.5f), lx + px(26), y0 + px(12), T_TXT, 1, t, 0.04f);
    text(dl, f_reg_, px(12), W_ / 2 - tw(f_reg_, px(12), msg) / 2, y0 + px(35), T_TXT2, 1, msg);
}

// ============================== персонажи ==============================
int Ui::draw_chars(ImDrawList* dl, const std::vector<CharRec>& chars, bool enemy) {
    int count = 0;
    const double maxd = enemy ? fl_.enemy_dist : PLAYER_MAX_DIST;
    for (const auto& c : chars) {
        if (enemy && !(c.animal ? fl_.animals : fl_.enemies)) continue;
        if (!r_alive(c.slot, c.obj)) continue;
        const V3 loc = smooth_loc(c.obj, r_loc(c));
        const double d = dist(loc);
        if (d > maxd || d < MIN_PLAYER_DIST) continue;
        float hp, mx;
        r_hp(c, hp, mx);
        if (enemy && hp <= 0) continue;   // труп не рисуем
        const float frac = std::clamp(mx > 0 ? hp / mx : 0.f, 0.f, 1.f);
        const bool alive = hp > 0;
        const uint32_t accent = enemy ? pal(c.animal ? C_ANIMAL : C_THREAT) : (alive ? pal(C_FRIEND) : C_TEXT3);
        float hx = 0, hy = 0;
        bool ok = fl_.skeleton && c.lay && skeleton(dl, c, accent, hx, hy);
        if (!ok) {
            // Рамка по НАСТОЯЩЕЙ капсуле существа: у слизи и крысы она низкая, у человека высокая.
            // Точка объекта у персонажа — середина капсулы, поэтому вниз и вверх по пол-высоты.
            // Капсула не прочиталась — запасные цифры по росту человека.
            const bool cap = c.cap_h > 0 && c.cap_r > 0;
            const double z0 = cap ? -c.cap_h : (c.animal ? -15 : 0);
            const double z1 = cap ? c.cap_h : (c.animal ? 30 : (enemy ? 170 : 190));
            const float wk = cap ? std::clamp(float(c.cap_r / (2 * c.cap_h)), 0.12f, 1.2f) : (c.animal ? 0.9f : 0.21f);
            float fx, fy, tx, ty;
            if (!w2s({loc.x, loc.y, loc.z + z0}, fx, fy) || !w2s({loc.x, loc.y, loc.z + z1}, tx, ty)) continue;
            const float h = std::max(8.f, std::fabs(fy - ty));
            if (enemy) {
                const float x0 = tx - h * wk, x1 = tx + h * wk, y0 = ty, y1 = ty + h;
                const float lx = std::max(4.f, (x1 - x0) * 0.28f), ly = std::max(4.f, (y1 - y0) * 0.18f);
                const ImU32 u = col(accent, 0.95f), sh = col(0x000000, 0.35f);
                const float th = px(2.0f);
                const float seg[8][4] = {{x0, y0, x0 + lx, y0}, {x0, y0, x0, y0 + ly}, {x1, y0, x1 - lx, y0},
                                         {x1, y0, x1, y0 + ly}, {x0, y1, x0 + lx, y1}, {x0, y1, x0, y1 - ly},
                                         {x1, y1, x1 - lx, y1}, {x1, y1, x1, y1 - ly}};
                for (const auto& s : seg) dl->AddLine(P(s[0], s[1]), P(s[2], s[3]), sh, th + 2);
                for (const auto& s : seg) dl->AddLine(P(s[0], s[1]), P(s[2], s[3]), u, th);
            }
            hx = tx;
            hy = ty;
        }
        nameplate(dl, hx, hy - px(8), c, hp, mx, d, accent, alive, enemy);
        ++count;
    }
    return count;
}

bool Ui::skeleton(ImDrawList* dl, const CharRec& c, uint32_t accent, float& hx, float& hy) {
    const SkelLayout& lay = *c.lay;
    thread_local std::vector<V3> bones;
    bool got = false;
    if (proc_) {
        got = c.mesh && ue::read_bones(*proc_, c.mesh, lay, bones);
    } else {
        bones = c.demo_bones;
        got = !bones.empty();
    }
    // кости правдоподобны: все рядом с тазом (иначе это мусор из чужого/переключённого буфера)
    if (got && lay.pelvis >= 0 && lay.pelvis < int(bones.size())) {
        const V3 p = bones[lay.pelvis];
        for (int b : lay.bones)
            if (b < int(bones.size()) && dist3(bones[b], p) > 400.0) {
                got = false;
                break;
            }
    }
    CharVis& v = vis_[c.obj];
    if (got) {
        v.bones = bones;
        v.t_bones = now_;
    } else if (now_ - v.t_bones < 0.4 && !v.bones.empty()) {
        bones = v.bones;   // кадр не прочитался — рисуем прошлыми костями, чтобы не мигало
    } else {
        return false;
    }
    struct SP {
        float x, y;
        bool ok;
    };
    std::vector<SP> pts(bones.size(), SP{0, 0, false});
    int n = 0;
    float minx = FLT_MAX, maxx = -FLT_MAX, miny = FLT_MAX, maxy = -FLT_MAX, sx_sum = 0;
    for (int b : lay.bones) {
        if (b >= int(bones.size())) continue;
        float sx, sy;
        double z;
        if (!w2s(bones[b], sx, sy, &z) || z < 50) continue;
        if (sx < -W_ || sx > W_ * 2 || sy < -H_ || sy > H_ * 2) continue;
        pts[b] = {sx, sy, true};
        ++n;
        minx = std::min(minx, sx), maxx = std::max(maxx, sx), miny = std::min(miny, sy), maxy = std::max(maxy, sy);
        sx_sum += sx;
    }
    const int need = lay.humanoid ? 8 : std::max(4, int(lay.bones.size()) / 3);
    if (n < need) return false;
    if (lay.pelvis >= 0 && (lay.pelvis >= int(pts.size()) || !pts[lay.pelvis].ok)) return false;
    const float bw = maxx - minx, bh = maxy - miny;
    if (bh > H_ * 1.5f || bw > W_ * 1.5f || (bh < 2 && bw < 2)) return false;
    const float th = lay.humanoid ? px(1.6f) : px(1.2f);
    const ImU32 u = col(accent, 0.92f), sh = col(0x000000, 0.35f);
    for (int pass = 0; pass < 2; ++pass)
        for (auto [a, b] : lay.links) {
            if (a >= int(pts.size()) || b >= int(pts.size()) || !pts[a].ok || !pts[b].ok) continue;
            if (dist3(bones[a], bones[b]) > MAX_BONE_LINK) continue;   // кость длиннее 2.5 м = мусор
            if (pass == 0)
                dl->AddLine(P(pts[a].x, pts[a].y), P(pts[b].x, pts[b].y), sh, th + 2);
            else
                dl->AddLine(P(pts[a].x, pts[a].y), P(pts[b].x, pts[b].y), u, th);
        }
    if (lay.head >= 0 && lay.head < int(pts.size()) && pts[lay.head].ok) {
        const SP h = pts[lay.head];
        const float size = std::max(bh, bw);
        float r = (lay.neck >= 0 && lay.neck < int(pts.size()) && pts[lay.neck].ok)
                      ? std::hypot(h.x - pts[lay.neck].x, h.y - pts[lay.neck].y) * 0.9f
                      : size * 0.08f;
        r = std::max(2.5f, std::min({r, size * 0.22f, 60.f}));
        dl->AddCircle(P(h.x, h.y), r, sh, 24, th + 2);
        dl->AddCircle(P(h.x, h.y), r, u, 24, th);
        hx = h.x;
        hy = miny - 2;
    } else {
        hx = sx_sum / n;
        hy = miny;
    }
    return true;
}

// карточка над персонажем: имя, дистанция, чип «враг/тиммейт», тонкая полоска HP.
// Дальше «полной карточки» — только имя и дистанция; животные — короткой пилюлей.
void Ui::nameplate(ImDrawList* dl, float cx, float bottom, const CharRec& c, float hp, float mx, double d,
                   uint32_t accent, bool alive, bool enemy) {
    const std::string name = c.name.empty() ? std::string("?") : cap_first(c.name);
    if (c.animal) {
        Pill p;
        p.icon = Icon::Enemy;
        p.color = accent;
        p.name = name;
        p.dist = meters(d);
        const float w = pill_w(p), x0 = cx - w / 2, y0 = bottom - pill_h();
        placed_.push_back({x0, y0, x0 + w, bottom + px(14)});
        pill(dl, x0, y0, p);
        return;
    }
    LCard lc;
    lc.color = accent;
    lc.title = name;
    lc.dist = meters(d);
    const bool full = d <= fl_.card_full;
    if (full) {
        if (enemy)
            lc.chips.push_back({"враг", pal(C_THREAT)});
        else if (alive)
            lc.chips.push_back({"тиммейт", pal(C_FRIEND)});
        else
            lc.chips.push_back({"повержен", pal(C_THREAT)});
        if (alive) {
            const float frac = std::clamp(mx > 0 ? hp / mx : 0.f, 0.f, 1.f);
            lc.hp = frac;
            lc.hpc = enemy ? accent : hp_rgb(frac);
            lc.hpv = std::to_string(int(std::lround(hp)));
        }
        lc.w = px(176);
    } else {
        lc.w = std::max(px(96), tw(f_semi_, px(12), name) + tw(f_mono_, px(10), lc.dist) + px(30));
    }
    const float w = lcard_w(lc), h = lcard_h(lc), x0 = cx - w / 2, y0 = bottom - h;
    placed_.push_back({x0, y0, x0 + w, bottom + px(14)});   // подписи предметов обходят карточку
    lcard(dl, x0, y0, lc);
}

// ============================== атомы подписей ==============================
void Ui::item_atoms(ImDrawList* dl, const std::vector<ItemRec>& items, std::vector<Atom>& out) {
    const double maxd = fl_.item_max;
    const std::string search = fl_.search;
    struct N {
        double d;
        const ItemRec* it;
        bool hit;
        bool upg;
    };
    std::vector<N> picks;
    picks.reserve(items.size());
    // видимость уже посчитана в draw() для этого же списка — не перебираем фильтры второй раз
    const bool cached = ivis_.size() == items.size();
    for (size_t k = 0; k < items.size(); ++k) {
        const ItemRec& it = items[k];
        const bool hit = !search.empty() && it.label == search;   // искомый — поверх фильтров и дальности
        const bool upg = it.upgrade && fl_.upgrades;               // апгрейд — тоже поверх всего
        if (!hit && !upg && !(fl_.items && (cached ? ivis_[k] != 0 : item_vis(it)))) continue;
        const double d = dist(it.loc);
        if (hit || upg || d <= maxd * 1.25) picks.push_back({d, &it, hit, upg});
    }
    std::sort(picks.begin(), picks.end(), [](const N& a, const N& b) {
        if (a.hit != b.hit) return a.hit;
        if (a.upg != b.upg) return a.upg;
        return a.d < b.d;
    });
    // «без огр.» — подписи всем вещам этажа, иначе ближайшим (дальние всё равно сольются в кучи)
    const size_t cap = maxd >= 1e8 ? 1500 : MAX_ITEM_SCAN;
    if (picks.size() > cap) picks.resize(cap);
    for (const auto& nn : picks) {
        if (!r_alive(nn.it->slot, nn.it->obj)) continue;   // подобрали — исчезает сразу
        const V3 loc = r_loc(*nn.it);                       // предметы физические — катаются
        const double d = dist(loc);
        if (d > maxd && !nn.hit && !nn.upg) continue;
        float sx, sy;
        if (!w2s({loc.x, loc.y, loc.z + 30}, sx, sy) || sx < -60 || sx > W_ + 60 || sy < -40 || sy > H_ + 40) continue;
        Atom a;
        a.kind = 2;
        a.d = d;
        a.x = sx;
        a.y = sy;
        a.it = nn.it;
        a.label = nn.it->label;
        a.search = nn.hit;
        a.upg = nn.upg;
        a.wloc = loc;
        a.icon = nn.hit ? Icon::Search : nn.upg ? Icon::Upgrade : Icon::Diamond;
        // цвет точки-якоря по редкости: сразу видно, где что лежит
        a.color = nn.hit                           ? C_SEARCH
                  : nn.upg                         ? C_UPGRADE
                  : nn.it->rarity == "Legendary"   ? C_GOLD
                  : nn.it->rarity == "Rare"        ? C_RARE
                                                   : C_STEEL;
        out.push_back(std::move(a));
        if (nn.hit) {   // кольцо вокруг искомого
            float gx, gy;
            if (w2s(loc, gx, gy)) {
                const float r = std::clamp(float(900.0 / std::max(d, 50.0) * 4), 8.f, 22.f) * s_;
                dl->AddCircle(P(gx, gy), r, col(C_SEARCH, 0.9f), 32, px(1.5f));
                dl->AddCircle(P(gx, gy), r + px(8), col(C_SEARCH, 0.35f), 40, 1.0f);
            }
        }
    }
}

void Ui::elevator_atoms(const std::vector<ElevRec>& elevs, std::vector<Atom>& out) {
    for (const auto& e : elevs) {
        if (!r_alive(e.slot, e.obj)) continue;
        const V3 loc = r_loc(e);
        float sx, sy;
        if (!w2s({loc.x, loc.y, loc.z + 150}, sx, sy) || sx < -60 || sx > W_ + 60 || sy < -40 || sy > H_ + 40) continue;
        Atom a;
        a.kind = 1;
        a.d = dist(loc);
        a.x = sx;
        a.y = sy;
        a.label = e.car ? "машина" : "лифт";
        a.color = C_OBJ;
        a.icon = Icon::Elevator;
        a.wloc = loc;
        out.push_back(std::move(a));
    }
}

void Ui::cont_atoms(const std::vector<ContRec>& conts, bool important, std::vector<Atom>& out) {
    const double cap = fl_.item_max;
    struct C {
        int prio;
        double d;
        const ContRec* c;
    };
    std::vector<C> cand;
    for (const auto& c : conts) {
        if ((c.style.prio < 2) != important || !grp(c.group)) continue;
        if (c.in_closed && !fl_.items_closed) continue;   // внутри морозилки
        const double d = dist(c.loc);
        // обычные ящики ограничены дальностью F4, сейфы и щитки видно дальше
        if (d > (c.style.prio < 2 ? c.style.maxd : std::min(cap, c.style.maxd))) continue;
        cand.push_back({c.style.prio, d, &c});
    }
    std::sort(cand.begin(), cand.end(), [](const C& a, const C& b) { return a.prio != b.prio ? a.prio < b.prio : a.d < b.d; });
    int n = 0;
    for (const auto& cc : cand) {
        const ContRec& c = *cc.c;
        const V3 loc = r_loc(c);   // ящик столкнули — подпись едет с ним
        float sx, sy;
        if (!w2s({loc.x, loc.y, loc.z + 40}, sx, sy) || sx < -60 || sx > W_ + 60 || sy < -40 || sy > H_ + 40) continue;
        if (r_cont_gone(c)) continue;   // уничтожен / разбит / открыт — скрываем сразу
        Atom a;
        a.kind = important ? 1 : 3;
        a.d = dist(loc);
        a.x = sx;
        a.y = sy;
        a.label = c.style.label;
        a.sub = c.style.sub;
        if (fl_.cont_inside && !c.inside.empty()) {   // «Отмычка, бинт ×2 +1»
            std::string t;
            for (size_t k = 0; k < c.inside.size() && k < 3; ++k) {
                if (!t.empty()) t += ", ";
                t += c.inside[k].first;
                if (c.inside[k].second > 1) t += std::format(" ×{}", c.inside[k].second);
            }
            if (c.inside.size() > 3) t += std::format(" +{}", c.inside.size() - 3);
            a.inside = cap_first(t);
        }
        a.color = c.style.color;
        a.big = c.style.big;
        a.icon = c.style.icon;
        a.wloc = loc;
        out.push_back(std::move(a));
        if (++n >= MAX_CONTAINER_MARKERS) break;
    }
}

void Ui::trap_atoms(ImDrawList* dl, const std::vector<TrapRec>& traps, std::vector<Atom>& out) {
    for (const auto& t : traps) {
        if (!(fl_.traps && grp(t.group))) continue;
        if (!r_alive(t.slot, t.obj)) continue;
        const bool veh = t.group == "t_vehicle";
        const V3 loc = r_loc(t);
        const double d = dist(loc);
        if (d > (veh ? std::max(fl_.trap_dist, 12000.0) : fl_.trap_dist)) continue;
        // зона поражения на полу (пунктирный круг 1.2 м в мире); у машины — свой размер не знаем, не рисуем
        if (d < 2000 && !veh) {
            ImVec2 ring[32];
            bool ok = true;
            for (int k = 0; k < 32 && ok; ++k) {
                const double a = k * 2 * PI / 32;
                ok = w2s({loc.x + std::cos(a) * 120, loc.y + std::sin(a) * 120, loc.z + 2}, ring[k].x, ring[k].y);
            }
            if (ok) {
                dl->AddConvexPolyFilled(ring, 32, col(pal(C_THREAT), 0.08f));
                for (int k = 0; k < 32; k += 2) dl->AddLine(ring[k], ring[(k + 1) % 32], col(pal(C_THREAT), 0.8f), px(1.5f));
            }
        }
        float sx, sy;
        if (!w2s({loc.x, loc.y, loc.z + (veh ? 120 : 25)}, sx, sy) || sx < -60 || sx > W_ + 60 || sy < -40 || sy > H_ + 40)
            continue;
        Atom a;
        a.kind = 0;
        a.d = d;
        a.x = sx;
        a.y = sy;
        a.label = t.label;
        a.color = C_THREAT;
        a.big = true;
        a.icon = Icon::Hazard;
        a.veh = veh;
        a.wloc = loc;
        out.push_back(std::move(a));
    }
}

// ---------------- карточки ----------------
Ui::Card Ui::make_card(const std::vector<const Atom*>& g) {
    Card c;
    c.prio = 3;
    for (auto* a : g) c.prio = std::min(c.prio, a->kind);
    auto rarity_col = [&](const ItemRec& it, uint32_t def) -> uint32_t {
        if (it.upgrade && fl_.upgrades) return pal(C_UPGRADE);
        if (it.rarity == "Legendary") return pal(C_GOLD);
        if (it.rarity == "Rare") return pal(C_RARE);
        return def;
    };
    auto finish = [&](Card& k) {   // размеры; карточку не копируем
        if (k.form == 0) {
            k.w = pill_w(k.pl);
            k.h = pill_h();
        } else if (k.form == 1) {
            k.w = lcard_w(k.lc);
            k.h = lcard_h(k.lc);
        }
    };

    // ---- одна метка ----
    if (g.size() == 1) {
        const Atom& a = *g[0];
        if (a.kind == 2) {   // предмет — пилюля
            Pill p;
            const bool leg = a.it->rarity == "Legendary";
            p.icon = a.search ? Icon::Search : a.upg ? Icon::Upgrade : Icon::Diamond;
            p.color = a.search ? C_SEARCH : rarity_col(*a.it, C_STEEL);
            p.tint = a.search || a.upg || leg;
            p.filled = leg && !a.search && !a.upg;
            if (a.upg) p.tag = "АПГРЕЙД";
            p.name = cap_first(a.label);
            if (a.it->cost > 0) p.price = rub(a.it->cost);
            p.dist = meters(a.d);
            c.form = 0;
            c.pl = std::move(p);
            c.accent = p.color;
            c.leader = px(a.search || a.upg ? 18 : 12);
            finish(c);
            return c;
        }
        if (!a.inside.empty()) {   // закрытый шкаф: что внутри — прямо на метке
            LCard lc;
            lc.color = a.kind == 3 ? C_STEEL : pal(a.color);
            lc.icon = a.icon;
            lc.title = cap_first(a.label);
            lc.dist = meters(a.d);
            lc.sub = a.inside;
            float w = std::max(tw(f_semi_, px(12), lc.title) + tw(f_mono_, px(10), lc.dist) + px(54),
                               tw(f_reg_, px(10.5f), lc.sub) + px(24));
            lc.w = R(std::clamp(w, px(120), px(260)));
            c.form = 1;
            c.lc = std::move(lc);
            c.accent = lc.color;
            c.leader = px(14);
            finish(c);
            return c;
        }
        if (a.veh || a.icon == Icon::Safe || a.icon == Icon::Monument) {   // важное — карточка
            LCard lc;
            lc.color = pal(a.color);
            lc.title = cap_first(a.veh ? std::string_view("машина") : a.label);
            lc.dist = meters(a.d);
            lc.sub = a.sub;
            if (a.icon == Icon::Safe) lc.icon = Icon::Safe;
            if (a.veh) lc.chips.push_back({"опасность", pal(C_THREAT)});
            float w = tw(f_semi_, px(12), lc.title) + tw(f_mono_, px(10), lc.dist) + px(34);
            if (lc.icon != Icon::None) w += px(20);
            if (!lc.sub.empty()) w = std::max(w, tw(f_reg_, px(10.5f), lc.sub) + px(24));
            if (!lc.chips.empty()) w = std::max(w, px(150));
            lc.w = R(std::max(px(120), w));
            c.form = 1;
            c.lc = std::move(lc);
            c.accent = lc.color;
            c.leader = px(a.kind == 0 ? 22 : 16);
            finish(c);
            return c;
        }
        Pill p;   // ловушка, лифт, щиток, дверь, ящик — пилюля
        p.icon = a.icon;
        p.color = a.kind == 3 ? C_STEEL : pal(a.color);
        p.tint = a.kind == 0;
        p.name = cap_first(a.label);
        p.dist = meters(a.d);
        c.form = 0;
        c.pl = std::move(p);
        c.accent = p.color;
        c.leader = px(a.kind == 0 ? 22 : 12);
        finish(c);
        return c;
    }

    // ---- одинаковые не-предметы рядом («Шкаф ×3») — одна пилюля ----
    {
        bool same = true;
        double dmin = 1e18;
        for (auto* a : g) {
            if (a->kind == 2 || a->kind != g[0]->kind || a->label != g[0]->label || a->veh) same = false;
            dmin = std::min(dmin, a->d);
        }
        if (same) {
            Pill p;
            const Atom& a = *g[0];
            p.icon = a.icon;
            p.color = a.kind == 3 ? C_STEEL : pal(a.color);
            p.tint = a.kind == 0;
            p.name = cap_first(a.label);
            p.count = std::format("×{}", g.size());
            p.dist = meters(dmin);
            c.form = 0;
            c.pl = std::move(p);
            c.accent = p.color;
            c.leader = px(a.kind == 0 ? 22 : 12);
            finish(c);
            return c;
        }
    }

    // ---- куча и смешанное — карточка со строками ----
    c.form = 2;
    auto head = [&](const Atom& a, int n, double d) {
        Row r;
        r.t = Row::Head;
        r.icon = a.icon;
        r.color = a.kind == 3 ? C_STEEL : pal(a.color);
        r.text = a.upg ? "Апгрейд · " + cap_first(a.label) : cap_first(a.veh ? std::string_view("машина") : a.label);
        if (n > 1) r.count = std::format("×{}", n);
        r.right = meters(d);
        return r;
    };
    std::vector<const Atom*> items;
    for (auto* a : g)
        if (a->kind == 2) items.push_back(a);
    bool any_trap = false, any_search = false, any_upg = false;
    for (auto* a : g) {
        any_trap |= a->kind == 0;
        any_search |= a->search;
        any_upg |= a->upg;
    }
    c.style = any_trap ? 2 : any_search ? 1 : any_upg ? 3 : 0;
    c.leader = px(any_trap ? 22 : any_search || any_upg ? 18 : 12);

    struct G {
        int n;
        double d;
        const Atom* a;
    };
    std::vector<G> others;
    for (auto* a : g) {
        if (a->kind == 2) continue;
        auto it = std::find_if(others.begin(), others.end(),
                               [&](const G& x) { return x.a->kind == a->kind && x.a->label == a->label; });
        if (it == others.end())
            others.push_back({1, a->d, a});
        else
            ++it->n, it->d = std::min(it->d, a->d);
    }
    std::sort(others.begin(), others.end(), [](const G& x, const G& y) {
        return x.a->kind != y.a->kind ? x.a->kind < y.a->kind : x.d < y.d;
    });
    for (const auto& o : others)
        if (o.a->kind != 3) c.rows.push_back(head(*o.a, o.n, o.d));
    if (!items.empty()) {
        if (!c.rows.empty()) c.rows.push_back(Row{Row::Div});
        if (items.size() <= PILE_NAMED) {   // мало вещей — каждая своей строкой
            for (auto* a : items) {
                Row r;
                r.t = Row::Line;
                r.text = cap_first(a->it->label);
                r.color = a->search ? C_SEARCH : rarity_col(*a->it, T_TXT);
                r.right = meters(a->d);
                c.rows.push_back(r);
            }
        } else {   // куча: «7 предметов · 21 ₽ · 5 м», затем виды (апгрейды, искомые и редкие первыми)
            struct K {
                std::string name;
                int n = 0;
                const ItemRec* it = nullptr;
                bool found = false;
            };
            std::vector<K> ks;
            double dmin = 1e18;
            bool found = false;
            for (auto* a : items) {
                dmin = std::min(dmin, a->d);
                auto it = std::find_if(ks.begin(), ks.end(), [&](const K& k) { return k.name == a->it->label; });
                if (it == ks.end()) {
                    ks.push_back({a->it->label, 0, a->it, false});
                    it = ks.end() - 1;
                }
                ++it->n;
                if (a->search) it->found = found = true;
            }
            auto rank = [](const ItemRec* it) {
                if (it->upgrade) return -1;   // апгрейд в куче — первой строкой
                return it->rarity == "Legendary" ? 0 : it->rarity == "Rare" ? 1 : 2;
            };
            std::sort(ks.begin(), ks.end(), [&](const K& x, const K& y) {
                if (x.found != y.found) return x.found;
                if (rank(x.it) != rank(y.it)) return rank(x.it) < rank(y.it);
                if (x.it->cost != y.it->cost) return x.it->cost > y.it->cost;   // дорогое выше
                if (x.n != y.n) return x.n > y.n;
                return x.name < y.name;
            });
            const int ni = int(items.size());
            Row h;
            h.t = Row::Head;
            h.icon = found ? Icon::Search : Icon::Diamond;
            h.color = found ? C_SEARCH : T_TXT;
            h.text = std::format("{} {}", ni, plural(ni, "предмет", "предмета", "предметов"));
            int total = 0;
            for (auto* a : items) total += a->it->cost;
            if (total > 0) h.price = rub(total);   // сразу видно, стоит ли идти
            h.right = meters(dmin);
            c.rows.push_back(h);
            c.rows.push_back(Row{Row::Div});
            for (size_t k = 0; k < ks.size() && k < PILE_LINES; ++k) {
                Row r;
                r.t = Row::Line;
                r.text = cap_first(ks[k].name);
                r.color = ks[k].found ? C_SEARCH : rarity_col(*ks[k].it, T_TXT);
                if (ks[k].n > 1) r.right = std::format("×{}", ks[k].n);
                if (ks[k].it->cost > 0) r.right += (r.right.empty() ? "" : "  ") + rub(ks[k].it->cost);
                c.rows.push_back(r);
            }
            if (ks.size() > PILE_LINES) {
                Row r;
                r.t = Row::Sub;
                r.color = T_DESC;
                const int extra = int(ks.size()) - PILE_LINES;
                r.text = std::format("+ ещё {} {}", extra, plural(extra, "вид", "вида", "видов"));
                c.rows.push_back(r);
            }
        }
    }
    bool tail_div = !c.rows.empty();
    for (const auto& o : others)
        if (o.a->kind == 3) {
            if (tail_div) {
                c.rows.push_back(Row{Row::Div});
                tail_div = false;
            }
            c.rows.push_back(head(*o.a, o.n, o.d));
        }
    if (int(c.rows.size()) > MAX_BLOCK_LINES) {
        const int extra = int(c.rows.size()) - (MAX_BLOCK_LINES - 1);
        c.rows.resize(MAX_BLOCK_LINES - 1);
        Row r;
        r.t = Row::Sub;
        r.color = T_DESC;
        r.text = std::format("+ ещё {} строк", extra);
        c.rows.push_back(r);
    }
    c.accent = c.rows.empty() ? C_STEEL : c.rows[0].color;
    if (c.style == 2) c.accent = pal(C_THREAT);
    if (c.style == 1) c.accent = C_SEARCH;
    if (c.style == 3) c.accent = pal(C_UPGRADE);
    // размеры
    const float tsz = px(11.5f), lsz = px(11), dsz = px(10), ssz = px(10.5f);
    float w = 0, h = 0;
    for (auto& r : c.rows) {
        float rw = 0, rh = 0;
        switch (r.t) {
        case Row::Head:
            r.wt = tw(f_semi_, tsz, r.text);
            r.wc = r.count.empty() ? 0 : tw(f_med_, dsz, r.count);
            r.wp = r.price.empty() ? 0 : tw(f_mono_, dsz, r.price);
            r.wr = tw(f_mono_, dsz, r.right);
            rw = px(12) + px(7) + r.wt + (r.count.empty() ? 0 : px(5) + r.wc) + (r.price.empty() ? 0 : px(8) + r.wp) +
                 px(12) + r.wr;
            rh = px(20);
            break;
        case Row::Sub:
            r.wt = tw(f_reg_, ssz, r.text);
            rw = r.wt;
            rh = px(15);
            break;
        case Row::Line:
            r.wt = tw(f_reg_, lsz, r.text);
            r.wr = tw(f_mono_, dsz, r.right);
            rw = r.wt + px(16) + r.wr;
            rh = px(17);
            break;
        case Row::Div: rh = px(7); break;
        }
        w = std::max(w, rw);
        h += rh;
    }
    c.w = R(std::max(w + px(20), px(150)));
    c.h = R(h + px(12));
    return c;
}

void Ui::draw_card(ImDrawList* dl, const Card& c, float x, float y_anchor, const std::vector<const Atom*>& g) {
    // метка над объектом, к объекту — тонкая выноска и точка-якорь своего цвета
    const float y1 = y_anchor - c.leader, y0 = y1 - c.h;
    const float top = place(x - c.w / 2, y0, c.w, c.h + c.leader);
    const float x0 = R(x - c.w / 2), py0 = R(top), py1 = py0 + c.h;
    const float x1 = x0 + c.w;
    dl->AddLine(P(R(x) + 0.5f, py1), P(R(x) + 0.5f, R(y_anchor) - px(3)), col(c.accent, 0.55f), 1.0f);
    for (auto* a : g) {
        // в слитой метке ведём выноску к КАЖДОМУ объекту — иначе метка выглядит оторванной
        if (g.size() > 1) dl->AddLine(P(R(x) + 0.5f, py1), P(R(a->x), R(a->y) - px(3)), col(c.accent, 0.35f), 1.0f);
        // точка в пару пикселей: число сторон подбирает ImGui (по таблице, без синусов на каждую точку)
        dl->AddCircleFilled(P(R(a->x), R(a->y)), px(2.5f), col(C_PANEL, 0.75f), 0);
        dl->AddCircle(P(R(a->x), R(a->y)), px(2.5f), col(pal(a->color), 0.95f), 0, 1.0f);
    }
    if (c.form == 0) {
        pill(dl, x0, py0, c.pl);
        return;
    }
    if (c.form == 1) {
        lcard(dl, x0, py0, c.lc);
        return;
    }
    // карточка со строками
    const uint32_t border = c.style == 0 ? 0x343845 : c.accent;
    const float ba = c.style == 0 ? 1.0f : 0.6f;
    const uint32_t bg = c.style == 2 ? mix(T_GLASS, C_THREAT, 0.10f) : T_GLASS;
    dl->AddRectFilled(P(x0, py0), P(x1, py1), col(bg, 0.94f), px(8));
    dl->AddRect(P(x0 + 0.5f, py0 + 0.5f), P(x1 - 0.5f, py1 - 0.5f), col(border, ba), px(8), 0, 1.0f);
    const float tsz = px(11.5f), lsz = px(11), dsz = px(10), ssz = px(10.5f);
    const float padl = px(10), padr = px(10);
    float y = py0 + px(6);
    const uint32_t dist_col = c.style == 2 ? mix(C_THREAT, 0xffffff, 0.35f) : T_TXT2;
    for (const auto& r : c.rows) {
        switch (r.t) {
        case Row::Head: {
            const float rh = px(20), cy = y + rh / 2;
            icon(dl, r.icon, x0 + padl + px(6), cy, px(12), r.color);
            float tx = x0 + padl + px(12) + px(7);
            const uint32_t tcol = r.color == T_TXT || r.color == C_STEEL ? T_TXT : mix(r.color, 0xffffff, 0.55f);
            text(dl, f_semi_, tsz, tx, cy - tsz / 2 - px(1.5f), tcol, 1, r.text);
            tx += r.wt;
            if (!r.count.empty()) {
                tx += px(5);
                text(dl, f_med_, dsz, tx, cy - dsz / 2 - px(1.5f), T_TXT2, 1, r.count);
                tx += r.wc;
            }
            float rx = x1 - padr - r.wr;
            text(dl, f_mono_, dsz, rx, cy - dsz / 2 - px(1.5f), dist_col, 1, r.right);
            if (!r.price.empty()) {
                rx -= px(8) + r.wp;
                text(dl, f_mono_, dsz, rx, cy - dsz / 2 - px(1.5f), C_GOLD, 1, r.price);
            }
            y += rh;
            break;
        }
        case Row::Sub:
            text(dl, f_reg_, ssz, x0 + padl, y + px(1), r.color, 1, r.text);
            y += px(15);
            break;
        case Row::Line: {
            const float cy = y + px(8.5f);
            text(dl, f_reg_, lsz, x0 + padl, cy - lsz / 2 - px(1.5f), r.color, 1, r.text);
            text(dl, f_mono_, dsz, x1 - padr - r.wr, cy - dsz / 2 - px(1.5f), T_TXT2, 1, r.right);
            y += px(17);
            break;
        }
        case Row::Div:
            dl->AddLine(P(x0 + padl, R(y + px(3)) + 0.5f), P(x1 - padr, R(y + px(3)) + 0.5f), col(T_BAR), 1.0f);
            y += px(7);
            break;
        }
    }
}

// Подпись ищет свободное место рядом со своим объектом: сначала вверх, потом вниз.
// Если свободного нет — берём вариант с наименьшим перекрытием, чтобы текст не превращался в кашу.
float Ui::place(float x0, float y0, float w, float h) {
    if (!fl_.spread_labels) {   // разводить выключено — ставим ровно над объектом
        placed_.push_back({x0, y0, x0 + w, y0 + h});
        return y0;
    }
    // Занятые места разложены по сетке экрана: перекрытие считаем только с метками из тех же
    // клеток, а не со всеми (при «без огр.» их сотни, а вариантов места у каждой — до девяти).
    constexpr float CW = 128, CH = 64;
    const int gw = std::max(1, int(W_ / CW) + 1), gh = std::max(1, int(H_ / CH) + 1);
    if (gw != pgw_ || gh != pgh_) {
        pgw_ = gw, pgh_ = gh;
        pgrid_.assign(size_t(gw) * gh, {});
        pindexed_ = 0;
    }
    auto gx = [&](float x) { return std::clamp(int(std::floor(x / CW)), 0, pgw_ - 1); };
    auto gy = [&](float y) { return std::clamp(int(std::floor(y / CH)), 0, pgh_ - 1); };
    for (; pindexed_ < placed_.size(); ++pindexed_) {   // новые занятые места — в сетку
        const auto& p = placed_[pindexed_];
        for (int cy = gy(p[1]); cy <= gy(p[3]); ++cy)
            for (int cx = gx(p[0]); cx <= gx(p[2]); ++cx) pgrid_[size_t(cy) * pgw_ + cx].push_back(uint32_t(pindexed_));
    }
    pstamp_.resize(placed_.size(), 0);
    auto overlap = [&](float y) {
        const float x1 = x0 + w, y1 = y + h;
        if (++pgen_ == 0) {   // счётчик обошёл круг — старые отметки сбросить
            std::fill(pstamp_.begin(), pstamp_.end(), 0u);
            pgen_ = 1;
        }
        pids_.clear();
        for (int cy = gy(y); cy <= gy(y1); ++cy)
            for (int cx = gx(x0); cx <= gx(x1); ++cx)
                for (uint32_t id : pgrid_[size_t(cy) * pgw_ + cx])
                    if (pstamp_[id] != pgen_) {
                        pstamp_[id] = pgen_;
                        pids_.push_back(id);
                    }
        std::sort(pids_.begin(), pids_.end());   // складываем в том же порядке, что и полный перебор
        float area = 0;
        for (uint32_t id : pids_) {
            const auto& p = placed_[id];
            const float ox = std::min(x1, p[2]) - std::max(x0, p[0]);
            const float oy = std::min(y1, p[3]) - std::max(y, p[1]);
            if (ox > 0 && oy > 0) area += ox * oy;
        }
        return area;
    };
    const float step = h + px(3), lim = px(MAX_LABEL_SHIFT);
    float best = y0, best_area = overlap(y0);
    for (int k = 1; k <= 4 && best_area > 0; ++k) {
        for (const float cand : {y0 - step * k, y0 + step * k}) {
            if (std::fabs(cand - y0) > lim) continue;
            const float a = overlap(cand);
            if (a < best_area) {
                best_area = a;
                best = cand;
                if (a == 0) break;
            }
        }
    }
    placed_.push_back({x0, best, x0 + w, best + h});
    return best;
}

void Ui::draw_atoms(ImDrawList* dl, const std::vector<Atom>& atoms) {
    // атомы, чьи подписи налезли бы друг на друга, сливаются в ОДИН блок
    double tq = now_s();
    std::vector<const Atom*> by_d(atoms.size());
    for (size_t k = 0; k < atoms.size(); ++k) by_d[k] = &atoms[k];
    std::sort(by_d.begin(), by_d.end(), [](const Atom* a, const Atom* b) { return a->d < b->d; });
    std::vector<std::vector<const Atom*>> groups;
    groups.reserve(atoms.size());
    // Куча = вещи в пределах PILE_WORLD_R от первой вещи кучи. Кучи лежат в сетке с шагом 2R:
    // подходящая — только в 8 соседних ячейках, а не среди всех куч этажа (при «без огр.» их сотни).
    // Из подходящих берём самую раннюю — ровно как прежний перебор по порядку.
    size_t n_items = 0;
    for (const Atom* a : by_d) n_items += a->kind == 2;
    size_t cap = 16;
    while (cap < n_items * 2) cap <<= 1;
    static thread_local std::vector<uint64_t> hkey;   // ячейка сетки (открытая адресация)
    static thread_local std::vector<uint32_t> hhead;  // последняя куча в ячейке + 1 (0 — пусто)
    hkey.assign(cap, ~0ull);
    hhead.assign(cap, 0);
    std::vector<uint32_t> pile_next, pile_group;   // цепочка куч ячейки (номер + 1) и группа кучи
    constexpr double CELL = 2 * PILE_WORLD_R;
    auto cell = [](double v) { return int64_t(std::floor(v / CELL)); };
    auto key = [](int64_t x, int64_t y, int64_t z) {
        return (uint64_t(x & 0x1FFFFF) << 42) | (uint64_t(y & 0x1FFFFF) << 21) | uint64_t(z & 0x1FFFFF);
    };
    auto slot = [&](uint64_t k) {
        size_t i = size_t((k * 0x9E3779B97F4A7C15ull) >> 32) & (cap - 1);
        while (hkey[i] != ~0ull && hkey[i] != k) i = (i + 1) & (cap - 1);
        return i;
    };
    for (const Atom* ap : by_d) {
        const Atom& a = *ap;
        if (a.kind != 2) {
            groups.push_back({&a});
            continue;
        }
        // куча в пределах R: по каждой оси — ячейки отрезка [v-R, v+R], их одна или две
        const V3& w = a.wloc;
        uint32_t best = UINT32_MAX;
        for (int64_t x = cell(w.x - PILE_WORLD_R); x <= cell(w.x + PILE_WORLD_R); ++x)
            for (int64_t y = cell(w.y - PILE_WORLD_R); y <= cell(w.y + PILE_WORLD_R); ++y)
                for (int64_t z = cell(w.z - PILE_WORLD_R); z <= cell(w.z + PILE_WORLD_R); ++z) {
                    const size_t i = slot(key(x, y, z));
                    for (uint32_t p = hhead[i]; p; p = pile_next[p - 1])
                        if (p - 1 < best && dist3(w, groups[pile_group[p - 1]][0]->wloc) <= PILE_WORLD_R) best = p - 1;
                }
        if (best != UINT32_MAX) {
            groups[pile_group[best]].push_back(&a);
            continue;
        }
        const uint64_t k = key(cell(a.wloc.x), cell(a.wloc.y), cell(a.wloc.z));
        const size_t i = slot(k);
        hkey[i] = k;
        pile_next.push_back(hhead[i]);
        pile_group.push_back(uint32_t(groups.size()));
        hhead[i] = uint32_t(pile_next.size());
        groups.push_back({&a});
    }
    struct B {
        Card c;
        float x, y;
        float r[4];
    };
    auto block = [&](const std::vector<const Atom*>& g) {
        B b;
        const double tb = now_s();
        b.c = make_card(g);
        prof[8] += (now_s() - tb) * 1000;
        float sx = 0, sy = FLT_MAX;
        for (auto* a : g) sx += a->x, sy = std::min(sy, a->y);
        b.x = std::clamp(sx / g.size(), b.c.w / 2 + 4, W_ - b.c.w / 2 - 4);
        b.y = std::max(sy, b.c.h + b.c.leader + 4);
        b.r[0] = b.x - b.c.w / 2 - 2, b.r[1] = b.y - b.c.leader - b.c.h - 2, b.r[2] = b.x + b.c.w / 2 + 2, b.r[3] = b.y + 2;
        return b;
    };
    prof[10] += (now_s() - tq) * 1000;   // кучи
    tq = now_s();
    std::vector<B> blocks;
    blocks.reserve(groups.size());
    for (const auto& g : groups) blocks.push_back(block(g));
    prof[11] += (now_s() - tq) * 1000;   // карточки всех групп
    tq = now_s();
    // Слияние налезающих подписей в один блок двигает метку к СЕРЕДИНЕ группы — она оказывается
    // сбоку от самого объекта. Выключено «разводить подписи» — каждая метка строго над своим.
    for (int iter = 0; iter < 12 && fl_.spread_labels; ++iter) {
        const size_t n = groups.size();
        std::vector<size_t> parent(n);
        for (size_t i = 0; i < n; ++i) parent[i] = i;
        auto find = [&](size_t i) {
            while (parent[i] != i) i = parent[i] = parent[parent[i]];
            return i;
        };
        std::vector<size_t> order(n);
        for (size_t i = 0; i < n; ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return blocks[a].r[0] < blocks[b].r[0]; });
        bool merged = false;
        for (size_t k = 0; k < n; ++k) {   // «заметание» по x
            const auto& bi = blocks[order[k]].r;
            for (size_t m = k + 1; m < n; ++m) {
                const auto& bj = blocks[order[m]].r;
                if (bj[0] >= bi[2]) break;
                if (bi[1] < bj[3] && bj[1] < bi[3]) {
                    const size_t a = find(order[k]), b = find(order[m]);
                    if (a != b) {
                        parent[std::max(a, b)] = std::min(a, b);
                        merged = true;
                    }
                }
            }
        }
        if (!merged) break;
        // (корень, старая группа) по возрастанию — тот же порядок, что давала карта корень -> группы,
        // но без выделения памяти под каждый корень
        std::vector<std::pair<size_t, size_t>> members(n);
        for (size_t i = 0; i < n; ++i) members[i] = {find(i), i};
        std::sort(members.begin(), members.end());
        std::vector<std::vector<const Atom*>> ng;
        std::vector<B> nb;
        ng.reserve(n);
        nb.reserve(n);
        for (size_t a = 0; a < n;) {
            size_t b = a + 1;
            while (b < n && members[b].first == members[a].first) ++b;
            if (b - a == 1) {   // группа не менялась — карточка та же
                ng.push_back(std::move(groups[members[a].second]));
                nb.push_back(std::move(blocks[members[a].second]));
                a = b;
                continue;
            }
            std::vector<const Atom*> v;
            for (size_t k = a; k < b; ++k) v.insert(v.end(), groups[members[k].second].begin(), groups[members[k].second].end());
            std::sort(v.begin(), v.end(), [](const Atom* x, const Atom* y) { return x->d < y->d; });
            nb.push_back(block(v));
            ng.push_back(std::move(v));
            a = b;
        }
        groups.swap(ng);
        blocks.swap(nb);
    }
    prof[12] += (now_s() - tq) * 1000;   // слияние налезающих
    std::vector<size_t> idx(groups.size());
    for (size_t i = 0; i < idx.size(); ++i) idx[i] = i;
    std::stable_sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return blocks[a].c.prio < blocks[b].c.prio; });
    // «без огр.» + «Названия дальних» — подписываем и дальние (иначе только ближайшие 40 блоков)
    const size_t block_cap = (fl_.item_max >= 1e8 && fl_.far_names) ? 300 : size_t(MAX_LABEL_BLOCKS);
    if (idx.size() > block_cap) idx.resize(block_cap);
    const double td = now_s();
    for (size_t i : idx) draw_card(dl, blocks[i].c, blocks[i].x, blocks[i].y, groups[i]);
    prof[9] += (now_s() - td) * 1000;
}

// ============================== маршрут, стрелки, радар, тревога ==============================
void Ui::draw_route(ImDrawList* dl, const std::vector<ItemRec>& items) {
    // кучи в порядке «к ближайшей» от тебя; пересчёт раз в секунду — номера не прыгают
    if (now_ - route_t_ > 1.0) {
        route_t_ = now_;
        const double maxd = fl_.item_max;
        std::vector<std::pair<V3, int>> pts;
        for (const auto& it : items) {
            if (!item_vis(it) || dist(it.loc) > maxd) continue;
            auto p = std::find_if(pts.begin(), pts.end(), [&](auto& q) { return dist3(q.first, it.loc) <= PILE_WORLD_R; });
            if (p != pts.end())
                ++p->second;
            else
                pts.emplace_back(it.loc, 1);
        }
        route_.clear();
        V3 cur = cl_;
        while (!pts.empty() && route_.size() < ROUTE_MAX) {
            size_t bi = 0;
            for (size_t k = 1; k < pts.size(); ++k)
                if (dist3(cur, pts[k].first) < dist3(cur, pts[bi].first)) bi = k;
            route_.push_back(pts[bi]);
            cur = pts[bi].first;
            pts.erase(pts.begin() + bi);
        }
    }
    bool have_prev = false;
    ImVec2 prev;
    std::vector<std::pair<ImVec2, int>> marks;
    for (size_t n = 0; n < route_.size(); ++n) {
        const V3& l = route_[n].first;
        float sx, sy;
        const bool ok = w2s({l.x, l.y, l.z + 10}, sx, sy);
        if (ok && have_prev) dashed(dl, prev, P(sx, sy), col(C_GOLD, 0.8f), px(1.5f), px(2), px(7));
        have_prev = ok;
        prev = P(sx, sy);
        if (ok && sx > 0 && sx < W_ && sy > 0 && sy < H_) marks.emplace_back(P(sx, sy), int(n + 1));
    }
    for (auto [p, n] : marks) {
        const float r = px(7.5f);
        dl->AddCircleFilled(p, r, col(T_CARD, 0.95f), 24);
        dl->AddCircle(p, r, col(C_GOLD), 24, 1.0f);
        const std::string s = std::to_string(n);
        text(dl, f_mono_semi_, px(9), p.x - tw(f_mono_semi_, px(9), s) / 2, p.y - px(6), C_GOLD, 1, s);
    }
}

void Ui::draw_arrows(ImDrawList* dl, const Snapshot& snap) {
    struct T {
        V3 loc;
        std::string label;
        uint32_t color;
    };
    std::vector<T> targets;
    for (const auto& c : snap.containers) {
        if (c.style.prio >= 2 || c.lever || !grp(c.group)) continue;   // сейфы, щитки, монументы, двери
        if (proc_ && flags_done(*proc_, c.flags)) continue;
        targets.push_back({c.loc, c.style.label, c.style.color});
    }
    if (fl_.elevator)
        for (const auto& e : snap.elevators) targets.push_back({e.loc, e.car ? "машина" : "лифт", C_OBJ});
    const std::string search = fl_.search;
    if (!search.empty()) {
        const ItemRec* best = nullptr;
        for (const auto& it : snap.items)
            if (it.label == search && (!best || dist(it.loc) < dist(best->loc))) best = &it;
        if (best) targets.push_back({best->loc, best->label, C_SEARCH});
    }
    if (fl_.upgrades) {   // апгрейды — к каждому своя стрелка, их на этаже единицы
        int n = 0;
        for (const auto& it : snap.items)
            if (it.upgrade && n++ < 4) targets.push_back({it.loc, it.label, C_UPGRADE});
    }
    for (const auto& w : wps_) targets.push_back({w.loc, std::format("метка {}", w.id), acc()});
    if (fl_.arrow_enemies && fl_.enemies)
        for (const auto& c : snap.enemies) {
            const V3 loc = r_loc(c);
            if (dist(loc) <= ARROW_ENEMY_DIST && (fl_.animals || !c.animal))
                targets.push_back({loc, c.name.empty() ? "враг" : c.name, c.animal ? C_ANIMAL : C_THREAT});
        }
    // цели в одном направлении (±7°) объединяются
    struct Gp {
        double ang, dx, dy;
        std::vector<std::pair<std::string, double>> labels;
        uint32_t color;
    };
    std::vector<Gp> groups;
    for (const auto& t : targets) {
        float sx, sy;
        if (w2s(t.loc, sx, sy) && sx > 0 && sx < W_ && sy > 0 && sy < H_) continue;   // в кадре — там своя подпись
        const V3 cs = cam_space(t.loc);
        double dx = cs.x, dy = -cs.y;
        if (cs.z <= 0 && std::fabs(dx) < 1 && std::fabs(dy) < 1) dx = 0, dy = 1;   // ровно за спиной — вниз
        const double n = std::hypot(dx, dy);
        if (n <= 0) continue;
        dx /= n, dy /= n;
        const double ang = std::atan2(dy, dx), d = dist(t.loc);
        auto g = std::find_if(groups.begin(), groups.end(), [&](const Gp& q) {
            return std::fabs(std::remainder(q.ang - ang, 2 * PI)) < 7 * PI / 180;
        });
        if (g != groups.end())
            g->labels.emplace_back(t.label, d);
        else
            groups.push_back({ang, dx, dy, {{t.label, d}}, pal(t.color)});
    }
    std::vector<std::array<float, 4>> used;
    if (fl_.radar && !menu_open) used.push_back({px(16), px(16), px(232), px(232)});   // радар не закрывать
    int shown = 0;
    for (auto& g : groups) {
        if (++shown > 10) break;
        std::sort(g.labels.begin(), g.labels.end(), [](auto& a, auto& b) { return a.second < b.second; });
        Pill p;
        p.color = g.color;
        p.name = cap_first(g.labels[0].first);
        if (g.labels.size() > 1) p.count = std::format("+{}", g.labels.size() - 1);
        p.dist = meters(g.labels[0].second);
        // слева/справа — шеврон с внешней стороны пилюли; сверху/снизу — шеврон за пилюлей
        const double cx = W_ / 2.0, cy = H_ / 2.0;
        Pill ps = p;
        ps.chev_left = true;
        const float wside = pill_w(ps), wtop = pill_w(p), h = pill_h() + px(4);
        const double tx = g.dx ? (cx - wside / 2 - px(14)) / std::fabs(g.dx) : 1e9;
        const float mbot = px(96), mtop = px(30);   // снизу — панель предметов игры
        const double ty = g.dy ? (cy - h / 2 - (g.dy > 0 ? mbot : mtop)) / std::fabs(g.dy) : 1e9;
        const bool side = tx < ty;   // упёрлись в левый/правый край
        const float w = side ? wside : wtop;
        const float pxc = float(cx + g.dx * std::min(tx, ty)), pyc = float(cy + g.dy * std::min(tx, ty));
        float x0 = std::clamp(pxc - w / 2, px(14), W_ - w - px(14)), y0 = std::clamp(pyc - h / 2, mtop, H_ - h - mbot);
        for (int k = 0; k < 12; ++k) {   // не налезать на соседние стрелки и радар
            bool hit = false;
            for (const auto& u : used)
                if (x0 < u[2] && x0 + w > u[0] && y0 < u[3] && y0 + h + px(18) > u[1]) hit = true;
            if (!hit) break;
            if (side)
                y0 += (g.dy >= 0 ? 1 : -1) * (h + px(6));
            else
                x0 += (g.dx >= 0 ? 1 : -1) * (w + px(6));
        }
        used.push_back({x0, y0, x0 + w, y0 + h + (side ? 0 : px(16))});
        if (side) {
            if (g.dx > 0)
                p.chev_right = true;
            else
                p.chev_left = true;
            pill(dl, x0, y0, p);
        } else {
            pill(dl, x0, y0, p);
            const float chy = g.dy > 0 ? y0 + pill_h() + px(9) : y0 - px(9);
            chevron(dl, x0 + w / 2, chy, 0, g.dy > 0 ? 1.f : -1.f, px(5), col(g.color), px(2));
        }
    }
}

void Ui::draw_radar(ImDrawList* dl, const Snapshot& snap) {
    // вид сверху, ты в центре, взгляд — вверх; пустая точка — другой ярус (выше/ниже 3.5 м)
    const double rng = fl_.radar_range;
    const float D = px(196), Rr = D / 2, x0 = px(24), y0 = px(24);
    const ImVec2 c = P(x0 + Rr, y0 + Rr);
    const uint32_t ac = acc_out(0x7b8cff);
    dl->AddCircleFilled(c, Rr, col(C_PANEL, 0.86f), 96);
    dl->AddCircle(c, Rr - 0.5f, col(T_CARD_LINE), 96, 1.0f);
    // сектор обзора
    const float half = float(fov_ * PI / 360);
    dl->PathLineTo(c);
    dl->PathArcTo(c, Rr - px(4), float(-PI / 2) - half, float(-PI / 2) + half, 24);
    dl->PathFillConvex(col(ac, 0.10f));
    dl->AddCircle(c, Rr * 2 / 3, col(0xffffff, 0.05f), 72, 1.0f);
    dl->AddCircle(c, Rr / 3, col(0xffffff, 0.05f), 48, 1.0f);
    dl->AddLine(P(c.x, y0 + px(8)), P(c.x, y0 + D - px(8)), col(0xffffff, 0.035f));
    dl->AddLine(P(x0 + px(8), c.y), P(x0 + D - px(8), c.y), col(0xffffff, 0.035f));
    const double fx = std::cos(yaw_), fy = std::sin(yaw_), rx = -std::sin(yaw_), ry = std::cos(yaw_);
    const double k = (Rr - px(6)) / rng;
    enum Shape { Dot, Ring, Tri, Diam, Square, Up };
    auto put = [&](const V3& l, uint32_t clr, float r, Shape sh, bool clamp, bool halo = false) {
        const double dx = l.x - cl_.x, dy = l.y - cl_.y;
        double pxv = dx * rx + dy * ry, pyv = dx * fx + dy * fy;
        const double dd = std::hypot(pxv, pyv);
        if (dd > rng) {
            if (!clamp) return;
            pxv = pxv / dd * rng, pyv = pyv / dd * rng;
        }
        const ImVec2 p = P(float(c.x + pxv * k), float(c.y - pyv * k));
        const bool other = std::fabs(l.z - cl_.z) > 350;
        const ImU32 u = col(clr);
        r = px(r);
        switch (other && sh != Up ? Ring : sh) {
        case Dot: dl->AddCircleFilled(p, r, u, 12); break;
        case Ring: dl->AddCircle(p, r, u, 12, px(1.6f)); break;
        case Tri: dl->AddTriangleFilled(P(p.x, p.y - r * 1.2f), P(p.x + r, p.y + r * 0.8f), P(p.x - r, p.y + r * 0.8f), u); break;
        case Diam: dl->AddQuadFilled(P(p.x, p.y - r), P(p.x + r, p.y), P(p.x, p.y + r), P(p.x - r, p.y), u); break;
        case Square: dl->AddRectFilled(P(p.x - r, p.y - r * 0.8f), P(p.x + r, p.y + r * 0.8f), u, px(2)); break;
        case Up:   // апгрейд — двойная галка
            chevron(dl, p.x, p.y - r * 0.45f, 0, -1, r * 0.8f, u, px(1.6f));
            chevron(dl, p.x, p.y + r * 0.45f, 0, -1, r * 0.8f, u, px(1.6f));
            break;
        }
        if (halo && !other) dl->AddCircle(p, r * 2, col(clr, 0.30f), 16, 1.0f);
    };
    const std::string search = fl_.search;
    if (fl_.radar_loot)
        for (const auto& ct : snap.containers)
            if (ct.style.prio >= 2 && grp(ct.group)) put(ct.loc, C_STEEL, 2.2f, Dot, false);
    for (const auto& it : snap.items) {
        if (!search.empty() && it.label == search)
            put(it.loc, C_SEARCH, 3, Dot, true);
        else if (it.upgrade && fl_.upgrades)
            put(it.loc, pal(C_UPGRADE), 4, Up, true);
        else if (fl_.items && (it.rarity == "Rare" || it.rarity == "Legendary"))
            put(it.loc, pal(it.rarity == "Rare" ? C_RARE : C_GOLD), 2.5f, Dot, false);
    }
    for (const auto& ct : snap.containers) {
        if (ct.style.prio >= 2 || ct.lever || !grp(ct.group)) continue;
        if (ct.style.icon == Icon::Safe) put(ct.loc, pal(C_GOLD), 4, Diam, false);
        else if (ct.style.icon == Icon::Monument) put(ct.loc, pal(C_MONU), 4.5f, Ring, false);
        else put(ct.loc, pal(ct.style.color), 3, Dot, false);
    }
    if (fl_.traps)
        for (const auto& t : snap.traps) {
            if (!grp(t.group)) continue;
            if (t.group == "t_vehicle")
                put(r_loc(t), pal(C_THREAT), 4.5f, Square, true, true);
            else
                put(t.loc, pal(C_THREAT), 3.2f, Tri, false);
        }
    if (fl_.elevator)
        for (const auto& e : snap.elevators) put(e.loc, C_OBJ, 4.5f, Square, true);
    for (const auto& w : wps_) put(w.loc, acc(), 4, Diam, true);
    if (fl_.players)
        for (const auto& p : snap.players) put(r_loc(p), pal(C_FRIEND), 4, Ring, false);
    for (const auto& e : snap.enemies) {
        if (!(e.animal ? fl_.animals : fl_.enemies)) continue;
        put(r_loc(e), pal(e.animal ? C_ANIMAL : C_THREAT), 4, Dot, false, true);
    }
    // ты — стрелка цвета акцента
    const float a = px(6);
    dl->AddTriangleFilled(P(c.x, c.y - a * 1.5f), P(c.x + a, c.y + a * 0.9f), P(c.x, c.y + a * 0.35f), col(ac));
    dl->AddTriangleFilled(P(c.x, c.y - a * 1.5f), P(c.x, c.y + a * 0.35f), P(c.x - a, c.y + a * 0.9f), col(ac));
    const std::string rs = std::format("{} м", int(rng / 100));
    const float rw = tw(f_mono_, px(10), rs) + px(12), rh = px(17);
    const float bx = x0 + D - rw + px(4), by = y0 + D - rh - px(4);
    plate(dl, bx, by, bx + rw, by + rh, T_CARD, 1.0f, T_CARD_LINE, 1.0f, 6);
    text(dl, f_mono_, px(10), bx + px(6), by + rh / 2 - px(6.5f), T_TXT2, 1, rs);
}

void Ui::draw_alert(ImDrawList* dl, const Snapshot& snap) {
    // враг ближе заданного, машина рядом или ловушка прямо по ходу — плашка сверху и тонкая рамка (без звука)
    const double lim = fl_.alert_dist;
    std::string title, who;
    double best = 1e18;
    bool trap = false;
    if (fl_.enemies || fl_.animals)
        for (const auto& c : snap.enemies) {
            if (!(c.animal ? fl_.animals : fl_.enemies)) continue;
            if (!r_alive(c.slot, c.obj)) continue;
            float hp, mx;
            r_hp(c, hp, mx);
            if (hp <= 0) continue;
            const double d = dist(r_loc(c));
            if (d <= lim && d < best) {
                best = d;
                who = c.name.empty() ? "враг" : c.name;
            }
        }
    if (!who.empty()) {
        title = "ВРАГ РЯДОМ";
    } else {
        const double fl = std::hypot(fwd_.x, fwd_.y);
        for (const auto& t : snap.traps) {
            if (!(fl_.traps && grp(t.group))) continue;
            const V3 l = r_loc(t);
            const double dx = l.x - cl_.x, dy = l.y - cl_.y, hd = std::hypot(dx, dy);
            if (t.group == "t_vehicle") {   // машина задавит и сбоку, и со спины
                if (hd > fl_.veh_alert || std::fabs(l.z - cl_.z) > 400) continue;
                title = "МАШИНА РЯДОМ";
                who.clear();
                best = hd;
                trap = true;
                break;
            }
            if (hd > ALERT_TRAP_DIST || std::fabs(l.z - cl_.z) > 300) continue;
            const double cosang = (dx * fwd_.x + dy * fwd_.y) / (fl ? fl : 1) / (hd ? hd : 1);
            if (hd < 120 || cosang > 0.6) {   // под ногами или прямо по ходу
                title = "ЛОВУШКА ВПЕРЕДИ";
                who = t.label;
                best = hd;
                trap = true;
                break;
            }
        }
    }
    if (title.empty()) {
        alert_on_ = false;
        return;
    }
    alert_on_ = true;
    const uint32_t th = pal(C_THREAT);
    const float pulse = 0.70f + 0.30f * float(std::sin(now_ * 6.0));
    dl->AddRect(P(1, 1), P(W_ - 1, H_ - 1), col(th, 0.55f * pulse), 0, 0, px(2));
    // плашка сверху по центру
    const std::string name = who.empty() ? std::string() : cap_first(who);
    const std::string ds = trap ? std::format("{:.1f} м", best / 100) : std::format("{:.0f} м", best / 100);
    const float t1 = px(11.5f), nsz = px(11), dsz = px(11);
    const float h = px(36);
    const float w = px(14) + px(15) + px(10) + tw(f_bold_, t1, title, 0.08f) + px(18) +
                    (name.empty() ? 0 : tw(f_med_, nsz, name) + px(8)) + tw(f_mono_, dsz, ds) + px(16);
    const float x0 = R(W_ / 2 - w / 2), y0 = px(20), cy = y0 + h / 2;
    dl->AddRectFilled(P(x0, y0), P(x0 + w, y0 + h), col(mix(T_GLASS, th, 0.18f), 0.94f), h / 2);
    dl->AddRect(P(x0 + 0.5f, y0 + 0.5f), P(x0 + w - 0.5f, y0 + h - 0.5f), col(th, 0.7f), h / 2, 0, 1.0f);
    icon(dl, Icon::Hazard, x0 + px(14) + px(7.5f), cy, px(15), th);
    float x = x0 + px(14) + px(15) + px(10);
    text(dl, f_bold_, t1, x, cy - t1 / 2 - px(1.5f), mix(th, 0xffffff, 0.72f), 1, title, 0.08f);
    x += tw(f_bold_, t1, title, 0.08f) + px(18);
    if (!name.empty()) {
        text(dl, f_med_, nsz, x, cy - nsz / 2 - px(1.5f), T_TXT_SOFT, 1, name);
        x += tw(f_med_, nsz, name) + px(8);
    }
    text(dl, f_mono_, dsz, x, cy - dsz / 2 - px(1.5f), mix(th, 0xffffff, 0.35f), 1, ds);
}

// ============================== автоподбор ==============================
// В движок не лезем: если нужный предмет совсем рядом и он ближе всего остального,
// просим хозяина нажать ту же клавишу взаимодействия, что нажал бы игрок.
void Ui::autoloot_tick(const Snapshot& snap) {
    if (map_open) return;
    // Автосбор (своя игра / свой хост, внутренний режим): нужные вещи в радиусе собираем
    // штатной функцией игры — вещь не двигается, наводиться и жать E не нужно.
    if (fl_.autoloot && snap.host && snap.can_tp && !fl_.loot_kinds.empty() && !menu_open) {
        // держим текущую цель, пока жива; иначе берём ближайшую нужную в радиусе
        const ItemRec* target = nullptr;
        if (mag_obj_)
            for (const auto& it : snap.items)
                if (it.obj == mag_obj_ && r_alive(it.slot, it.obj)) target = &it;
        if (!target) {
            mag_obj_ = 0;
            double best = fl_.magnet_r;
            for (const auto& it : snap.items) {
                if (it.in_closed || !fl_.loot_kinds.contains(it.label)) continue;
                if (auto s = mag_skip_.find(it.obj); s != mag_skip_.end() && s->second > now_) continue;
                const double d = dist(r_loc(it));
                if (d < best) best = d, target = &it;
            }
            if (!target) {
                if (mag_skip_.size() > 256) mag_skip_.clear();
                return;
            }
            mag_obj_ = target->obj;
            mag_t_ = now_;   // когда начали тянуть именно эту вещь
            mag_try_ = 0;
        }
        // Просим игру собрать вещь ЕЁ ЖЕ функцией подбора: ничего не двигаем и E не жмём.
        if (now_ - mag_pull_t_ > 0.25) {
            mag_pull_t_ = now_;
            want_pick = true;
            pick_obj = mag_obj_;
            loot_what = target->label;
            // сканер тикает раз в 0.5 с, а подбор — два его шага: даём вещи ~2 с, потом откладываем
            if (++mag_try_ >= 8) {   // игра не отдаёт (места нет, в контейнере) — отложить на 12 с
                mag_skip_[mag_obj_] = now_ + 12;
                mag_obj_ = 0;
            }
        }
        return;
    }
    mag_obj_ = 0;
    // Клиент (и где нет штатного подбора хоста): «взаимодействовать» с нужной вещью — событием своей пешке,
    // как это делает сама игра по E. Без прицела и без поворота взгляда; дальность — как у игры.
    if (fl_.autoloot && !fl_.loot_kinds.empty() && snap.ev_fn && !menu_open) {
        // бой: подбор играет анимацию и блокирует удары — пока жмёшь ЛКМ/ПКМ и ещё 1.5 с после, не подбираем
        if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) || (GetAsyncKeyState(VK_RBUTTON) & 0x8000)) combat_t_ = now_;
        if (now_ - combat_t_ < 1.5) return;
        // следующую вещь — как только своя способность сбора освободилась (анимация и откат закончились)
        if (proc_)
            for (const BoolRecipe& b : snap.collect_busy)
                if (read_flag(*proc_, b)) return;
        if (now_ - loot_t_ < 0.15) return;   // способность ещё не успела начаться после прошлого запроса
        // Дальность. Своя «Дальность взаимодействия» есть только у своей копии способности; когда хостит друг,
        // подбор проверяет его копия — с обычной дальностью игры (5 м), дальше сервер отказывает.
        const double game_reach = snap.ia_range > 150 ? snap.ia_range - 60.0 : 430.0;
        const double reach = snap.host ? game_reach : std::min(game_reach, 450.0);
        const ItemRec* target = nullptr;
        double best = reach;
        for (const auto& it : snap.items) {
            // «внутри закрытого» не пропускаем: у клиента лут выпадает только при открытии, а вещь у шкафа,
            // который оверлей ещё считает закрытым, — уже выпавшая; не возьмётся — отложится сама
            if (!fl_.loot_kinds.contains(it.label) || !r_alive(it.slot, it.obj)) continue;   // уже подобрана — мимо
            if (auto s2 = pick_tries_.find(it.obj); s2 != pick_tries_.end() && s2->second.first > now_) continue;
            const double d = dist(r_loc(it));
            if (d < best) best = d, target = &it;
        }
        if (pick_tries_.size() > 512) pick_tries_.clear();
        if (!target) return;
        auto& tr = pick_tries_[target->obj];
        if (++tr.second >= 3) tr = {now_ + 4.0, 0};   // не берётся (полный рюкзак, за стеной) — ненадолго отложить
        want_collect = target->obj;
        loot_what = target->label;
        loot_t_ = now_;
        return;
    }
    if (now_ - loot_t_ < 0.45) return;
    constexpr double REACH = 220.0;   // дальше игра всё равно не даст поднять
    // что-то другое ближе — нажатие уйдёт не туда
    auto nothing_closer = [&](const void* self, double d) {
        for (const auto& it : snap.items)
            if (&it != self && dist(r_loc(it)) < d - 10.0) return false;
        for (const auto& c : snap.containers)
            if (&c != self && grp(c.group) && !r_cont_gone(c) && dist(r_loc(c)) < d - 10.0) return false;
        return true;
    };
    if (fl_.autoloot && !fl_.loot_kinds.empty()) {
        const ItemRec* target = nullptr;
        double best = REACH;
        for (const auto& it : snap.items) {
            const double d = dist(r_loc(it));
            if (d < best && fl_.loot_kinds.contains(it.label)) best = d, target = &it;
        }
        if (target && nothing_closer(target, best)) {
            loot_t_ = now_;
            want_vk = 'E';
            loot_what = target->label;
            return;
        }
    }
    // автооткрытие: закрытый шкаф/холодильник/полка вплотную; на шкаф — не больше двух нажатий
    if (fl_.autoopen) {
        const ContRec* target = nullptr;
        double best = 180.0;
        for (const auto& c : snap.containers) {
            if (c.group != "c_locker" && c.group != "c_fridge" && c.group != "c_shelf") continue;
            if (!grp(c.group) || r_cont_gone(c)) continue;
            const auto o = opened_.find(c.obj);
            if (o != opened_.end() && (o->second.second >= 2 || now_ - o->second.first < 4.0)) continue;
            const double d = dist(r_loc(c));
            if (d < best) best = d, target = &c;
        }
        if (target && nothing_closer(target, best)) {
            auto& o = opened_[target->obj];
            o = {now_, o.second + 1};
            loot_t_ = now_;
            want_vk = 'E';
            loot_what = "открыть";
        }
    }
    if (opened_.size() > 512) opened_.clear();
}

// ============================== свои метки ==============================
void Ui::add_waypoint() {
    if (wps_.size() >= 9) wps_.erase(wps_.begin());
    wps_.push_back({{cl_.x, cl_.y, cl_.z - 150}, wp_next_});
    toast_local = std::format("Метка {} поставлена", wp_next_);
    toast_local_t = now_;
    ++wp_next_;
}

void Ui::draw_waypoints(ImDrawList* dl) {
    for (const auto& w : wps_) {
        float sx, sy;
        if (!w2s({w.loc.x, w.loc.y, w.loc.z + 20}, sx, sy) || sx < -60 || sx > W_ + 60 || sy < -40 || sy > H_ + 40) continue;
        Pill p;
        p.icon = Icon::Diamond;
        p.color = acc();
        p.tint = true;
        p.name = std::format("Метка {}", w.id);
        p.dist = meters(dist(w.loc));
        const float pw = pill_w(p), lead = px(16);
        const float top = place(sx - pw / 2, sy - lead - pill_h(), pw, pill_h() + lead);
        dl->AddLine(P(R(sx) + 0.5f, top + pill_h()), P(R(sx) + 0.5f, R(sy) - px(3)), col(acc(), 0.6f), 1.0f);
        dl->AddCircle(P(R(sx), R(sy)), px(3.5f), col(acc()), 16, px(1.5f));
        pill(dl, sx - pw / 2, top, p);
    }
}

// ============================== новая карта ==============================
// Номер этажа у клиента часто не читается (-1), поэтому смену карты видим по самому уровню (Outer своей
// пешки) и, на всякий случай, по объектам: на новой карте почти все контейнеры и ловушки — другие.
void Ui::new_level() {
    wps_.clear();
    wp_next_ = 1;
    crumbs_.clear();
    deaths_.clear();
    zhist_.clear();
    last_hp_ = -1;
    pick_tries_.clear();
    mag_skip_.clear();
    opened_.clear();
}

void Ui::level_watch(const Snapshot& snap) {
    if (snap.level && lvl_level_ && snap.level != lvl_level_) {
        new_level();
        lvl_objs_.clear();
    }
    if (snap.level) lvl_level_ = snap.level;
    if (now_ - lvl_t_ < 1.0) return;
    lvl_t_ = now_;
    std::vector<uint64_t> cur;
    for (const auto& c : snap.containers) cur.push_back(c.obj);
    for (const auto& t : snap.traps) cur.push_back(t.obj);
    if (cur.size() < 5) return;   // загрузка — не решаем
    size_t same = 0;
    for (uint64_t o : cur) same += lvl_objs_.contains(o);
    if (!lvl_objs_.empty() && same * 10 < cur.size()) {   // знакомых меньше 10% — другая карта
        new_level();
        lvl_objs_.clear();
    }
    lvl_objs_.insert(cur.begin(), cur.end());
    if (lvl_objs_.size() > 20000) lvl_objs_ = std::unordered_set<uint64_t>(cur.begin(), cur.end());
}

// ============================== свой след и смерти ==============================
// Хлебные крошки: точка каждые 1.5 м пути (по камере, на уровне пола). Смерть: здоровье упало до нуля —
// метка на месте; причина — по тому, что было рядом: резкий спуск за 3 с, ловушка вплотную, враг рядом.
void Ui::track_self(const Snapshot& snap) {
    const V3 me{cl_.x, cl_.y, cl_.z - 150};
    if (fl_.crumbs && (crumbs_.empty() || dist3(crumbs_.back(), me) > 150)) {
        crumbs_.push_back(me);
        if (crumbs_.size() > 4000) crumbs_.erase(crumbs_.begin(), crumbs_.begin() + 1000);
    }
    zhist_.push_back({now_, cl_.z});
    while (!zhist_.empty() && now_ - zhist_.front().first > 3.0) zhist_.pop_front();
    if (!proc_ || !snap.trainer.hp_cur) {
        last_hp_ = -1;
        return;
    }
    const float hp = proc_->f32(snap.trainer.hp_cur);
    if (!std::isfinite(hp)) return;
    if (fl_.deaths && last_hp_ > 0 && hp <= 0) {
        double zmax = cl_.z;
        for (const auto& [t, z] : zhist_) zmax = std::max(zmax, z);
        const TrapRec* trap = nullptr;
        double tb = 350;
        for (const auto& t : snap.traps)
            if (const double d = dist(r_loc(t)); d < tb) tb = d, trap = &t;
        const CharRec* foe = nullptr;
        double fb = 450;
        for (const auto& e : snap.enemies)
            if (r_alive(e.slot, e.obj))
                if (const double d = dist(r_loc(e)); d < fb) fb = d, foe = &e;
        std::string cause = "причина неизвестна";
        if (zmax - cl_.z > 600)
            cause = "падение";
        else if (trap)
            cause = trap->label.empty() ? std::string("ловушка") : trap->label;
        else if (foe)
            cause = foe->name.empty() ? std::string(foe->animal ? "зверь" : "враг") : foe->name;
        deaths_.push_back({me, cause, local_time("%H:%M")});
        if (deaths_.size() > 20) deaths_.erase(deaths_.begin());
        toast_local = "Место смерти отмечено: " + cause;
        toast_local_t = now_;
    }
    last_hp_ = hp;
}

void Ui::draw_crumbs(ImDrawList* dl) {
    if (!fl_.crumbs || crumbs_.size() < 2) return;
    const uint32_t c = acc_out(0x7b8cff);
    double len = 0;   // пройдено от свежего конца назад
    ImVec2 prev;
    bool have = false;
    for (size_t i = crumbs_.size(); i-- > 0;) {
        if (i + 1 < crumbs_.size()) len += dist3(crumbs_[i], crumbs_[i + 1]);
        if (len > fl_.crumb_len) break;
        const double d = dist(crumbs_[i]);
        float sx, sy;
        if (d > 6000 || !w2s(crumbs_[i], sx, sy)) {
            have = false;
            continue;
        }
        // светится и «дышит»: волна бежит по следу назад — туда, откуда пришёл
        const float wave = 0.65f + 0.35f * float(std::sin(now_ * 4.0 + double(i) * 0.45));
        const float a = std::clamp(1.f - float(d / 6000), 0.15f, 1.f) * wave;
        const float r = px(3.f) * std::clamp(float(900.0 / std::max(d, 1.0)), 0.45f, 1.4f);
        if (have) dl->AddLine(prev, P(sx, sy), col(c, a * 0.3f), px(1.2f));
        dl->AddCircleFilled(P(sx, sy), r * 2.4f, col(c, a * 0.12f), 12);
        dl->AddCircleFilled(P(sx, sy), r, col(mix(c, 0xffffff, 0.35f), a), 10);
        prev = P(sx, sy);
        have = true;
    }
}

void Ui::draw_deaths(ImDrawList* dl) {
    if (!fl_.deaths) return;
    for (const auto& dd : deaths_) {
        float sx, sy;
        if (!w2s(dd.loc, sx, sy) || sx < -60 || sx > W_ + 60 || sy < -40 || sy > H_ + 40) continue;
        const uint32_t c = 0xd6d9e0;
        const float r = px(5);
        dl->AddLine(P(sx - r, sy - r), P(sx + r, sy + r), col(c), px(2));
        dl->AddLine(P(sx + r, sy - r), P(sx - r, sy + r), col(c), px(2));
        Pill p;
        p.icon = Icon::Hazard;
        p.color = c;
        p.tag = "R.I.P.";
        p.name = cap_first(dd.cause);
        p.count = dd.time;
        p.dist = meters(dist(dd.loc));
        const float pw = pill_w(p), lead = px(16);
        const float top = place(sx - pw / 2, sy - lead - pill_h(), pw, pill_h() + lead);
        dl->AddLine(P(R(sx) + 0.5f, top + pill_h()), P(R(sx) + 0.5f, R(sy) - r - px(2)), col(c, 0.5f), 1.0f);
        pill(dl, sx - pw / 2, top, p);
    }
}

// ============================== босс ==============================
void Ui::draw_boss(ImDrawList* dl, const Snapshot& snap) {
    if (!fl_.boss_bar) return;
    const CharRec* best = nullptr;
    float bhp = 0, bmx = 0;
    double bd = 1e18;
    for (const auto& c : snap.enemies) {
        if (!c.boss || !r_alive(c.slot, c.obj)) continue;
        float hp, mx;
        r_hp(c, hp, mx);
        if (hp <= 0) continue;
        const double d = dist(r_loc(c));
        if (d < bd) bd = d, best = &c, bhp = hp, bmx = mx;
    }
    if (!best) return;
    const uint32_t th = pal(C_THREAT);
    const float w = px(460), h = px(52), x0 = R(W_ / 2 - w / 2), y0 = R(alert_on_ ? px(66) : px(20));
    plate(dl, x0, y0, x0 + w, y0 + h, C_PANEL, 0.92f, th, 0.5f, 12);
    const float l = x0 + px(14), r = x0 + w - px(14);
    const char* tag = "БОСС";
    text(dl, f_bold_, px(9.5f), l, y0 + px(10), th, 1, tag, 0.12f);
    const float tx = l + tw(f_bold_, px(9.5f), tag, 0.12f) + px(8);
    const std::string nm = cap_first(best->name.empty() ? std::string("босс") : best->name);
    text(dl, f_semi_, px(12.5f), tx, y0 + px(7), T_TXT, 1, fit(f_semi_, px(12.5f), nm, r - tx - px(60)));
    const std::string ds = meters(bd);
    text(dl, f_mono_, px(10.5f), r - tw(f_mono_, px(10.5f), ds), y0 + px(9), T_TXT2, 1, ds);
    const float by = y0 + px(28), frac = std::clamp(bmx > 0 ? bhp / bmx : 0.f, 0.f, 1.f);
    dl->AddRectFilled(P(l, by), P(r, by + px(6)), col(T_BAR), px(3));
    if (frac > 0) dl->AddRectFilled(P(l, by), P(l + (r - l) * frac, by + px(6)), col(th), px(3));
    const std::string hv = std::format("{:.0f} / {:.0f}", bhp, bmx);
    text(dl, f_mono_, px(10), r - tw(f_mono_, px(10), hv), by + px(9), mix(th, 0xffffff, 0.4f), 1, hv);
}

// ============================== план этажа ==============================
void Ui::draw_map(ImDrawList* dl, const Snapshot& snap) {
    dl->AddRectFilled(P(0, 0), P(W_, H_), col(0x000000, 0.6f));
    const float S = std::min(W_ * 0.9f, H_ * 0.92f), x0 = R((W_ - S) / 2), y0 = R((H_ - S) / 2);
    plate(dl, x0, y0, x0 + S, y0 + S, C_PANEL, 0.96f, T_CARD_LINE, 1.0f, 16);
    // шапка
    text(dl, f_semi_, px(15), x0 + px(18), y0 + px(16), T_TXT, 1, "План этажа");
    if (snap.floor >= 0) {
        const std::string f = std::format("этаж {}", snap.floor);
        text(dl, f_mono_, px(11), x0 + px(18) + tw(f_semi_, px(15), "План этажа") + px(10), y0 + px(19), T_TXT2, 1, f);
    }
    {
        float kx = x0 + S - px(18);
        const char* hint = "закрыть";
        kx -= tw(f_reg_, px(11), hint);
        text(dl, f_reg_, px(11), kx, y0 + px(19), T_DESC, 1, hint);
        const int vk = bind_of("map");
        const std::string kn = vk_name(vk ? vk : VK_F1);
        kx -= tw(f_mono_, px(10), kn) + px(12) + px(6);
        float kx2 = kx;
        kbd(dl, kx2, y0 + px(26), kn.c_str());
    }
    // поле карты: вид сверху, ты в центре, взгляд — вверх (как у радара)
    const float A = S - px(36), ax0 = x0 + px(18), ay0 = y0 + px(48), AH = S - px(48) - px(52);
    const ImVec2 c = P(ax0 + A / 2, ay0 + AH / 2);
    const float Rr = std::min(A, AH) / 2;
    double rng = 1500;
    auto grow = [&](const V3& l) {
        const double d = std::hypot(l.x - cl_.x, l.y - cl_.y);
        if (d < 9000) rng = std::max(rng, d);
    };
    for (const auto& it : snap.items) grow(it.loc);
    for (const auto& ct : snap.containers) grow(ct.loc);
    for (const auto& e : snap.elevators) grow(e.loc);
    for (const auto& w : wps_) grow(w.loc);
    rng *= 1.08;
    dl->PushClipRect(P(ax0, ay0), P(ax0 + A, ay0 + AH), true);
    // кольца дальности: 10/20/50 м — что ближе к четверти поля
    const double steps[] = {500, 1000, 2000, 2500, 5000, 10000};
    double step = steps[0];
    for (double st : steps)
        if (rng / st >= 3) step = st;
    const double k = (Rr - px(10)) / rng;
    for (double r = step; r <= rng * 1.5; r += step) {
        dl->AddCircle(c, float(r * k), col(0xffffff, 0.05f), 96, 1.0f);
        const std::string t = std::format("{:.0f} м", r / 100);
        text(dl, f_mono_, px(9.5f), c.x + float(r * k) * 0.71f + px(4), c.y - float(r * k) * 0.71f, T_TXT3, 1, t);
    }
    const float half = float(fov_ * PI / 360);
    dl->PathLineTo(c);
    dl->PathArcTo(c, Rr * 1.5f, float(-PI / 2) - half, float(-PI / 2) + half, 32);
    dl->PathFillConvex(col(acc_out(0x7b8cff), 0.07f));
    const double fx = std::cos(yaw_), fy = std::sin(yaw_), rx = -std::sin(yaw_), ry = std::cos(yaw_);
    auto proj = [&](const V3& l, ImVec2& out) {
        const double dx = l.x - cl_.x, dy = l.y - cl_.y;
        const double pxv = dx * rx + dy * ry, pyv = dx * fx + dy * fy;
        if (std::hypot(pxv, pyv) > rng * 1.4) return false;
        out = P(float(c.x + pxv * k), float(c.y - pyv * k));
        return true;
    };
    auto label = [&](ImVec2 p, const std::string& t, uint32_t clr) {
        const float tw0 = tw(f_med_, px(10.5f), t);
        dl->AddRectFilled(P(p.x + px(8), p.y - px(8)), P(p.x + px(16) + tw0, p.y + px(8)), col(C_PANEL, 0.85f), px(5));
        text(dl, f_med_, px(10.5f), p.x + px(12), p.y - px(7), mix(clr, 0xffffff, 0.45f), 1, t);
    };
    ImVec2 p;
    const float sc = 1.35f;
    for (const auto& ct : snap.containers) {
        if (!grp(ct.group) || !proj(ct.loc, p)) continue;
        if (ct.style.icon == Icon::Safe) {
            const float r = px(5 * sc);
            dl->AddQuadFilled(P(p.x, p.y - r), P(p.x + r, p.y), P(p.x, p.y + r), P(p.x - r, p.y), col(pal(C_GOLD)));
            label(p, "Сейф", C_GOLD);
        } else if (ct.style.icon == Icon::Monument) {
            dl->AddCircle(p, px(5 * sc), col(pal(C_MONU)), 16, px(2));
            label(p, ct.style.sub.empty() ? std::string("Монумент") : "Монумент · " + ct.style.sub, C_MONU);
        } else if (ct.style.prio < 2) {
            dl->AddCircleFilled(p, px(3.5f * sc), col(pal(ct.style.color)), 12);
        } else {
            dl->AddCircleFilled(p, px(2.2f * sc), col(C_STEEL, 0.6f), 10);
        }
    }
    for (const auto& it : snap.items) {
        if (!(item_vis(it) || (it.upgrade && fl_.upgrades)) || !proj(it.loc, p)) continue;
        if (it.upgrade && fl_.upgrades) {
            chevron(dl, p.x, p.y - px(3), 0, -1, px(4.5f), col(pal(C_UPGRADE)), px(1.8f));
            chevron(dl, p.x, p.y + px(3), 0, -1, px(4.5f), col(pal(C_UPGRADE)), px(1.8f));
            label(p, cap_first(it.label), C_UPGRADE);
        } else {
            const uint32_t clr = it.rarity == "Legendary" ? pal(C_GOLD) : it.rarity == "Rare" ? pal(C_RARE) : C_STEEL;
            dl->AddCircleFilled(p, px(it.rarity.empty() || it.rarity == "Common" ? 2.4f : 3.4f), col(clr, 0.9f), 10);
        }
    }
    if (fl_.traps)
        for (const auto& t : snap.traps) {
            if (!grp(t.group) || !proj(r_loc(t), p)) continue;
            const float r = px(t.group == "t_vehicle" ? 6 : 4.5f);
            if (t.group == "t_vehicle")
                dl->AddRectFilled(P(p.x - r, p.y - r * 0.8f), P(p.x + r, p.y + r * 0.8f), col(pal(C_THREAT)), px(2));
            else
                dl->AddTriangleFilled(P(p.x, p.y - r * 1.2f), P(p.x + r, p.y + r * 0.8f), P(p.x - r, p.y + r * 0.8f), col(pal(C_THREAT)));
        }
    for (const auto& e : snap.elevators)
        if (proj(r_loc(e), p)) {
            dl->AddRectFilled(P(p.x - px(7), p.y - px(7)), P(p.x + px(7), p.y + px(7)), col(C_OBJ), px(3));
            label(p, "Лифт", C_OBJ);
        }
    for (const auto& w : wps_)
        if (proj(w.loc, p)) {
            const float r = px(6);
            dl->AddQuadFilled(P(p.x, p.y - r), P(p.x + r, p.y), P(p.x, p.y + r), P(p.x - r, p.y), col(acc()));
            label(p, std::format("Метка {}", w.id), acc());
        }
    if (fl_.crumbs && crumbs_.size() > 1) {   // след — линией
        ImVec2 prev;
        bool have = false;
        for (const V3& c0 : crumbs_) {
            ImVec2 q;
            const bool ok = proj(c0, q);
            if (ok && have) dl->AddLine(prev, q, col(acc_out(0x7b8cff), 0.55f), px(1.6f));
            prev = q;
            have = ok;
        }
    }
    for (const auto& d : deaths_)   // смерти — крестиками
        if (proj(d.loc, p)) {
            const float r = px(5);
            dl->AddLine(P(p.x - r, p.y - r), P(p.x + r, p.y + r), col(0xd6d9e0), px(2));
            dl->AddLine(P(p.x + r, p.y - r), P(p.x - r, p.y + r), col(0xd6d9e0), px(2));
            label(p, cap_first(d.cause), 0xd6d9e0);
        }
    for (const auto& pl : snap.players)
        if (fl_.players && proj(r_loc(pl), p)) {
            dl->AddCircle(p, px(5), col(pal(C_FRIEND)), 16, px(2));
            label(p, pl.name, C_FRIEND);
        }
    for (const auto& e : snap.enemies) {
        if (!(e.animal ? fl_.animals : fl_.enemies) || !proj(r_loc(e), p)) continue;
        dl->AddCircleFilled(p, px(5), col(pal(e.animal ? C_ANIMAL : C_THREAT)), 16);
        if (!e.animal && !e.name.empty()) label(p, cap_first(e.name), C_THREAT);
    }
    const float a = px(9);
    const uint32_t ac = acc_out(0x7b8cff);
    dl->AddTriangleFilled(P(c.x, c.y - a * 1.5f), P(c.x + a, c.y + a * 0.9f), P(c.x, c.y + a * 0.35f), col(ac));
    dl->AddTriangleFilled(P(c.x, c.y - a * 1.5f), P(c.x, c.y + a * 0.35f), P(c.x - a, c.y + a * 0.9f), col(ac));
    dl->PopClipRect();
    // легенда
    struct Lg {
        const char* t;
        uint32_t c;
    };
    const Lg lg[] = {{"Лифт", C_OBJ}, {"Сейф", C_GOLD}, {"Монумент", C_MONU}, {"Апгрейд", C_UPGRADE},
                     {"Враг", C_THREAT}, {"Свои", C_FRIEND}, {"Метка", acc()}};
    float lx = x0 + px(18);
    const float ly = y0 + S - px(28);
    for (const auto& g : lg) {
        dl->AddCircleFilled(P(lx + px(4), ly + px(7)), px(4), col(pal(g.c)), 12);
        text(dl, f_reg_, px(11), lx + px(13), ly, T_TXT2, 1, g.t);
        lx += px(13) + tw(f_reg_, px(11), g.t) + px(16);
    }
}

// ============================== HUD и сводка ==============================
float Ui::draw_hud(ImDrawList* dl, const Snapshot& snap, int npl, int nfoe) {
    const float pad = px(24), w = px(316);
    const float x0 = W_ - w - pad, y0 = pad, x1 = x0 + w;
    if (!fl_.hud) return y0 - px(10);
    const TrainerInfo& ti = snap.trainer;
    const bool tr = fl_.godmode || fl_.nobreak || !fl_.chips.empty() || fl_.chaos;
    const float l = x0 + px(14), r = x1 - px(14);
    // фишки тренера: текст, «плохо»
    std::vector<std::pair<std::string, bool>> chips;
    if (tr && !snap.host && !fl_.client_mode) {
        chips.push_back({"не хост — тренер выключен", true});
    } else if (tr) {
        if (!snap.host) chips.push_back({"клиент: только свой персонаж", false});
        if (fl_.godmode && snap.host) chips.push_back(ti.hp_cur ? std::pair<std::string, bool>{"бессмертие", false}
                                                                : std::pair<std::string, bool>{"персонаж не найден", true});
        if (fl_.chaos && ti.chaos_fx >= 0) {   // режим хаоса: эффект и сколько ему осталось
            const int left = int(std::ceil(CHAOS_PERIOD - std::fmod(now_, CHAOS_PERIOD)));
            chips.push_back({std::format("хаос: {} · 0:{:02}", CHAOS_NAMES[ti.chaos_fx], left), false});
        }
        if (fl_.nobreak && snap.host) chips.push_back({"не ломается", false});
        for (const auto& [c, host] : fl_.chips)
            if (snap.host || !host) chips.push_back({c, false});   // в гостях — только то, что действует
    }
    // раскладка по строкам: не больше двух, что не влезло — последней фишкой «+N»
    constexpr int CHIP_ROWS = 2;
    const float chip_h = px(20), chip_gap = px(5);
    auto chip_w = [&](const std::string& t) { return tw(f_med_, px(10.5f), t) + px(16); };
    struct ChipAt {
        float x;
        int row;
    };
    std::vector<ChipAt> at;
    {
        float cx = l;
        int row = 0;
        for (size_t k = 0; k < chips.size(); ++k) {
            const float cw = chip_w(chips[k].first);
            if (cx + cw > r && cx > l) {
                if (row + 1 == CHIP_ROWS) break;
                ++row, cx = l;
            }
            at.push_back({cx, row});
            cx += cw + chip_gap;
        }
        if (at.size() < chips.size() && !at.empty()) {   // не влезли — последняя видимая становится «+N»
            const std::string more = std::format("+{}", chips.size() - at.size() + 1);
            ChipAt& last = at.back();
            chips[at.size() - 1] = {more, false};
            if (last.x + chip_w(more) > r) last.x = r - chip_w(more);
        }
    }
    const int rows = at.empty() ? 0 : at.back().row + 1;
    const float chips_h = rows ? px(10) + rows * chip_h + (rows - 1) * chip_gap : 0;
    const float h = px(12) + px(20) + px(12) + px(36) + px(12) + 1 + chips_h + px(10) + px(18) + px(12);
    plate(dl, x0, y0, x1, y0 + h, C_PANEL, 0.88f, T_CARD_LINE, 1.0f, 14);
    float y = y0 + px(12);
    // шапка: знак, имя, fps
    {
        const uint32_t ac = acc_out(0x7b8cff);
        const float s = px(20), cy = y + px(10);
        dl->AddRectFilled(P(R(l), R(cy - s / 2)), P(R(l + s), R(cy + s / 2)), col(ac), px(6));
        for (int k = 0; k < 3; ++k) {
            const float bx = R(l + px(6) + k * px(4));
            dl->AddLine(P(bx, R(cy - px(6))), P(bx, R(cy + px(6))), col(T_WIN), px(1.6f));
        }
        dl->AddLine(P(R(l + px(4)), R(cy - px(6))), P(R(l + s - px(4)), R(cy - px(6))), col(T_WIN), px(1.6f));
        dl->AddLine(P(R(l + px(4)), R(cy + px(6))), P(R(l + s - px(4)), R(cy + px(6))), col(T_WIN), px(1.6f));
        text(dl, f_bold_, px(11.5f), l + s + px(8), cy - px(7.5f), T_TXT, 1, "KLETKA ESP", 0.04f);
        const std::string perf = std::format("{:.0f} fps · {:.1f} мс", fps, frame_ms);
        text(dl, f_mono_, px(10.5f), r - tw(f_mono_, px(10.5f), perf), cy - px(6.5f), T_TXT2, 1, perf);
        y += px(20) + px(12);
    }
    // счётчики 2×2
    {
        struct Cell {
            const char* name;
            bool on;
            std::string v;
            uint32_t dot, vc;
        };
        const Cell cells[4] = {
            {"Предметы", fl_.items, std::to_string(n_items_vis_), C_STEEL, T_TXT},
            {"Игроки", fl_.players, std::format("{}/{}", npl, snap.players.size()), pal(C_FRIEND), T_TXT},
            {"Враги", fl_.enemies, std::to_string(nfoe), pal(C_THREAT), nfoe ? mix(C_THREAT, 0xffffff, 0.35f) : T_TXT},
            {"Ловушки", fl_.traps, std::to_string(snap.traps.size()), pal(C_THREAT),
             snap.traps.empty() ? T_TXT : mix(C_THREAT, 0xffffff, 0.35f)},
        };
        const float cw = (r - l - px(16)) / 2;
        for (int k = 0; k < 4; ++k) {
            const float cx = l + (k % 2) * (cw + px(16)), cy = y + (k / 2) * px(19) + px(8);
            dl->AddCircleFilled(P(R(cx + px(3)), R(cy)), px(3), col(cells[k].on ? cells[k].dot : T_TXT3));
            text(dl, f_reg_, px(11.5f), cx + px(12), cy - px(7.5f), cells[k].on ? T_TXT_SOFT : T_TXT3, 1, cells[k].name);
            text(dl, f_mono_, px(11.5f), cx + cw - tw(f_mono_, px(11.5f), cells[k].v), cy - px(7.5f), cells[k].vc, 1, cells[k].v);
        }
        y += px(36) + px(12);
    }
    dl->AddLine(P(l, R(y) + 0.5f), P(r, R(y) + 0.5f), col(T_LINE));
    y += 1;
    // тренер
    if (rows) {
        y += px(10);
        const uint32_t ac = acc_out(0x7b8cff);
        for (size_t k = 0; k < at.size(); ++k) {
            const auto& [t, bad] = chips[k];
            const float cw = chip_w(t), cx = at[k].x, cy = y + at[k].row * (chip_h + chip_gap) + chip_h / 2;
            const uint32_t cc = bad ? pal(C_THREAT) : ac;
            dl->AddRectFilled(P(R(cx), R(cy - chip_h / 2)), P(R(cx + cw), R(cy + chip_h / 2)), col(cc, 0.16f), chip_h / 2);
            text(dl, f_med_, px(10.5f), cx + px(8), cy - px(7), mix(cc, 0xffffff, 0.5f), 1, t);
        }
        y += rows * chip_h + (rows - 1) * chip_gap;
    }
    // подвал: клавиши, пресет, обводка
    {
        y += px(10);
        const float cy = y + px(9);
        float kx = l;
        kbd(dl, kx, cy, "INS");
        text(dl, f_reg_, px(10.5f), kx + px(6), cy - px(7), T_TXT2, 1, "меню");
        kx += px(6) + tw(f_reg_, px(10.5f), "меню") + px(10);
        const std::string pr = cfg_.s("preset");
        if (!pr.empty()) {
            text(dl, f_reg_, px(10.5f), kx, cy - px(7), T_DESC, 1, "пресет");
            kx += tw(f_reg_, px(10.5f), "пресет") + px(5);
            text(dl, f_semi_, px(10.5f), kx, cy - px(7), T_TXT, 1, pr);
            kx += tw(f_semi_, px(10.5f), pr) + px(10);
        }
        // обводка: точка состояния (зелёная — работает, красная — ошибка)
        const std::string& hs = snap.hl_status;
        const bool ok = hs == "вкл", bad = has(hs, "ошибка") || has(hs, "недоступна");
        float ex = r - (tw(f_mono_, px(10), "END") + px(12));
        const float ow = tw(f_reg_, px(10.5f), "обводка") + px(12);
        if (kx + ow < ex - px(6)) {
            const float ox = ex - px(10) - ow;
            dl->AddCircleFilled(P(R(ox + px(3)), R(cy)), px(3), col(ok ? pal(C_FRIEND) : bad ? pal(C_THREAT) : T_TXT3));
            text(dl, f_reg_, px(10.5f), ox + px(11), cy - px(7), bad ? mix(C_THREAT, 0xffffff, 0.3f) : T_DESC, 1, "обводка");
        }
        kbd(dl, ex, cy, "END");
        y += px(18) + px(12);
    }
    return y0 + h;
}

// Сводка этажа: номер, сколько ₽ лежит, чек-лист, плитки, собранное.
// measure = true — только посчитать высоту (для превью в меню).
float Ui::floor_card(ImDrawList* dl, const Snapshot& snap, float x0, float y0, float w, bool measure) {
    const bool summ = fl_.summary;
    int n_safe = 0, n_mon = 0, n_box = 0, value = 0, n_upg = 0;
    const ItemRec* best = nullptr;
    for (const auto& i : snap.items) {
        n_upg += i.upgrade;
        value += i.cost;
        if (!best || i.cost > best->cost) best = &i;
    }
    for (const auto& c : snap.containers) {
        n_safe += c.style.icon == Icon::Safe;
        n_mon += c.style.icon == Icon::Monument;
        n_box += c.style.prio == 2;
    }
    std::vector<std::pair<std::string, int>> picked(snap.stats.picked.begin(), snap.stats.picked.end());
    std::sort(picked.begin(), picked.end(), [](auto& a, auto& b) { return a.second > b.second; });
    if (picked.size() > 5) picked.resize(5);
    const bool has_best = summ && best && best->cost > 0;
    const bool has_todo = fl_.checklist && (n_upg > 0 || n_mon > 0);
    const int n_quest = int(std::min<size_t>(snap.quests.size(), 3));
    const float extra = (snap.cage.ok ? px(16) + px(8) : 0) + n_quest * (px(16) + px(4)) + (n_quest ? px(4) : 0);
    const float h = px(12) + px(34) + px(10) + (has_todo ? px(32) + px(10) : 0) + (has_best ? px(28) + px(10) : 0) +
                    px(42) + px(12) + extra + px(14) + px(8) + px(18) * std::max<size_t>(1, picked.size()) + px(8);
    if (measure) return h;
    const float x1 = x0 + w;
    plate(dl, x0, y0, x1, y0 + h, C_PANEL, 0.88f, T_CARD_LINE, 1.0f, 14);
    const float l = x0 + px(14), r = x1 - px(14);
    float y = y0 + px(12);
    text(dl, f_semi_, px(9.5f), l, y, T_DESC, 1, "ЭТАЖ", 0.14f);
    const std::string fl = snap.floor >= 0 ? std::to_string(snap.floor) : "—";
    text(dl, f_mono_semi_, px(28), l - px(1), y + px(10), T_TXT, 1, fl);
    if (summ) {
        const char* lab = "ЛЕЖИТ НА ЭТАЖЕ";
        text(dl, f_semi_, px(9.5f), r - tw(f_semi_, px(9.5f), lab, 0.14f), y, T_DESC, 1, lab, 0.14f);
        const std::string v = std::format("~{} ₽", value);
        text(dl, f_mono_semi_, px(17), r - tw(f_mono_semi_, px(17), v), y + px(14), pal(C_GOLD), 1, v);
    }
    y += px(34) + px(10);
    if (has_todo) {   // чек-лист этажа: апгрейды и монументы уносить/активировать обязательно
        const float bh = px(32), cu = pal(C_UPGRADE);
        dl->AddRectFilled(P(R(l), R(y)), P(R(r), R(y + bh)), col(cu, 0.09f), px(10));
        dl->AddRect(P(R(l) + 0.5f, R(y) + 0.5f), P(R(r) - 0.5f, R(y + bh) - 0.5f), col(cu, 0.35f), px(10), 0, 1.0f);
        icon(dl, n_upg ? Icon::Upgrade : Icon::Monument, l + px(17), y + bh / 2, px(13), cu);
        std::string s = "Не забыть: ";
        if (n_upg) s += std::format("{} {}", n_upg, plural(n_upg, "апгрейд", "апгрейда", "апгрейдов"));
        if (n_mon)
            s += (n_upg ? " · " : "") + std::format("{} {}", n_mon, plural(n_mon, "монумент", "монумента", "монументов"));
        text(dl, f_semi_, px(11.5f), l + px(32), y + bh / 2 - px(7.5f), mix(cu, 0xffffff, 0.75f), 1,
             fit(f_semi_, px(11.5f), s, r - l - px(42)));
        y += bh + px(10);
    }
    if (has_best) {
        const float bh = px(28);
        dl->AddRectFilled(P(R(l), R(y)), P(R(r), R(y + bh)), col(C_GOLD, 0.06f), px(10));
        dl->AddRect(P(R(l) + 0.5f, R(y) + 0.5f), P(R(r) - 0.5f, R(y + bh) - 0.5f), col(C_GOLD, 0.25f), px(10), 0, 1.0f);
        icon(dl, Icon::Diamond, l + px(17), y + bh / 2, px(12), pal(C_GOLD));
        const std::string pre = "Самое ценное — ";
        const std::string v = std::format("{} ₽", best->cost);
        const float vw = tw(f_mono_, px(11), v);
        text(dl, f_reg_, px(11), l + px(32), y + bh / 2 - px(7.5f), T_TXT_SOFT, 1, pre);
        text(dl, f_semi_, px(11), l + px(32) + tw(f_reg_, px(11), pre), y + bh / 2 - px(7.5f), T_TXT, 1,
             fit(f_semi_, px(11), cap_first(best->label), r - l - px(52) - tw(f_reg_, px(11), pre) - vw));
        text(dl, f_mono_, px(11), r - px(10) - vw, y + bh / 2 - px(7.5f), pal(C_GOLD), 1, v);
        y += bh + px(10);
    }
    // плитки
    struct Tile {
        int n;
        const char* one;
        const char* few;
        const char* many;
        uint32_t c;
    };
    const Tile tiles[4] = {{n_safe, "СЕЙФ", "СЕЙФА", "СЕЙФОВ", pal(C_GOLD)},
                           {int(snap.enemies.size()), "ВРАГ", "ВРАГА", "ВРАГОВ", pal(C_THREAT)},
                           {int(snap.traps.size()), "ЛОВУШКА", "ЛОВУШКИ", "ЛОВУШЕК", pal(C_THREAT)},
                           {n_box, "ЯЩИК", "ЯЩИКА", "ЯЩИКОВ", C_STEEL}};
    const float tw4 = (r - l - px(18)) / 4;
    for (int k = 0; k < 4; ++k) {
        const float tx = l + k * (tw4 + px(6));
        dl->AddRectFilled(P(R(tx), R(y)), P(R(tx + tw4), R(y + px(42))), col(T_CHIP), px(9));
        const std::string n = std::to_string(tiles[k].n);
        text(dl, f_mono_semi_, px(14), tx + tw4 / 2 - tw(f_mono_semi_, px(14), n) / 2, y + px(5), tiles[k].c, 1, n);
        const char* cap = plural(tiles[k].n, tiles[k].one, tiles[k].few, tiles[k].many);
        text(dl, f_med_, px(9), tx + tw4 / 2 - tw(f_med_, px(9), cap, 0.08f) / 2, y + px(25), T_DESC, 1, cap, 0.08f);
    }
    y += px(42) + px(12);
    if (snap.cage.ok) {   // клеть: топливо, техсостояние, груз
        const CageInfo& c = snap.cage;
        auto pct = [](float v, float m) { return m > 0 ? int(std::lround(v / m * 100)) : 0; };
        text(dl, f_semi_, px(9.5f), l, y + px(2), T_DESC, 1, "ЛИФТ", 0.14f);
        const int fp = pct(c.fuel, c.fuel_max), tp = pct(c.tech, c.tech_max);
        std::string s = std::format("топливо {}% · тех {}%", fp, tp);
        if (c.weight_max > 0) s += std::format(" · груз {:.0f}/{:.0f}", c.weight, c.weight_max);
        const uint32_t tc = fp < 20 || tp < 20 ? pal(C_THREAT) : fp < 40 || tp < 40 ? pal(C_GOLD) : T_TXT2;
        text(dl, f_mono_, px(10.5f), r - tw(f_mono_, px(10.5f), s), y, tc, 1, s);
        y += px(16) + px(8);
    }
    for (int k = 0; k < n_quest; ++k) {   // задания этажа
        const QuestRec& q = snap.quests[k];
        const bool done = q.target > 0 && q.cur >= q.target;
        const std::string v = q.target > 0 ? std::format("{:.0f}/{:.0f}", q.cur, q.target) : std::string("активно");
        const float vw = tw(f_mono_, px(10.5f), v);
        text(dl, f_reg_, px(11), l, y, done ? pal(C_FRIEND) : T_TXT_SOFT, 1,
             fit(f_reg_, px(11), "Задание: " + q.title, r - l - vw - px(10)));
        text(dl, f_mono_, px(10.5f), r - vw, y + px(1), done ? pal(C_FRIEND) : pal(C_GOLD), 1, v);
        y += px(16) + px(4);
    }
    if (n_quest) y += px(4);
    text(dl, f_semi_, px(9.5f), l, y + px(2), T_DESC, 1, "СОБРАНО ЗА СЕССИЮ", 0.14f);
    const std::string tot = std::format("{} шт · {} ₽", snap.stats.n, snap.stats.value);
    text(dl, f_mono_, px(10.5f), r - tw(f_mono_, px(10.5f), tot), y, T_TXT2, 1, tot);
    y += px(14) + px(8);
    if (picked.empty()) {
        text(dl, f_reg_, px(11.5f), l, y, T_TXT3, 1, "пока ничего — подбери предмет");
    } else {
        for (const auto& [name, n] : picked) {
            const bool up = is_upgrade_item(name);
            text(dl, f_reg_, px(11.5f), l, y, up ? pal(C_UPGRADE) : T_TXT, 1, cap_first(name));
            const std::string v = std::format("×{}", n);
            text(dl, f_mono_, px(11), r - tw(f_mono_, px(11), v), y + px(1), T_TXT2, 1, v);
            y += px(18);
        }
    }
    return h;
}

float Ui::draw_stats(ImDrawList* dl, const Snapshot& snap, float ytop) {
    if (!(fl_.hud && fl_.stats)) return ytop;
    const float pad = px(24), w = px(316), x0 = W_ - w - pad, y0 = ytop + px(10);
    return y0 + floor_card(dl, snap, x0, y0, w, false);
}

// Подошёл к лифту, а на этаже ещё лежит апгрейд или стоит невключённый монумент —
// спокойное напоминание понизу экрана (без рамки и тревоги).
bool Ui::leave_warn_text(const Snapshot& snap, std::string& out) const {
    if (!fl_.checklist || snap.elevators.empty()) return false;
    double de = 1e18;
    for (const auto& e : snap.elevators) de = std::min(de, dist(r_loc(e)));
    if (de > LEAVE_WARN_DIST) return false;
    int n_upg = 0, n_mon = 0;
    for (const auto& i : snap.items) n_upg += i.upgrade;
    for (const auto& c : snap.containers) {
        if (c.style.icon != Icon::Monument || !grp(c.group)) continue;
        if (proc_ && flags_done(*proc_, c.flags)) continue;
        ++n_mon;
    }
    if (!n_upg && !n_mon) return false;
    out.clear();
    if (n_upg) out += std::format("{} {}", n_upg, plural(n_upg, "апгрейд", "апгрейда", "апгрейдов"));
    if (n_mon)
        out += (out.empty() ? "" : " · ") + std::format("{} {}", n_mon, plural(n_mon, "монумент", "монумента", "монументов"));
    return true;
}

void Ui::draw_leave_warn(ImDrawList* dl, const Snapshot& snap) {
    std::string s;
    if (!leave_warn_text(snap, s)) return;
    const std::string head = "НА ЭТАЖЕ ОСТАЛОСЬ";
    const uint32_t cu = pal(C_UPGRADE);
    const float hs = px(9.5f), ts = px(12.5f);
    const float w = std::max(px(260), std::max(tw(f_semi_, hs, head, 0.14f), tw(f_bold_, ts, U(s), 0.03f)) + px(56));
    const float h = px(44), x0 = R((W_ - w) / 2), y0 = R(H_ - px(205));   // выше краевых стрелок
    const float pulse = 0.75f + 0.25f * float(std::sin(now_ * 3.0));
    dl->AddRectFilled(P(x0, y0), P(x0 + w, y0 + h), col(C_PANEL, 0.92f), px(10));
    dl->AddRect(P(x0 + 0.5f, y0 + 0.5f), P(x0 + w - 0.5f, y0 + h - 0.5f), col(cu, 0.6f * pulse), px(10), 0, 1.0f);
    icon(dl, Icon::Upgrade, x0 + px(22), y0 + h / 2, px(15), cu);
    text(dl, f_semi_, hs, x0 + px(40), y0 + px(8), T_DESC, 1, head, 0.14f);
    text(dl, f_bold_, ts, x0 + px(40), y0 + px(21), cu, 1, U(s), 0.03f);
}

void Ui::draw_toast(ImDrawList* dl, const Snapshot& snap, float ytop) {
    // сообщение под панелями (F9, пресет); ответ сканера важнее «сохраняю…»
    std::string msg;
    double t = 0;
    if (!snap.toast.empty()) msg = snap.toast, t = snap.toast_t;
    if (!toast_local.empty() && toast_local_t > t) msg = toast_local, t = toast_local_t;
    if (msg.empty() || now_ - t > 4.0) return;
    const float w = std::max(px(316), tw(f_med_, px(11), msg) + px(28)), h = px(32);
    const float x1 = W_ - px(24), x0 = x1 - w, y0 = ytop + px(10);
    plate(dl, x0, y0, x1, y0 + h, C_PANEL, 0.92f, acc_out(C_OBJ), 0.55f, 10);
    text(dl, f_med_, px(11), x0 + px(14), y0 + h / 2 - px(7.5f), T_TXT, 1, msg);
}
