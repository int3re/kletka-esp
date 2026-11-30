// Сырые чтения по «рецептам» снимка — общие для сканера и отрисовки.
#pragma once
#include "memory.h"
#include "snapshot.h"

// признак «уже не нужен» сработал (открыт/использован/разбит/дверь отперли)
inline bool flags_done(const Process& p, const std::vector<DoneFlag>& flags) {
    for (const auto& f : flags) {
        if (f.kind == DoneFlag::Never) return true;
        if (f.kind == DoneFlag::PtrSet) {
            if (vh(p.u64(f.addr))) return true;
            continue;
        }
        uint8_t b;
        if (!p.read(f.addr, &b, 1)) continue;
        if (f.kind == DoneFlag::BitSet && (b & f.mask)) return true;
        if (f.kind == DoneFlag::BitClear && !(b & f.mask)) return true;
    }
    return false;
}

// разбитый ящик: HP <= 0 при НЕнулевом MaxHP (0/0 — набор ещё не заполнен, а не «разбит»)
inline bool cont_broken(const Process& p, uint64_t h, uint64_t m) {
    if (!h) return false;
    const float hp = p.f32(h), mx = m ? p.f32(m) : 1.0f;
    return hp <= 0 && mx > 0;
}

inline bool read_flag(const Process& p, const BoolRecipe& r) {
    if (!r) return false;
    uint8_t b = 0;
    return p.read(r.addr, &b, 1) && (b & r.mask);
}

// Поставить/снять флаг, не трогая соседние биты того же байта (у FBoolProperty они общие).
inline bool set_flag(const Process& p, const BoolRecipe& r, bool on) {
    if (!r) return false;
    uint8_t b = 0;
    if (!p.read(r.addr, &b, 1)) return false;
    const uint8_t nb = on ? uint8_t(b | r.mask) : uint8_t(b & ~r.mask);
    return nb == b || p.write(r.addr, &nb, 1);
}
