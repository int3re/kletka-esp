// Живые фигуры для превью меню: человечек из суставов (прямая кинематика по углам), позы
// ходьбы, покоя и приветствия, перспективная камера «сцены». Единицы — сантиметры, Y вверх,
// лицо фигуры смотрит в +Z (на камеру при повороте 0).
#pragma once
#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace fig {

struct V {
    float x = 0, y = 0, z = 0;
};
inline V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V operator*(V a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline V lerp(V a, V b, float t) { return a + (b - a) * t; }
inline V rot_y(V p, float a) {
    const float c = std::cos(a), s = std::sin(a);
    return {p.x * c + p.z * s, p.y, -p.x * s + p.z * c};
}

// суставы
enum J {
    PELVIS, CHEST, NECK, HEAD,
    SH_L, EL_L, HA_L, SH_R, EL_R, HA_R,
    HIP_L, KN_L, AN_L, TOE_L, HIP_R, KN_R, AN_R, TOE_R,
    NJ
};
// кости скелета (как рисует ESP в игре): пары суставов
inline constexpr int BONES[][2] = {{PELVIS, CHEST}, {CHEST, NECK}, {SH_L, SH_R}, {SH_L, EL_L}, {EL_L, HA_L},
                                   {SH_R, EL_R},    {EL_R, HA_R},  {PELVIS, HIP_L}, {HIP_L, KN_L}, {KN_L, AN_L},
                                   {AN_L, TOE_L},   {PELVIS, HIP_R}, {HIP_R, KN_R}, {KN_R, AN_R}, {AN_R, TOE_R}};

// углы позы, радианы: бедро/колено/плечо — вперёд положительно, «отвод» — рука в сторону
struct Ang {
    float hip[2] = {}, knee[2] = {}, foot[2] = {};
    float sh[2] = {}, shout[2] = {0.08f, 0.08f}, el[2] = {0.12f, 0.12f}, elout[2] = {};
    float lean = 0.03f, twist = 0, sway = 0, head_yaw = 0, head_pitch = 0, breathe = 0;
};
inline Ang mix(const Ang& a, const Ang& b, float t) {
    Ang r;
    auto m = [t](float x, float y) { return x + (y - x) * t; };
    for (int s = 0; s < 2; ++s) {
        r.hip[s] = m(a.hip[s], b.hip[s]), r.knee[s] = m(a.knee[s], b.knee[s]), r.foot[s] = m(a.foot[s], b.foot[s]);
        r.sh[s] = m(a.sh[s], b.sh[s]), r.shout[s] = m(a.shout[s], b.shout[s]);
        r.el[s] = m(a.el[s], b.el[s]), r.elout[s] = m(a.elout[s], b.elout[s]);
    }
    r.lean = m(a.lean, b.lean), r.twist = m(a.twist, b.twist), r.sway = m(a.sway, b.sway);
    r.head_yaw = m(a.head_yaw, b.head_yaw), r.head_pitch = m(a.head_pitch, b.head_pitch), r.breathe = m(a.breathe, b.breathe);
    return r;
}

// ходьба: ph — фаза шага (радианы), k — размах 0..1
inline Ang walk(float ph, float k = 1) {
    Ang a;
    const float s = std::sin(ph), c = std::cos(ph);
    for (int i = 0; i < 2; ++i) {
        const float sg = i ? -1.f : 1.f, si = s * sg, ci = c * sg;
        a.hip[i] = 0.44f * si * k;
        // нога идёт вперёд — колено сгибается; пик — когда бедро уже чуть впереди (иначе «пинок» назад)
        const float p = ph + (i ? 3.14159265f : 0.f);   // фаза своей ноги
        const float sw = std::max(0.f, std::cos(p - 0.55f));
        float load = std::max(0.f, std::cos(p - 2.0f));   // сразу после постановки ноги — лёгкий присед
        load *= load;
        a.knee[i] = (0.06f + 0.82f * sw * sw + 0.14f * load * load) * k;
        a.foot[i] = 0.3f * sw * k - 0.12f * std::max(0.f, -si) * k;
        (void)ci;
        a.sh[i] = -0.36f * si * k;
        a.el[i] = 0.22f + 0.28f * std::max(0.f, -si) * k;
    }
    a.twist = 0.09f * s * k;
    a.sway = 2.2f * s * k;
    a.lean = 0.07f;
    a.head_pitch = 0.04f;
    return a;
}

// покой: дыхание, перенос веса, взгляд по сторонам; seed — чтобы фигуры не дышали в такт
inline Ang idle(float t, float seed = 0) {
    Ang a;
    const float b = std::sin(t * 1.6f + seed);
    a.breathe = b;
    a.lean = 0.025f + 0.012f * b;
    a.sway = 2.6f * std::sin(t * 0.45f + seed);
    for (int i = 0; i < 2; ++i) {
        const float sg = i ? -1.f : 1.f;
        a.hip[i] = 0.03f * sg * std::sin(t * 0.45f + seed);
        a.knee[i] = 0.05f + 0.04f * std::max(0.f, sg * std::sin(t * 0.45f + seed));
        a.shout[i] = 0.11f + 0.015f * b;
        a.el[i] = 0.16f + 0.02f * b;
        a.sh[i] = 0.03f;
    }
    // взгляд: плавно в сторону, задержка, обратно
    const float look = std::sin(t * 0.37f + seed * 2) + 0.35f * std::sin(t * 0.91f + seed);
    a.head_yaw = 0.42f * std::clamp(look, -1.f, 1.f);
    a.head_pitch = 0.05f * std::sin(t * 0.6f + seed);
    a.twist = 0.12f * a.head_yaw;
    return a;
}

// приветствие правой рукой поверх позы: w — сила 0..1, t — время (махи)
inline Ang wave(Ang a, float t, float w) {
    if (w <= 0) return a;
    const int R = 1;
    a.shout[R] += (2.25f - a.shout[R]) * w;
    a.sh[R] += (0.25f - a.sh[R]) * w;
    a.elout[R] += (0.85f + 0.42f * std::sin(t * 9.f)) * w;
    a.el[R] += (0.1f - a.el[R]) * w;
    a.head_yaw *= 1 - 0.7f * w;
    return a;
}

// Прямая кинематика: суставы в мире. pos — точка на полу, yaw — куда смотрит, h — рост (по умолчанию 180 см)
struct Pose {
    V j[NJ];
    float head_r = 11;
    V face;   // куда смотрит лицо (единичный вектор, для «визора» на голове)
};
inline Pose solve(const Ang& a, V pos, float yaw, float h = 180) {
    const float k = h / 180.f;
    Pose p;
    V L[NJ];
    // сначала таз на высоте 0 — потом поставим ступни на пол
    const V pel{a.sway * 0.6f, 0, 0};
    auto pitch = [](V d, float an) {   // наклон вперёд (к +Z) в плоскости YZ
        const float c = std::cos(an), s = std::sin(an);
        return V{d.x, d.y * c - d.z * s, d.y * s + d.z * c};
    };
    auto limb = [&](float side, float out, float fwd) {   // вниз, отведено в сторону и вперёд
        V d{side * std::sin(out), -std::cos(out), 0};
        const float c = std::cos(fwd), s = std::sin(fwd);
        return V{d.x, d.y * c, -d.y * s};
    };
    L[PELVIS] = pel;
    L[CHEST] = pel + rot_y(pitch(V{0, 47 + 0.8f * a.breathe, 0}, a.lean), a.twist * 0.5f);
    L[NECK] = L[CHEST] + rot_y(pitch(V{0, 11, 0}, a.lean * 1.4f), a.twist);
    L[HEAD] = L[NECK] + rot_y(pitch(V{0, 13, 0}, a.head_pitch + a.lean), a.twist + a.head_yaw);
    for (int i = 0; i < 2; ++i) {
        const float side = i ? 1.f : -1.f;
        const int SH = i ? SH_R : SH_L, EL = i ? EL_R : EL_L, HA = i ? HA_R : HA_L;
        const int HIP = i ? HIP_R : HIP_L, KN = i ? KN_R : KN_L, AN = i ? AN_R : AN_L, TOE = i ? TOE_R : TOE_L;
        L[SH] = L[CHEST] + rot_y(V{side * 19.5f, -3 + 0.5f * a.breathe, 0}, a.twist);
        const V up_arm = rot_y(limb(side, a.shout[i], a.sh[i]), a.twist);
        L[EL] = L[SH] + up_arm * 28;
        const V fore = rot_y(limb(side, a.shout[i] + a.elout[i], a.sh[i] + a.el[i]), a.twist);
        L[HA] = L[EL] + fore * 25;
        L[HIP] = pel + rot_y(V{side * 10.5f, -4, 0}, -a.twist * 0.6f);
        L[KN] = L[HIP] + limb(side, 0.035f, a.hip[i]) * 44;
        L[AN] = L[KN] + limb(side, 0.0f, a.hip[i] - a.knee[i]) * 43;
        const float fp = a.hip[i] - a.knee[i] + a.foot[i];   // стопа: вперёд, с наклоном голени
        L[TOE] = L[AN] + V{0, -6.5f + 9.f * std::sin(fp) * 0.6f, 13.5f * std::cos(fp * 0.6f)};
    }
    // ступни на пол: нижняя точка ног — на высоте лодыжки
    float lo = 1e9f;
    for (int jj : {AN_L, AN_R, TOE_L, TOE_R}) lo = std::min(lo, L[jj].y - (jj == TOE_L || jj == TOE_R ? 2.f : 7.f));
    for (int jj = 0; jj < NJ; ++jj) {
        V q = L[jj];
        q.y -= lo;
        p.j[jj] = pos + rot_y(q * k, yaw);
    }
    p.head_r = 11 * k;
    p.face = rot_y(rot_y(V{0, 0, 1}, a.twist + a.head_yaw), yaw);
    return p;
}

// Камера сцены: стоит на +Z и смотрит на центр сцены сверху вниз под углом
struct Cam {
    float eye_h = 250, dist = 640, aim_h = 88, f = 900;
    float ox = 0, oy = 0;   // сдвиг экрана: куда попадает центр сцены
    float pit() const { return std::atan2(eye_h - aim_h, dist); }
    // в координаты камеры: x вправо, y вверх, z — глубина (вперёд от камеры, > 0)
    // взгляд камеры: (0, −sin θ, −cos θ), верх: (0, cos θ, −sin θ); точка прицела даёт y = 0
    V view(V p) const {
        const float th = pit(), c = std::cos(th), s = std::sin(th);
        const V r{p.x, p.y - eye_h, p.z - dist};
        return {r.x, r.y * c - r.z * s, -r.y * s - r.z * c};
    }
    float depth(V p) const { return view(p).z; }
    ImVec2 proj(V p) const {
        const V v = view(p);
        const float z = std::max(1.f, v.z);
        return ImVec2(ox + f * v.x / z, oy - f * v.y / z);
    }
    float scale_at(V p) const { return f / std::max(1.f, depth(p)); }   // пикселей на сантиметр
};

}  // namespace fig
