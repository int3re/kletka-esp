// Общие примитивы отрисовки оверлея и меню: цвета макета, мелкие функции.
// Подключается только из ui.cpp и ui_menu.cpp (нужен imgui.h).
#pragma once
#include "classify.h"

#include <imgui.h>

#include <algorithm>
#include <format>
#include <cmath>
#include <string>
#include <vector>

namespace uid {

constexpr double PI = 3.14159265358979323846;

// ---- токены макета (тёмное стекло, тонкие линии) ----
constexpr uint32_t T_WIN = 0x0b0c10;        // окно меню
constexpr uint32_t T_WIN_LINE = 0x1e2027;   // рамка окна
constexpr uint32_t T_RAIL = 0x0e0f14;       // колонка разделов
constexpr uint32_t T_LINE = 0x1b1d24;       // разделители
constexpr uint32_t T_CARD = 0x13151b;       // карточка настроек
constexpr uint32_t T_CARD_LINE = 0x23262e;
constexpr uint32_t T_FIELD = 0x191b22;      // поле, сегменты
constexpr uint32_t T_FIELD_LINE = 0x2a2d36;
constexpr uint32_t T_SEG = 0x121318;        // подложка вкладок
constexpr uint32_t T_TXT = 0xe7e9ef;
constexpr uint32_t T_TXT_SOFT = 0xc9cdd6;
constexpr uint32_t T_TXT2 = 0x9aa0ad;
constexpr uint32_t T_DESC = 0x8b90a0;       // описания под настройками (контраст ≥ 4.5:1 на карточке)
constexpr uint32_t T_TXT3 = 0x7d8291;
constexpr uint32_t T_TRACK = 0x252831;      // выключенный тумблер
constexpr uint32_t T_KNOB_OFF = 0x5d6270;
constexpr uint32_t T_KNOB_ON = 0x0f1117;
constexpr uint32_t T_GLASS = 0x0e1015;      // фон меток в игре
constexpr uint32_t T_CHIP_LINE = 0x2e313b;
constexpr uint32_t T_CHIP = 0x171920;
constexpr uint32_t T_BAR = 0x22252d;        // пустая полоска HP/прочности
constexpr uint32_t T_STAGE = 0x0f1116;      // «сцена» превью
constexpr uint32_t T_WIRE = 0x4a5060;       // каркасы в превью

// акцент меню (выбирается в «Настройки › Оформление»)
constexpr uint32_t ACCENTS[7] = {0x7b8cff, 0x36e3a8, 0xf5c451, 0xff7aa2, 0xb39cff, 0x5ccff2, 0xa3e05a};

inline ImU32 col(uint32_t rgb, float a = 1.f) {
    return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, int(std::clamp(a, 0.f, 1.f) * 255 + 0.5f));
}
inline uint32_t mix(uint32_t a, uint32_t b, float t) {
    auto ch = [&](int s) {
        const int x = (a >> s) & 255, y = (b >> s) & 255;
        return uint32_t(std::clamp(int(x + (y - x) * t + 0.5f), 0, 255)) << s;
    };
    return ch(16) | ch(8) | ch(0);
}
inline uint32_t hp_rgb(float f) {
    f = std::clamp(f, 0.f, 1.f);
    return f > 0.5f ? mix(0xffd93d, cls::C_FRIEND, (f - 0.5f) / 0.5f) : mix(cls::C_THREAT, 0xffd93d, f / 0.5f);
}
inline float R(float v) { return std::floor(v + 0.5f); }
inline ImVec2 P(float x, float y) { return ImVec2(x, y); }

// UTF-8 -> кодовая точка
inline const char* next_cp(const char* p, const char* e, unsigned& c) {
    const unsigned char b = *p;
    int n = b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 14 ? 3 : (b >> 3) == 30 ? 4 : 1;
    if (p + n > e) n = 1;
    c = n == 1 ? b : n == 2 ? (b & 0x1F) : n == 3 ? (b & 0x0F) : (b & 0x07);
    for (int k = 1; k < n; ++k) c = (c << 6) | (p[k] & 0x3F);
    return p + n;
}
inline size_t cp_count(std::string_view s) {
    size_t n = 0;
    for (char ch : s)
        if ((ch & 0xC0) != 0x80) ++n;
    return n;
}

// русские числительные: 1 сейф, 2 сейфа, 5 сейфов
inline const char* plural(int n, const char* one, const char* few, const char* many) {
    const int a = std::abs(n) % 100, b = a % 10;
    if (a > 10 && a < 20) return many;
    if (b == 1) return one;
    if (b >= 2 && b <= 4) return few;
    return many;
}

// «12 м»: готовые строки для 0..1999 м (std::format на каждую подпись каждый кадр — заметно)
inline const std::string& meters(double cm) {
    static std::vector<std::string> cache;
    if (cache.empty()) {
        cache.reserve(2000);
        for (int m = 0; m < 2000; ++m) cache.push_back(std::to_string(m) + " м");
    }
    static thread_local std::string big;
    const long m = std::lround(std::max(0.0, cm) / 100);
    if (m < 2000) return cache[size_t(m)];
    big = std::to_string(m) + " м";
    return big;
}

// «12 ₽» — те же готовые строки, что и у meters()
inline const std::string& rub(int v) {
    static std::vector<std::string> cache;
    if (cache.empty()) {
        cache.reserve(1000);
        for (int k = 0; k < 1000; ++k) cache.push_back(std::to_string(k) + " ₽");
    }
    static thread_local std::string big;
    if (v >= 0 && v < 1000) return cache[size_t(v)];
    big = std::to_string(v) + " ₽";
    return big;
}

// Первая буква — прописная. Латиница и кириллица (почти все подписи) — прямо по байтам UTF-8;
// прочее — через upper(), а тот гоняет строку через WinAPI: на сотнях меток за кадр это заметно.
inline std::string cap_first(std::string_view s) {
    std::string r(s);
    if (r.empty()) return r;
    const uint8_t b0 = uint8_t(r[0]);
    if (b0 < 0x80) {
        if (b0 >= 'a' && b0 <= 'z') r[0] = char(b0 - 32);
        return r;
    }
    if (r.size() >= 2) {
        const uint8_t b1 = uint8_t(r[1]);
        if (b0 == 0xD0 && b1 >= 0xB0 && b1 <= 0xBF) {   // а..п -> А..П
            r[1] = char(b1 - 0x20);
            return r;
        }
        if (b0 == 0xD1 && b1 >= 0x80 && b1 <= 0x8F) {   // р..я -> Р..Я
            r[0] = char(0xD0);
            r[1] = char(b1 + 0x20);
            return r;
        }
        if (b0 == 0xD1 && b1 >= 0x90 && b1 <= 0x9F) {   // ѐ..џ, в т. ч. ё -> Ё
            r[0] = char(0xD0);
            r[1] = char(b1 - 0x10);
            return r;
        }
        if (b0 == 0xD0 && b1 >= 0x80 && b1 <= 0xAF) return r;   // уже прописная
    }
    unsigned c;
    const char* p = next_cp(s.data(), s.data() + s.size(), c);
    return upper(std::string_view(s.data(), size_t(p - s.data()))) + std::string(p, s.data() + s.size());
}

// offset — сдвиг рисунка вдоль линии (0..dash+gap): «бегущий» пунктир
inline void dashed(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 c, float th, float dash, float gap, float offset = 0) {
    const float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
    if (len < 1) return;
    const float ux = dx / len, uy = dy / len;
    for (float t = offset - (dash + gap); t < len; t += dash + gap) {
        const float t0 = std::max(0.f, t), t1 = std::min(len, t + dash);
        if (t1 <= t0) continue;
        dl->AddLine(P(a.x + ux * t0, a.y + uy * t0), P(a.x + ux * t1, a.y + uy * t1), c, th);
    }
}

// шеврон к цели: (ux, uy) — направление, s — полуразмер
inline void chevron(ImDrawList* dl, float cx, float cy, float ux, float uy, float s, ImU32 c, float th) {
    const float nx = -uy, ny = ux;
    ImVec2 ch[3] = {P(cx - ux * s + nx * s, cy - uy * s + ny * s), P(cx + ux * s, cy + uy * s),
                    P(cx - ux * s - nx * s, cy - uy * s - ny * s)};
    dl->AddPolyline(ch, 3, c, 0, th);
}

// имя клавиши для подписи бинда: «F2», «G», «Num 5», «Mouse 4»
inline std::string vk_name(int vk) {
    if (vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(vk - VK_F1 + 1);
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return std::string(1, char(vk));
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return "Num " + std::to_string(vk - VK_NUMPAD0);
    switch (vk) {
    case VK_XBUTTON1: return "Mouse 4";
    case VK_XBUTTON2: return "Mouse 5";
    case VK_MBUTTON: return "Mouse 3";
    case VK_TAB: return "Tab";
    case VK_CAPITAL: return "Caps";
    case VK_SPACE: return "Space";
    case VK_PRIOR: return "PgUp";
    case VK_NEXT: return "PgDn";
    case VK_HOME: return "Home";
    case VK_DELETE: return "Del";
    case VK_INSERT: return "Ins";
    case VK_END: return "End";
    case VK_UP: return "↑";
    case VK_DOWN: return "↓";
    case VK_LEFT: return "←";
    case VK_RIGHT: return "→";
    case VK_LSHIFT: case VK_SHIFT: return "Shift";
    case VK_LCONTROL: case VK_CONTROL: return "Ctrl";
    case VK_LMENU: case VK_MENU: return "Alt";
    case VK_OEM_3: return "`";
    case VK_MULTIPLY: return "Num *";
    case VK_ADD: return "Num +";
    case VK_SUBTRACT: return "Num −";
    case VK_DIVIDE: return "Num /";
    default: break;
    }
    wchar_t buf[32] = {};
    const UINT sc = MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_VSC);
    if (sc && GetKeyNameTextW(LONG(sc) << 16, buf, 32) > 0) return to_utf8(buf, wcslen(buf));
    return std::format("#{}", vk);
}

// кривые плавности: t 0..1
inline float ease_out3(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return 1 - (1 - t) * (1 - t) * (1 - t);
}
inline float ease_out_back(float t, float k = 1.6f) {
    t = std::clamp(t, 0.f, 1.f) - 1;
    return 1 + t * t * ((k + 1) * t + k);
}

// Градиент по уже нарисованному: вершинам после v0 цвет (RGB) по положению между a и b
// (по вертикали или по горизонтали), прозрачность у вершин своя. Так у скруглённых
// прямоугольников ImGui появляется заливка «сверху светлее» без отдельной геометрии.
inline void grad_verts(ImDrawList* dl, int v0, float a, float b, uint32_t ca, uint32_t cb, bool horiz = false) {
    const float span = std::max(1.f, b - a);
    for (int i = v0; i < dl->VtxBuffer.Size; ++i) {
        ImDrawVert& v = dl->VtxBuffer.Data[i];
        const float t = std::clamp(((horiz ? v.pos.x : v.pos.y) - a) / span, 0.f, 1.f);
        const uint32_t c = mix(ca, cb, t);
        // ImDrawVert: ABGR в памяти (IM_COL32), RGB берём из c
        v.col = (v.col & IM_COL32_A_MASK) | IM_COL32((c >> 16) & 255, (c >> 8) & 255, c & 255, 0);
    }
}

// эллипс пунктиром (зона поражения на полу в превью)
inline void dashed_ellipse(ImDrawList* dl, ImVec2 c, float rx, float ry, ImU32 u, float th, int segs = 40) {
    for (int k = 0; k < segs; k += 2) {
        const float a0 = float(k * 2 * PI / segs), a1 = float((k + 1) * 2 * PI / segs);
        dl->AddLine(P(c.x + std::cos(a0) * rx, c.y + std::sin(a0) * ry), P(c.x + std::cos(a1) * rx, c.y + std::sin(a1) * ry),
                    u, th);
    }
}

}  // namespace uid
