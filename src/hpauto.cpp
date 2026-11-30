#include "hpauto.h"

#include <cstring>

namespace {

const char* const PLAYER_HINTS[] = {"hero", "player", "character", "pawn", "protagonist"};
const char* const NPC_HINTS[] = {"ai",   "enemy", "bot",    "boss",  "monster",  "creature", "vehicle",
                                 "corpse", "trap", "door", "napalm", "teleport", "locker"};

int looks_like_player(const HpSet& h) {
    const std::string s = lower(h.owner_class + " " + h.owner_name);
    for (const char* k : NPC_HINTS)
        if (has(s, k)) return 0;
    for (const char* k : PLAYER_HINTS)
        if (has(s, k)) return 2;
    return 1;
}

}  // namespace

HpScan scan_health_sets(ue::UE& u) {
    const double t0 = now_s();
    HpScan out;
    Process& p = u.proc();
    std::vector<ue::UE::SlotRaw> table;
    if (!u.read_table(table)) return out;

    // локальный игрок: PlayerController с ненулевым Player
    uint64_t own_ps = 0, own_pawn = 0;
    std::unordered_map<uint64_t, int> kind;   // класс -> 0 нет, 1 набор здоровья, 2 PlayerController
    std::vector<uint64_t> sets;
    for (const auto& s : table) {
        if (!s.obj || (s.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t c = u.obj_class(s.obj);
        if (!c) continue;
        auto it = kind.find(c);
        if (it == kind.end()) {
            int k = 0;
            if (ue::ClassData* d = u.cls(c)) {
                if (has(d->name, "PlayerController")) {
                    k = 2;
                } else if (has(d->name, "AttributeSet") || has(d->name, "HealthSet")) {
                    const auto& pm = u.props(c);
                    k = pm.contains("Health") && pm.contains("MaxHealth") ? 1 : 0;
                }
            }
            it = kind.emplace(c, k).first;
        }
        if (it->second == 1) sets.push_back(s.obj);
        if (it->second == 2 && !own_ps) {
            if (u.is_local_pc(s.obj)) {   // контроллеры друзей у хоста — мимо
                if (auto so = u.prop(c, "PlayerState")) own_ps = p.u64(s.obj + *so);
                for (const char* k : {"AcknowledgedPawn", "Pawn"})
                    if (auto o = u.prop(c, k)) {
                        const uint64_t v = p.u64(s.obj + *o);
                        if (vh(v)) {
                            own_pawn = v;
                            break;
                        }
                    }
            }
        }
    }
    const uint64_t own_set = own_pawn ? u.health_component_set(own_pawn) : 0;

    for (uint64_t o : sets) {
        const std::string& sn = u.fname(p.u32(o + 0x18));
        if (sn.empty() || sn.starts_with("Default__")) continue;   // CDO
        HpSet h;
        h.obj = o;
        h.cls = u.obj_class(o);
        h.cls_name = u.class_name(o);
        const auto& pm = u.props(h.cls);
        h.h = o + pm.at("Health").off + 0xC;   // FGameplayAttributeData: BaseValue@+8, CurrentValue@+0xC
        h.m = o + pm.at("MaxHealth").off + 0xC;
        h.owner = p.u64(o + 0x20);
        if (vh(h.owner)) {
            h.owner_class = u.class_name(h.owner);
            h.owner_name = u.obj_name(h.owner);
            if (has(h.owner_class, "PlayerState")) h.player_name = u.player_name(h.owner);
        }
        h.human = !h.player_name.empty();
        h.looks = looks_like_player(h);
        h.own = (own_ps && h.owner == own_ps) || (own_set && o == own_set);
        out.sets.push_back(std::move(h));
    }
    // свой набор: авторитетный (HealthComponent) важнее любого другого у того же PlayerState
    for (size_t i = 0; i < out.sets.size(); ++i)
        if (out.sets[i].own && (out.own < 0 || out.sets[i].obj == own_set)) out.own = int(i);
    for (size_t i = 0; i < out.sets.size(); ++i) out.sets[i].own = int(i) == out.own;
    if (out.own >= 0) {
        out.own_name = out.sets[out.own].player_name;
        if (out.own_name.empty() && own_ps) out.own_name = u.player_name(own_ps);
    }
    // люди вперёд, затем похожие на игрока, затем раненые
    std::stable_sort(out.sets.begin(), out.sets.end(), [&](const HpSet& a, const HpSet& b) {
        if (a.own != b.own) return a.own;
        if (a.human != b.human) return a.human;
        return a.looks > b.looks;
    });
    out.own = out.sets.empty() || !out.sets[0].own ? -1 : 0;
    out.ms = (now_s() - t0) * 1000;
    return out;
}

bool hp_set_valid(const Process& p, uint64_t guobj, const HpSet& s) {
    if (!s.obj || p.u64(s.obj + 0x10) != s.cls) return false;   // класс не поменялся
    const uint32_t idx = p.u32(s.obj + 0xC);
    const uint64_t objects = p.u64(guobj);
    const uint64_t chunk = objects ? p.u64(objects + uint64_t(idx >> 16) * 8) : 0;
    if (!vh(chunk)) return false;
    uint8_t b[16];
    if (!p.read(chunk + uint64_t(idx & 0xFFFF) * ue::ITEM, b, 16)) return false;
    uint32_t fl;
    uint64_t o;
    memcpy(&fl, b + 4, 4);
    memcpy(&o, b + 8, 8);
    return o == s.obj && !(fl & ue::DEAD_FLAGS);   // слот всё ещё наш и объект жив
}

bool hp_write(const Process& p, uint64_t cur_addr, float v) {
    if (!cur_addr) return false;
    return p.wr<float>(cur_addr, v) && p.wr<float>(cur_addr - 4, v);
}
