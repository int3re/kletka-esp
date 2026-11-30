#include "ue.h"

#include <cstring>
#include <stdexcept>
#include <unordered_set>

namespace ue {
namespace {

template <class T>
T get(const std::vector<uint8_t>& b, size_t off) {
    T v{};
    if (off + sizeof(T) <= b.size()) memcpy(&v, b.data() + off, sizeof(T));
    return v;
}

std::string latin1_to_utf8(const uint8_t* s, size_t n) {
    std::string r;
    r.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        const uint8_t c = s[i];
        if (c < 0x80) {
            r.push_back(char(c));
        } else {
            r.push_back(char(0xC0 | (c >> 6)));
            r.push_back(char(0x80 | (c & 0x3F)));
        }
    }
    return r;
}

const char* const SKEL_BONES[] = {"Head",       "neck_01",    "spine_05",   "spine_01",   "pelvis",
                                  "clavicle_l", "upperarm_l", "lowerarm_l", "hand_l",     "clavicle_r",
                                  "upperarm_r", "lowerarm_r", "hand_r",     "thigh_l",    "calf_l",
                                  "foot_l",     "thigh_r",    "calf_r",     "foot_r"};
const char* const SKEL_LINKS[][2] = {
    {"Head", "neck_01"},         {"neck_01", "spine_05"},     {"spine_05", "spine_01"},   {"spine_01", "pelvis"},
    {"spine_05", "clavicle_l"},  {"clavicle_l", "upperarm_l"}, {"upperarm_l", "lowerarm_l"}, {"lowerarm_l", "hand_l"},
    {"spine_05", "clavicle_r"},  {"clavicle_r", "upperarm_r"}, {"upperarm_r", "lowerarm_r"}, {"lowerarm_r", "hand_r"},
    {"pelvis", "thigh_l"},       {"thigh_l", "calf_l"},       {"calf_l", "foot_l"},
    {"pelvis", "thigh_r"},       {"thigh_r", "calf_r"},       {"calf_r", "foot_r"}};
// мелкие/служебные кости, которые не рисуем в «общем» скелете (по словам имени)
const std::unordered_set<std::string> SKEL_DETAIL = {
    "finger", "eye",   "lid",    "lowerlid", "upperlid", "ball",   "whisker", "whiskers", "twitch",
    "toe",    "toes",  "thumb",  "index",    "middle",   "ring",   "pinky",   "ik",       "vb",
    "twist",  "corrective", "socket", "weapon", "attach", "lip",  "tongue",  "ear",      "brow",
    "teeth",  "metacarpal", "in",  "out",    "fwd",      "bck",    "bend",    "pole",     "target",
    "prop",   "camera", "root"};

V3 qrot(const double q[4], V3 v) {
    const double qx = q[0], qy = q[1], qz = q[2], qw = q[3];
    const double tx = 2.0 * (qy * v.z - qz * v.y);
    const double ty = 2.0 * (qz * v.x - qx * v.z);
    const double tz = 2.0 * (qx * v.y - qy * v.x);
    return {v.x + qw * tx + (qy * tz - qz * ty), v.y + qw * ty + (qz * tx - qx * tz),
            v.z + qw * tz + (qx * ty - qy * tx)};
}

// F7 /0 [reg+B0h], imm32 — test dword ptr [r+0B0h], 400h / 400000h
bool has_test_b0(const std::vector<uint8_t>& code, uint32_t imm) {
    for (size_t i = 0; i + 10 <= code.size(); ++i) {
        if (code[i] != 0xF7 || code[i + 1] < 0x80 || code[i + 1] > 0x87) continue;
        if (get<uint32_t>(code, i + 2) != 0xB0) continue;
        if (get<uint32_t>(code, i + 6) == imm) return true;
    }
    return false;
}

}  // namespace

bool ClassData::chain_has(std::string_view n) const {
    for (const auto& c : chain)
        if (c == n) return true;
    return false;
}
bool ClassData::chain_sub(std::string_view n) const {
    for (const auto& c : chain)
        if (has(c, n)) return true;
    return false;
}

// ======================= поиск глобалов =======================
void UE::resolve() {
    // RW-регионы модуля игры читаем ОДИН раз — по ним ищутся и GNames, и GUObjectArray
    ModRegions mod;
    for (auto [b, sz] : p_.rw_regions(true)) {
        std::vector<uint8_t> buf(sz);
        if (p_.read(b, buf.data(), sz)) mod.emplace_back(b, std::move(buf));
    }
    gnames_fast_ = resolve_gnames_fast(mod);
    if (!gnames_fast_) resolve_gnames(mod);
    resolve_guobj(mod);
}

// Быстрый путь: FNameEntryAllocator в .data модуля, у которого блок 0 начинается с
// записей «None» и «ByteProperty» (первые жёстко заданные имена движка). Не нужно
// перебирать гигабайты кучи в поисках опорной строки.
bool UE::resolve_gnames_fast(const ModRegions& mod) {
    for (const auto& [b, buf] : mod) {
        const size_t s = buf.size();
        auto rd64 = [&](uint64_t a) -> uint64_t {
            if (a >= b && a + 8 <= b + s) return get<uint64_t>(buf, size_t(a - b));
            return p_.u64(a);
        };
        for (size_t i = 0; i + 4 < s / 8; ++i) {
            const uint32_t cb = get<uint32_t>(buf, i * 8 + 8);
            const uint32_t cur = get<uint32_t>(buf, i * 8 + 12);
            if (!(cb < 8192 && cur > 0 && cur <= BLOCKSZ)) continue;
            const uint64_t blocks = b + i * 8 + 0x10;
            const uint64_t b0 = rd64(blocks);
            if (!vh(b0) || !vh(rd64(blocks + uint64_t(cb) * 8)) || rd64(blocks + uint64_t(cb + 1) * 8) != 0) continue;
            uint8_t e[20];
            if (!p_.read(b0, e, sizeof e)) continue;
            uint16_t h0, h1;
            memcpy(&h0, e, 2);
            memcpy(&h1, e + 6, 2);
            if ((h0 >> 6) == 4 && !(h0 & 1) && memcmp(e + 2, "None", 4) == 0 && (h1 >> 6) == 12 && !(h1 & 1) &&
                memcmp(e + 8, "ByteProperty", 12) == 0) {
                gnames_ = b + i * 8;
                blocks_ = blocks;
                return true;
            }
        }
    }
    return false;
}

// Запасной путь (как в Python-версии): найти запись «ByteProperty» в куче, затем аллокатор,
// в блоках которого она лежит.
void UE::resolve_gnames(const ModRegions& mod) {
    const std::string_view needle = "ByteProperty";
    uint64_t known = 0;
    std::vector<uint8_t> buf;
    constexpr size_t CH = 16u << 20;
    for (auto [b, s] : p_.rw_regions(false)) {
        for (size_t off = 0; off < s && !known; off += CH) {
            const size_t n = std::min(CH + 32, s - off);
            buf.resize(n);
            if (!p_.read(b + off, buf.data(), n)) continue;
            std::string_view sv(reinterpret_cast<const char*>(buf.data()), n);
            for (size_t i = sv.find(needle); i != std::string_view::npos; i = sv.find(needle, i + 1)) {
                if (i < 2) continue;
                const uint16_t hdr = get<uint16_t>(buf, i - 2);
                if ((hdr >> 6) == needle.size() && (hdr & 1) == 0) {
                    known = b + off + i - 2;
                    break;
                }
            }
        }
        if (known) break;
    }
    if (!known) throw std::runtime_error("не нашёл опорную FName-запись (ByteProperty)");
    for (const auto& [b, mb] : mod) {
        const size_t s = mb.size();
        auto rd64 = [&](uint64_t a) -> uint64_t {
            if (a >= b && a + 8 <= b + s) return get<uint64_t>(mb, size_t(a - b));
            return p_.u64(a);
        };
        for (size_t i = 0; i + 4 < s / 8; ++i) {
            const uint32_t cb = get<uint32_t>(mb, i * 8 + 8);
            const uint32_t cur = get<uint32_t>(mb, i * 8 + 12);
            if (!(cb < 8192 && cur > 0 && cur <= BLOCKSZ)) continue;
            const uint64_t blocks = b + i * 8 + 0x10;
            if (!vh(rd64(blocks))) continue;
            if (!vh(rd64(blocks + uint64_t(cb) * 8)) || rd64(blocks + uint64_t(cb + 1) * 8) != 0) continue;
            for (uint32_t j = 0; j <= cb; ++j) {
                const uint64_t bj = rd64(blocks + uint64_t(j) * 8);
                if (bj && bj <= known && known < bj + BLOCKSZ) {
                    gnames_ = b + i * 8;
                    blocks_ = blocks;
                    return;
                }
            }
        }
    }
    throw std::runtime_error("не нашёл GNames");
}

void UE::resolve_guobj(const ModRegions& mod) {
    for (const auto& [b, buf] : mod) {
        const size_t s = buf.size();
        for (size_t i = 0; i + 4 < s / 8; ++i) {
            const uint64_t objects = get<uint64_t>(buf, i * 8);
            const uint32_t maxE = get<uint32_t>(buf, i * 8 + 16), numE = get<uint32_t>(buf, i * 8 + 20);
            const uint32_t maxC = get<uint32_t>(buf, i * 8 + 24), numC = get<uint32_t>(buf, i * 8 + 28);
            if (maxE == 0 || maxE % NPC || maxE > 8'000'000) continue;
            if (!(numE > 1000 && numE <= maxE)) continue;
            if (maxC != maxE / NPC || !(numC >= 1 && numC <= maxC)) continue;
            if (numC < (numE + NPC - 1) / NPC) continue;
            if (!vh(objects)) continue;
            const uint64_t cp0 = p_.u64(objects);
            if (!vh(cp0)) continue;
            int good = 0;
            for (int k = 1; k < 8; ++k) {
                const uint64_t o = p_.u64(cp0 + 8 + uint64_t(k) * ITEM);
                if (vh(o) && obj_class(o) && !class_name(o).empty()) ++good;
            }
            if (good >= 4) {
                guobj_ = b + i * 8;
                return;
            }
        }
    }
    throw std::runtime_error("не нашёл GUObjectArray");
}

// ======================= имена =======================
const std::string& UE::fname(uint32_t idx) {
    static const std::string empty;
    if (auto it = names_.find(idx); it != names_.end()) return it->second;
    if (!blocks_) return empty;
    const uint32_t block = idx >> 16, off = (idx & 0xFFFF) * 2;
    uint64_t bb;
    if (auto it = block_cache_.find(block); it != block_cache_.end()) {
        bb = it->second;
    } else {
        bb = p_.u64(blocks_ + uint64_t(block) * 8);
        if (vh(bb)) block_cache_[block] = bb;   // ещё не выделенный блок не запоминаем
    }
    if (!vh(bb)) return empty;
    const uint16_t hdr = p_.u16(bb + off);
    const uint32_t len = hdr >> 6;
    const bool wide = hdr & 1;
    if (len == 0 || len > 128) return empty;
    uint8_t raw[256];
    if (!p_.read(bb + off + 2, raw, len * (wide ? 2 : 1))) return empty;
    std::string r = wide ? to_utf8(reinterpret_cast<const wchar_t*>(raw), len) : latin1_to_utf8(raw, len);
    return names_.emplace(idx, std::move(r)).first->second;
}

std::string UE::read_fstring(uint64_t addr, uint32_t max) {
    const uint64_t data = p_.u64(addr);
    const uint32_t num = p_.u32(addr + 8);
    if (!vh(data) || !num || num > max) return {};
    std::wstring w(num, L'\0');
    if (!p_.read(data, w.data(), num * 2)) return {};
    while (!w.empty() && w.back() == L'\0') w.pop_back();
    return to_utf8(w.data(), w.size());
}

// ======================= классы =======================
ClassData* UE::cls(uint64_t c, bool validate) {
    if (!vh(c)) return nullptr;
    if (auto it = classes_.find(c); it != classes_.end()) {
        if (!validate) return &it->second;
        // подпись класса = (имя, предок): новый этаж мог положить по этому адресу
        // ДРУГОЙ класс, или класс догрузился — тогда всё запомненное о нём сбрасываем
        const uint32_t ni = p_.u32(c + 0x18);
        const uint64_t sup = p_.u64(c + 0x40);
        if (ni == it->second.name_idx && sup == it->second.super && it->second.complete) return &it->second;
        classes_.erase(it);
    }
    ClassData d;
    d.name_idx = p_.u32(c + 0x18);
    d.super = p_.u64(c + 0x40);
    d.name = fname(d.name_idx);
    uint64_t x = c;
    for (int g = 0; vh(x) && g < 24; ++g) {
        const std::string& n = fname(p_.u32(x + 0x18));
        d.chain.push_back(n.empty() ? std::string("?") : n);
        x = p_.u64(x + 0x40);
    }
    d.complete = !d.chain.empty() && d.chain.back() == "Object";
    return &classes_.emplace(c, std::move(d)).first->second;
}

std::string UE::class_name(uint64_t o) {
    const uint64_t c = obj_class(o);
    if (!c) return {};
    if (ClassData* d = cls(c)) return d->name;
    return {};
}

const PropMap& UE::props(uint64_t c) {
    static const PropMap empty;
    ClassData* d = cls(c);
    if (!d) return empty;
    if (d->props) return *d->props;
    auto pm = std::make_shared<PropMap>();
    std::vector<uint32_t> objp;
    uint64_t x = c;
    // ВСЯ цепочка наследования (у врагов 11 уровней: Controller лежит в Pawn)
    for (int g = 0; vh(x) && g < 24; ++g) {
        uint64_t node = p_.u64(x + 0x50);   // ChildProperties
        for (int seen = 0; vh(node) && seen < 1024; ++seen) {
            uint8_t raw[0x48];
            if (!p_.read(node, raw, sizeof raw)) break;
            uint64_t fc, next;
            uint32_t ni, off;
            memcpy(&fc, raw + 0x8, 8);
            memcpy(&next, raw + 0x18, 8);
            memcpy(&ni, raw + 0x20, 4);
            memcpy(&off, raw + 0x44, 4);
            const std::string& nm = fname(ni);
            // смещения бывают большими: у PlayerCameraManager ModifierList лежит на +0x2710
            if (!nm.empty() && off > 0 && off < 0x10000 && !pm->contains(nm)) {
                const uint32_t ty = vh(fc) ? p_.u32(fc) : 0;
                pm->emplace(nm, Prop{off, ty, node});
                if (ty && fname(ty) == "ObjectProperty") objp.push_back(off);
            }
            node = next;
        }
        x = p_.u64(x + 0x40);   // SuperStruct
    }
    d->props = std::move(pm);
    d->obj_props = std::move(objp);
    return *d->props;
}

std::optional<uint32_t> UE::prop(uint64_t c, std::string_view name) {
    const PropMap& pm = props(c);
    if (auto it = pm.find(name); it != pm.end()) return it->second.off;
    return std::nullopt;
}

bool UE::is_enemy_class(uint64_t c) {
    ClassData* d = cls(c);
    if (!d) return false;
    if (!d->enemy) d->enemy = cls::is_enemy_class(d->name, d->chain);
    return *d->enemy;
}

// ======================= таблица объектов =======================
bool UE::read_table(std::vector<SlotRaw>& out) {
    struct Hdr {
        uint64_t objects, prealloc;
        uint32_t maxE, numE, maxC, numC;
    } h{};
    if (!p_.read(guobj_, &h, sizeof h) || !vh(h.objects) || h.numE == 0 || h.numE > h.maxE ||
        h.numC == 0 || h.numC > 512)
        return false;
    std::vector<uint64_t> chunks(h.numC);
    if (!p_.read(h.objects, chunks.data(), chunks.size() * 8)) return false;
    out.resize(h.numE);
    std::vector<uint8_t> buf;
    for (uint32_t ci = 0; ci < h.numC; ++ci) {
        const uint32_t lo = ci * NPC;
        if (lo >= h.numE) break;
        const uint32_t cnt = std::min(NPC, h.numE - lo);
        buf.resize(size_t(cnt) * ITEM);
        if (!vh(chunks[ci]) || !p_.read(chunks[ci], buf.data(), buf.size())) {
            for (uint32_t k = 0; k < cnt; ++k) out[lo + k] = {};
            continue;
        }
        for (uint32_t k = 0; k < cnt; ++k) {
            const uint8_t* it = buf.data() + size_t(k) * ITEM;
            SlotRaw& s = out[lo + k];
            memcpy(&s.flags, it + 4, 4);
            memcpy(&s.obj, it + 8, 8);
            memcpy(&s.extra, it + 16, 8);
            if (!vh(s.obj)) s.obj = 0;
        }
    }
    return true;
}

uint64_t UE::slot_addr(uint64_t obj) {
    const uint32_t idx = p_.u32(obj + 0xC);
    const uint64_t objects = p_.u64(guobj_);
    const uint64_t chunk = objects ? p_.u64(objects + uint64_t(idx >> 16) * 8) : 0;
    return vh(chunk) ? chunk + uint64_t(idx & 0xFFFF) * ITEM : 0;
}

bool UE::object_alive(uint64_t obj) {
    if (!vh(obj)) return false;
    const uint64_t slot = slot_addr(obj);
    if (!slot) return false;
    uint8_t b[16];
    if (!p_.read(slot, b, 16)) return false;
    uint32_t fl;
    uint64_t o;
    memcpy(&fl, b + 4, 4);
    memcpy(&o, b + 8, 8);
    return o == obj && !(fl & DEAD_FLAGS);
}

// ======================= флаги (FBoolProperty) =======================
// FBoolProperty (проверено на 5.7): Offset_Internal@+0x44, FieldSize@+0x70,
// ByteOffset@+0x71, ByteMask@+0x72, FieldMask@+0x73. Значение = байт[Offset+ByteOffset] & ByteMask.
std::optional<bool> UE::bool_prop(uint64_t obj, std::string_view name) {
    BoolRecipe r = bool_recipe(obj, name);
    if (!r) return std::nullopt;
    uint8_t b = 0;
    if (!p_.read(r.addr, &b, 1)) return false;
    return (b & r.mask) != 0;
}

BoolRecipe UE::bool_recipe(uint64_t obj, std::string_view name) {
    if (!vh(obj)) return {};
    const uint64_t c = obj_class(obj);
    ClassData* d = cls(c);
    if (!d) return {};
    auto it = d->bools.find(name);
    if (it == d->bools.end()) {
        std::pair<uint32_t, uint8_t> info{0, 0};
        const PropMap& pm = props(c);
        d = cls(c);   // props() не удаляет записи, но перечитаем указатель для ясности
        if (auto pi = pm.find(name); pi != pm.end() && fname(pi->second.type) == "BoolProperty") {
            uint8_t raw[4];
            if (p_.read(pi->second.node + 0x70, raw, 4)) info = {pi->second.off + raw[1], raw[2] ? raw[2] : 0xFF};
        }
        it = d->bools.emplace(std::string(name), info).first;
    }
    if (!it->second.second) return {};
    return {obj + it->second.first, it->second.second};
}

// ======================= актёры =======================
std::pair<uint64_t, uint32_t> UE::root_recipe(uint64_t actor) {
    const uint32_t rc_off = prop(obj_class(actor), "RootComponent").value_or(AACTOR_ROOT);
    const uint64_t rc = p_.u64(actor + rc_off);
    if (!vh(rc)) return {0, 0};
    return {rc, prop(obj_class(rc), "RelativeLocation").value_or(SCENE_RELLOC)};
}

std::optional<V3> UE::read_loc(uint64_t rc, uint32_t rel) {
    if (!rc) return std::nullopt;
    V3 v;
    if (!p_.read(rc + rel, &v, 24) || !sane(v)) return std::nullopt;
    // ровно начало координат = актёр создан, но ещё не поставлен на уровень
    // (так висят запасные рычаги щитка). Метка уехала бы в случайное место.
    if (v.x == 0 && v.y == 0 && v.z == 0) return std::nullopt;
    return v;
}

std::optional<V3> UE::actor_location(uint64_t actor) {
    auto [rc, rel] = root_recipe(actor);
    return read_loc(rc, rel);
}

std::vector<uint64_t> UE::actor_mesh_components(uint64_t actor) {
    std::vector<uint64_t> out;
    const uint64_t c = obj_class(actor);
    props(c);
    ClassData* d = cls(c);
    if (!d) return out;
    const std::vector<uint32_t> offs = d->obj_props;   // копия: дальше cls() может добавлять записи
    for (uint32_t off : offs) {
        const uint64_t p = p_.u64(actor + off);
        if (!vh(p) || std::find(out.begin(), out.end(), p) != out.end()) continue;
        if (has(class_name(p), "MeshComponent")) out.push_back(p);
    }
    return out;
}

uint64_t UE::world_of(uint64_t actor) {
    const uint64_t lvl = p_.u64(actor + 0x20);   // Outer(актёр) = ULevel, Outer(ULevel) = UWorld
    const uint64_t w = vh(lvl) ? p_.u64(lvl + 0x20) : 0;
    return vh(w) ? w : 0;
}

std::optional<int> UE::team_of(uint64_t actor) {
    if (!vh(actor)) return std::nullopt;
    auto to = prop(obj_class(actor), "MyTeamID");
    if (!to) return std::nullopt;
    uint8_t b;
    if (!p_.read(actor + *to, &b, 1)) return std::nullopt;
    return b;
}

bool UE::has_controller(uint64_t pawn) {
    auto off = prop(obj_class(pawn), "Controller");
    return off && vh(p_.u64(pawn + *off));
}

bool UE::is_local_pc(uint64_t pc) {
    const uint64_t c = obj_class(pc);
    ClassData* d = c ? cls(c) : nullptr;
    if (!d || !d->chain_has("PlayerController")) return false;
    auto po = prop(c, "Player");
    const uint64_t pl = po ? p_.u64(pc + *po) : 0;
    if (!vh(pl)) return false;
    const uint64_t plc = obj_class(pl);
    ClassData* pd = plc ? cls(plc) : nullptr;
    return pd && pd->chain_has("LocalPlayer");
}

uint64_t UE::health_component_set(uint64_t pawn) {
    const uint64_t c = obj_class(pawn);
    if (auto hco = prop(c, "HealthComponent")) {
        const uint64_t hc = p_.u64(pawn + *hco);
        if (vh(hc))
            if (auto hso = prop(obj_class(hc), "HealthSet")) {
                const uint64_t v = p_.u64(hc + *hso);
                if (vh(v)) return v;
            }
    }
    if (auto hs = prop(c, "HealthSet")) {
        const uint64_t v = p_.u64(pawn + *hs);
        if (vh(v)) return v;
    }
    return 0;
}

std::string UE::player_name(uint64_t ps) {
    if (!vh(ps)) return {};
    auto off = prop(obj_class(ps), "PlayerNamePrivate");
    return off ? read_fstring(ps + *off) : std::string();
}

// ======================= предметы =======================
std::optional<ItemInfo> UE::world_item_info(uint64_t actor, uint64_t* mesh_out) {
    const uint64_t c = obj_class(actor);
    if (mesh_out) {
        auto mo = prop(c, "StaticMesh");
        const uint64_t m = mo ? p_.u64(actor + *mo) : 0;
        *mesh_out = vh(m) ? m : 0;
    }
    auto dof = prop(c, "InItemDef");
    if (!dof) return std::nullopt;
    const uint64_t dcls = p_.u64(actor + *dof);
    if (!vh(dcls)) return std::nullopt;
    const uint32_t sig = p_.u32(dcls + 0x18);
    if (auto it = itemdefs_.find(dcls); it != itemdefs_.end() && it->second.sig == sig) return it->second.info;
    ItemInfo info;
    std::vector<std::string> frags;
    const uint64_t cdo = p_.u64(dcls + CDO_OFF);
    if (vh(cdo))
        if (auto fo = prop(obj_class(cdo), "Fragments")) {
            const uint64_t data = p_.u64(cdo + *fo);
            const uint32_t num = std::min<uint32_t>(p_.u32(cdo + *fo + 8), 24);
            for (uint32_t k = 0; vh(data) && k < num; ++k) {
                const uint64_t f = p_.u64(data + uint64_t(k) * 8);
                if (!vh(f)) continue;
                const std::string fc = class_name(f);
                frags.push_back(fc);
                if (fc == "InventoryFragment_ItemBasic") {
                    if (auto o = prop(obj_class(f), "Category")) info.category = p_.u8(f + *o);
                } else if (fc == "InventoryFragment_Upgrade") {
                    info.upgrade = true;
                } else if (fc == "InventoryFragment_Cost") {
                    if (auto o = prop(obj_class(f), "Cost")) info.cost = int(p_.u32(f + *o));
                }
            }
        }
    // Category=0 — «без категории» (так у бутылок): доопределяем по фрагментам
    if (!info.category) {
        if (std::find(frags.begin(), frags.end(), "InventoryFragment_Consumable") != frags.end())
            info.category = 3;
        else if (std::any_of(frags.begin(), frags.end(), [](const std::string& f) { return has(f, "Weapon"); }))
            info.category = 1;
    }
    info.def_name = obj_name(dcls);
    if (info.category == 7 || cls::is_upgrade_item(info.def_name)) info.upgrade = true;
    if (info.def_name.empty()) info.def_name = "?";
    itemdefs_[dcls] = {sig, info};
    return info;
}

std::unordered_map<std::string, std::string> UE::rarity_from(const std::vector<uint64_t>& assets) {
    // LeResourceDataAsset: ItemClass (TSoftClassPtr) -> ResourceRarity (тег Resource.Rarity.X)
    std::unordered_map<std::string, std::string> out;
    for (uint64_t o : assets) {
        const uint64_t c = obj_class(o);
        auto io = prop(c, "ItemClass"), ro = prop(c, "ResourceRarity");
        if (!io || !ro) continue;
        std::string asset;
        for (uint64_t base : {o + *io + 8, o + *io}) {   // weak(8) + FTopLevelAssetPath
            const std::string& pkg = fname(p_.u32(base));
            const std::string& ast = fname(p_.u32(base + 8));
            if (!pkg.empty() && !ast.empty() && pkg[0] == '/') {
                asset = ast;
                break;
            }
        }
        const std::string& tag = fname(p_.u32(o + *ro));
        if (!asset.empty() && tag.starts_with("Resource.Rarity.")) out[asset] = tag.substr(tag.rfind('.') + 1);
    }
    return out;
}

// ======================= скелет =======================
uint64_t UE::pawn_mesh(uint64_t pawn) {
    const uint64_t c = obj_class(pawn);
    for (const char* k : {"Mesh", "SkeletalMesh", "CharacterMesh"})
        if (auto o = prop(c, k)) {
            const uint64_t m = p_.u64(pawn + *o);
            if (vh(m) && has(class_name(m), "Skeletal")) return m;
        }
    for (uint64_t m : actor_mesh_components(pawn))
        if (has(class_name(m), "Skeletal")) return m;
    return 0;
}

std::optional<std::pair<uint32_t, uint32_t>> UE::skel_offsets(uint64_t mesh) {
    const uint64_t c = obj_class(mesh);
    if (ClassData* d = cls(c); d && d->skel) return d->skel;
    // одно чтение блока компонента вместо сотен мелких
    std::vector<uint8_t> blk(0xB10);
    if (!p_.read(mesh + 0x100, blk.data(), blk.size())) return std::nullopt;
    auto at = [&](uint32_t off) { return size_t(off - 0x100); };
    // массив трансформов костей: TArray<FTransform>, шаг 96, кость 0 в (0,0,0)
    uint32_t bone_arr = 0;
    for (uint32_t off = 0x300; off < 0xC00; off += 8) {
        const uint64_t data = get<uint64_t>(blk, at(off));
        const uint32_t num = get<uint32_t>(blk, at(off) + 8), mx = get<uint32_t>(blk, at(off) + 12);
        if (!vh(data) || !(num > 10 && num < 400) || mx < num) continue;
        double t[2][3];
        if (!p_.read(data + T_TRANS, t[0], 24) || !p_.read(data + TRANSFORM_SIZE + T_TRANS, t[1], 24)) continue;
        if (std::fabs(t[0][0]) < 0.01 && std::fabs(t[0][1]) < 0.01 && std::fabs(t[0][2]) < 0.01 &&
            std::fabs(t[1][2]) > 10 && std::fabs(t[1][2]) < 300) {   // крыса: таз на 26 см
            bone_arr = off;
            break;
        }
    }
    const uint64_t owner = p_.u64(mesh + 0x20);
    auto aloc = vh(owner) ? actor_location(owner) : std::nullopt;
    uint32_t c2w = 0;
    if (aloc)
        for (uint32_t off = 0x100; off < 0x400; off += 16) {
            const double x = get<double>(blk, at(off) + T_TRANS), y = get<double>(blk, at(off) + T_TRANS + 8),
                         z = get<double>(blk, at(off) + T_TRANS + 16);
            if (std::fabs(x - aloc->x) < 2 && std::fabs(y - aloc->y) < 2 && std::fabs(z - aloc->z) < 200) {
                double q[4], sq = 0;
                bool ok = true;
                for (int k = 0; k < 4; ++k) {
                    q[k] = get<double>(blk, at(off) + k * 8);
                    ok &= std::fabs(q[k]) <= 1.01;
                    sq += q[k] * q[k];
                }
                if (ok && sq > 0.5 && sq < 1.5) {   // похоже на кватернион
                    c2w = off;
                    break;
                }
            }
        }
    if (!bone_arr || !c2w) return std::nullopt;   // неудачу не кэшируем
    if (ClassData* d = cls(c)) d->skel = std::pair{bone_arr, c2w};
    return std::pair{bone_arr, c2w};
}

std::shared_ptr<const SkelLayout> UE::skel_asset_map(uint64_t sk, uint32_t nbones) {
    const uint64_t key = sk ^ (uint64_t(nbones) << 48);
    const uint32_t sig = p_.u32(sk + 0x18);
    if (auto it = skassets_.find(key); it != skassets_.end() && it->second.sig == sig) return it->second.lay;
    std::vector<uint8_t> blk(0x810);
    if (!p_.read(sk, blk.data(), blk.size())) return nullptr;
    std::vector<std::string> names;
    std::vector<int> parents;
    for (uint32_t off = 0x40; off < 0x800; off += 8) {
        const uint64_t data = get<uint64_t>(blk, off);
        const uint32_t num = get<uint32_t>(blk, off + 8);
        if (!vh(data) || num != nbones) continue;
        const std::string n0 = lower(fname(p_.u32(data)));
        if (n0 != "root" && n0 != "pelvis") continue;
        std::vector<uint8_t> raw(size_t(num) * 12);
        if (!p_.read(data, raw.data(), raw.size())) break;
        for (uint32_t k = 0; k < num; ++k) {
            names.push_back(fname(get<uint32_t>(raw, k * 12)));
            parents.push_back(get<int32_t>(raw, k * 12 + 8));
        }
        break;
    }
    if (names.empty()) return nullptr;
    auto lay = std::make_shared<SkelLayout>();
    std::unordered_map<std::string, int> idx, low;
    for (int k = 0; k < int(names.size()); ++k)
        if (!names[k].empty()) {
            idx.emplace(names[k], k);
            low.emplace(lower(names[k]), k);
        }
    bool human = true;
    for (const char* b : SKEL_BONES) human &= idx.contains(b);
    if (human) {
        for (const char* b : SKEL_BONES) lay->bones.push_back(idx[b]);
        for (const auto& l : SKEL_LINKS) lay->links.emplace_back(idx[l[0]], idx[l[1]]);
        lay->head = idx["Head"];
        lay->neck = idx["neck_01"];
        lay->pelvis = idx["pelvis"];
        lay->humanoid = true;
    } else {
        // крыса и пр.: основные кости, связь «кость -> ближайший основной предок»
        std::vector<char> major(names.size(), 0);
        for (size_t k = 1; k < names.size() && lay->bones.size() < 96; ++k) {
            if (names[k].empty()) continue;
            bool detail = false;
            for (const auto& t : split(replace_all(lower(names[k]), " ", "_"), '_'))
                if (SKEL_DETAIL.contains(t)) detail = true;
            if (!detail) {
                major[k] = 1;
                lay->bones.push_back(int(k));
            }
        }
        auto major_parent = [&](int k) {
            int p = parents[k];
            for (int guard = 0; p >= 0 && p < int(names.size()) && !major[p] && guard < 512; ++guard) p = parents[p];
            return (p >= 0 && p < int(names.size()) && major[p]) ? p : -1;
        };
        for (int k : lay->bones)
            if (int p = major_parent(k); p >= 0) lay->links.emplace_back(p, k);
        if (auto it = low.find("head"); it != low.end() && major[it->second]) {
            lay->head = it->second;
            lay->neck = major_parent(it->second);
        }
        for (const char* k : {"pelvis", "hips", "hip"})
            if (auto it = low.find(k); it != low.end()) {
                lay->pelvis = it->second;
                break;
            }
    }
    for (int b : lay->bones) lay->max_bone = std::max(lay->max_bone, b);
    skassets_[key] = {sig, lay};
    return lay;
}

std::shared_ptr<const SkelLayout> UE::skel_layout(uint64_t mesh) {
    if (!vh(mesh)) return nullptr;
    auto offs = skel_offsets(mesh);
    if (!offs) return nullptr;
    const uint32_t nbones = p_.u32(mesh + offs->first + 8);
    const uint64_t c = obj_class(mesh);
    auto sko = prop(c, "SkeletalMeshAsset");
    if (!sko) sko = prop(c, "SkeletalMesh");
    const uint64_t sk = sko ? p_.u64(mesh + *sko) : 0;
    if (!vh(sk) || !nbones) return nullptr;
    auto amap = skel_asset_map(sk, nbones);
    if (!amap || amap->bones.empty()) return nullptr;
    auto lay = std::make_shared<SkelLayout>(*amap);
    lay->bone_arr = offs->first;
    lay->c2w = offs->second;
    lay->nbones = nbones;
    return lay;
}

bool read_bones(const Process& p, uint64_t mesh, const SkelLayout& lay, std::vector<V3>& out) {
    if (lay.bones.empty()) return false;
    double t[12];
    uint8_t hdr[12];
    if (!p.read(mesh + lay.c2w, t, sizeof t) || !p.read(mesh + lay.bone_arr, hdr, 12)) return false;
    uint64_t data;
    uint32_t num;
    memcpy(&data, hdr, 8);
    memcpy(&num, hdr + 8, 4);
    if (!vh(data) || num != lay.nbones || uint32_t(lay.max_bone) >= num) return false;   // другой скелет/LOD
    thread_local std::vector<uint8_t> blob;
    blob.resize(size_t(lay.max_bone + 1) * TRANSFORM_SIZE);
    if (!p.read(data, blob.data(), blob.size())) return false;
    const double* q = t;
    const V3 tr{t[4], t[5], t[6]}, sc{t[8], t[9], t[10]};
    out.assign(size_t(lay.max_bone + 1), V3{});
    for (int b : lay.bones) {
        double v[3];
        memcpy(v, blob.data() + size_t(b) * TRANSFORM_SIZE + T_TRANS, 24);
        out[b] = tr + qrot(q, {v[0] * sc.x, v[1] * sc.y, v[2] * sc.z});
    }
    return true;
}

bool read_camera(const Process& p, uint64_t base, Cam& out) {
    uint8_t b[0x48];
    if (!base || !p.read(base, b, sizeof b)) return false;
    memcpy(&out.loc, b + CAM_POV_LOC, 24);
    memcpy(&out.rot, b + CAM_POV_ROT, 24);
    memcpy(&out.fov, b + CAM_POV_FOV, 4);
    return out.fov > 5 && out.fov < 170 && sane(out.loc);
}

// ======================= функции движка =======================
uint64_t UE::find_uclass(const std::vector<SlotRaw>& table, const std::string& name) {
    for (const auto& s : table) {
        if (!s.obj) continue;
        if (fname(p_.u32(s.obj + 0x18)) != name) continue;
        if (class_name(s.obj).ends_with("Class")) return s.obj;
    }
    return 0;
}

uint64_t UE::find_ufunction(uint64_t c, const std::string& name) {
    // UStruct::Children@0x48 (UField*), UField::Next@0x28; с обходом предков
    for (int g = 0; vh(c) && g < 16; ++g) {
        uint64_t f = p_.u64(c + 0x48);
        for (int s = 0; vh(f) && s < 4000; ++s) {
            if (fname(p_.u32(f + 0x18)) == name) return f;
            f = p_.u64(f + 0x28);
        }
        c = p_.u64(c + 0x40);
    }
    return 0;
}

// Параметры UFunction лежат в её ChildProperties, первый — по смещению 0. props() для функций
// не годится: он отсекает нулевое смещение (у классов там vtable) — и первый параметр терялся.
std::optional<uint32_t> UE::func_param(uint64_t fn, const std::string& name) {
    if (!vh(fn)) return std::nullopt;
    uint64_t node = p_.u64(fn + 0x50);
    for (int k = 0; vh(node) && k < 64; ++k, node = p_.u64(node + 0x18))
        if (fname(p_.u32(node + 0x20)) == name) return p_.u32(node + 0x44);
    return std::nullopt;
}

std::vector<std::pair<int, uint64_t>> UE::find_process_event(uint64_t sample) {
    // UObject::ProcessEvent по vtable: проверяет FunctionFlags(+0xB0) & FUNC_Native(0x400)
    // и & FUNC_HasOutParms(0x400000)
    std::vector<std::pair<int, uint64_t>> hits;
    const uint64_t vt = p_.u64(sample);
    std::vector<uint64_t> fns(0x100);
    if (!vh(vt) || !p_.read(vt, fns.data(), fns.size() * 8)) return hits;
    std::vector<uint8_t> code(0x600);
    for (int i = 0; i < 0x100; ++i) {
        const uint64_t fn = fns[i];
        if (fn < p_.base() || fn >= p_.base() + p_.size()) continue;
        if (!p_.read(fn, code.data(), code.size())) continue;
        if (has_test_b0(code, 0x400) && has_test_b0(code, 0x400000)) hits.emplace_back(i, fn);
    }
    return hits;
}

uint64_t UE::camera_base(uint64_t pc) {
    if (!vh(pc)) return 0;
    auto co = prop(obj_class(pc), "PlayerCameraManager");
    if (!co) return 0;
    const uint64_t cam = p_.u64(pc + *co);
    if (!vh(cam)) return 0;
    auto cc = prop(obj_class(cam), "CameraCachePrivate");
    return cc ? cam + *cc : 0;
}

}  // namespace ue
