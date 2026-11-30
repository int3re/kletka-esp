#include "scanner.h"

#include "trainer.h"

#include "outline.h"
#include "reads.h"
#include "ue.h"

#include <set>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace {

using ue::Kind;

constexpr double PICKUP_RADIUS = 350.0;        // исчез ближе 3.5 м от меня = я подобрал
constexpr double PREVIEW_CLUSTER_R = 200.0;    // бездействующие боты ближе 2 м друг к другу = «витрина»
constexpr double ELEVATOR_PREVIEW_R = 900.0;   // бездействующий бот ближе 9 м к лифту = «витрина»
constexpr double REFRESH_S = 6.0;              // перечитать «медленные» данные объекта
constexpr double DUMP_RANGE = 5000.0;          // F9: объекты до 50 м по направлению взгляда
constexpr int DUMP_MAX = 30;
constexpr size_t ROLL_PER_TICK = 1024;         // проверка классов «спокойных» слотов по кругу (страховка)
const char* const ITEM_IGNORE[] = {"WeaponImpacts", "WeaponFire", "WeaponDecals", "Fragment",
                                   "DataAsset",     "Descriptor", "Handler",      "Component"};

struct Slot {
    uint64_t obj = 0, extra = 0, cls = 0;
    uint32_t flags = 0;
    Kind kind = Kind::None;
};

struct ObjRec {
    double t_static = -1e9;
    std::string cname;
    uint64_t slot = 0, rc = 0;
    uint32_t rel = 0;
    BoolRecipe hidden;
    bool ignored = false;
    // предмет
    bool info_ok = false;
    std::string def_name;
    int category = 0, cost = 0;
    bool upgrade = false;
    uint64_t mesh = 0;
    std::string ilabel, icat;    // подпись и категория предмета (считаются один раз)
    // контейнер
    std::vector<uint64_t> meshes;
    std::vector<DoneFlag> flags;
    // Облутанность по памяти: «Opened» у шкафов и сейфов — это дверца СЕЙЧАС (закрыли — снова нет), а лут
    // выпадает при первом открытии. Поэтому помним за жизнь объекта: дверцу видели открытой или замок,
    // который видели запертым, стал открыт (вскрыли) — значит, облутан. Замок доезжает до всех игроков.
    BoolRecipe opened, locked;
    bool seen_locked = false, looted = false;
    std::string group;           // c_* / t_* (контейнер / ловушка)
    cls::ContStyle style;
    bool lever = false;
    // ловушка / имя игрока
    std::string label;
    std::vector<std::pair<uint64_t, uint64_t>> comps;
    BoolRecipe detonating, activated, cooldown;
    std::vector<std::pair<BoolRecipe, BoolRecipe>> vis;   // (bVisible, bHiddenInGame) мешей
    // набор здоровья
    uint64_t owner = 0, h = 0, m = 0;
    int role = -1;   // 0 прочее (ящик, дверь), 1 игрок (PlayerState), 2 враг
    uint32_t pawn_off = 0;
};

struct PawnRec {
    double t_static = -1e9, t_lay = -1e9;
    uint64_t slot = 0, rc = 0;
    uint32_t rel = 0;
    uint64_t mesh = 0;
    std::shared_ptr<const SkelLayout> lay;
    float cap_h = 0, cap_r = 0;
    std::string cname, label;
    bool animal = false;
    uint64_t h = 0, m = 0;   // авторитетный набор: HealthComponent.HealthSet
    BoolRecipe hidden;
    std::optional<uint32_t> team_off, ctrl_off;   // MyTeamID, Controller
};

// ---- журнал забегов: что подобрано на каждом этаже (esp_runlog.txt) ----
class RunLog {
public:
    explicit RunLog(bool en) : enabled(en) { w("\n=== Сеанс " + local_time("%Y-%m-%d %H:%M") + " ==="); }
    bool enabled;
    int num = -1;
    void new_floor(uint64_t key, int number) {
        if (has_floor && key == floor) return;
        if (has_floor) total();
        ++count;
        floor = key;
        has_floor = true;
        num = number;
        t0 = now_s();
        n = v = 0;
        const std::string title = number >= 0 ? std::format("Этаж {}", number) : std::format("Этаж (№{} за сеанс)", count);
        w(std::format("--- {} ({}) ---", title, local_time("%H:%M")));
    }
    void pickup(const std::string& label, int cost) {
        ++n;
        v += cost;
        w(std::format("  {}  {}", local_time("%H:%M:%S"), label) + (cost ? std::format("  {}₽", cost) : ""));
    }
    void close() {
        if (has_floor) total();
    }

private:
    void w(const std::string& line) {
        if (enabled) append_utf8_file(exe_dir() + L"\\esp_runlog.txt", line);
    }
    void total() {
        const int s = int(now_s() - t0);
        w(std::format("    итог: {} шт · {}₽ · {} мин {:02} с", n, v, s / 60, s % 60));
    }
    uint64_t floor = 0;
    bool has_floor = false;
    int count = 0, n = 0, v = 0;
    double t0 = 0;
};

struct PlayerRaw {
    std::string name;
    uint64_t ps = 0, pawn = 0;
    uint32_t pawn_off = 0;
    uint64_t h = 0, m = 0;
};
struct EnemyRaw {
    uint64_t pawn = 0;
    V3 loc;
};
struct ItemRaw {
    uint64_t obj = 0;
    ObjRec* r = nullptr;
    V3 loc;
    bool hidden = false;
    std::string label, cat, rarity;
};
struct ContRaw {
    uint64_t obj = 0;
    ObjRec* r = nullptr;
    V3 loc;
    uint64_t h = 0, m = 0;
    bool done = false;
};
struct TrapRaw {
    uint64_t obj = 0;
    ObjRec* r = nullptr;
    V3 loc;
};

struct ScanState {
    // подбор без прицела: SendGameplayEventToActor и раскладка его параметров (ищется один раз)
    bool ev_tried = false;
    uint64_t ev_cdo = 0, ev_cls = 0, ev_fn = 0, ev_tag = 0;
    uint32_t ev_size = 0, ev_actor = 0, ev_tagoff = 0, ev_payload = 0, pl_tag = 0, pl_inst = 0, pl_target = 0;
    Process proc;
    std::unique_ptr<ue::UE> u;
    std::vector<ue::UE::SlotRaw> table;
    std::vector<Slot> slots;
    std::vector<uint32_t> pending;
    size_t roll = 0;
    std::unordered_map<uint64_t, ObjRec> recs;
    std::unordered_map<uint64_t, PawnRec> pawns;
    uint64_t pc = 0;
    std::unordered_map<std::string, std::string> rarity;
    std::unordered_set<std::string> rarity_miss;
    double rarity_t = -1e9;
    size_t rarity_assets = 0;
    std::unordered_map<uint64_t, std::tuple<V3, std::string, int>> last_loc;
    std::unique_ptr<Outliner> hl;
    bool hl_tried = false, prev_haz = false;
    std::string hl_status = "—";
    std::unordered_set<uint64_t> drawn_enemies;
    std::unordered_map<uint64_t, std::optional<uint32_t>> floor_prop;
    Trainer trainer;                // бессмертие и прочность (только своё)
    HWND game_hwnd = nullptr;       // окно игры (ищется перебором окон только когда пропало)
    uint64_t warm_pawn = 0;         // для какой пешки уже нашли смещения костей
};

// ---------------- задания этажа ----------------
// «DAQ_DestroyCrates» -> «разбить ящики»; незнакомые — словами из имени
std::string quest_title(const std::string& asset) {
    static const std::pair<const char*, const char*> RU[] = {
        {"NoLights", "без света"}, {"DestroyCrates", "разбить ящики"}, {"NoVehicles", "без машины"},
    };
    std::string n = asset;
    for (const char* pre : {"DAQ_", "DA_Quest_", "DA_"})
        if (n.starts_with(pre)) n = n.substr(strlen(pre));
    for (const auto& [k, v] : RU)
        if (n == k) return v;
    std::string out;   // CamelCase -> «Camel case»
    for (size_t i = 0; i < n.size(); ++i) {
        const char c = n[i];
        if (c == '_') {
            out += ' ';
            continue;
        }
        if (i && isupper(uint8_t(c)) && islower(uint8_t(n[i - 1]))) out += ' ';
        out += out.empty() ? c : char(tolower(uint8_t(c)));
    }
    return out;
}

void read_quests(ue::UE& u, uint64_t mgr, std::vector<QuestRec>& out) {
    Process& P = u.proc();
    auto aq = u.prop(u.obj_class(mgr), "ActiveQuests");
    if (!aq) return;
    const uint64_t data = P.u64(mgr + *aq);
    const int n = int32_t(P.u32(mgr + *aq + 8));
    if (!vh(data) || n <= 0 || n > 32) return;
    for (int i = 0; i < n && out.size() < 8; ++i) {
        const uint64_t q = P.u64(data + uint64_t(i) * 8);
        if (!vh(q)) continue;
        const uint64_t qc = u.obj_class(q);
        auto qd = u.prop(qc, "QuestData"), ob = u.prop(qc, "Objectives");
        QuestRec r;
        if (qd) {
            const uint64_t a = P.u64(q + *qd);
            if (vh(a)) r.title = quest_title(u.obj_name(a));
        }
        if (r.title.empty()) r.title = "задание";
        // RoQuestObjective (0x58): State +0x28, bHasProgress +0x29, Current +0x2C, Target +0x30, bHidden +0x35
        if (ob) {
            const uint64_t od = P.u64(q + *ob);
            const int on = int32_t(P.u32(q + *ob + 8));
            for (int k = 0; vh(od) && k < on && k < 8; ++k) {
                const uint64_t e = od + uint64_t(k) * 0x58;
                if (P.u8(e + 0x35) || !P.u8(e + 0x29)) continue;   // скрытая или без счётчика
                const float cur = P.f32(e + 0x2C), tgt = P.f32(e + 0x30);
                if (!std::isfinite(cur) || !std::isfinite(tgt) || tgt <= 0 || tgt > 100000 || cur < 0) continue;
                r.cur = cur, r.target = tgt;
                break;
            }
        }
        out.push_back(r);
    }
}

// ---------------- классификация слотов ----------------
Kind kind_of(ue::UE& u, uint64_t c) {
    ue::ClassData* d = u.cls(c);
    if (!d) return Kind::None;
    const std::string cn = d->name;
    const std::vector<std::string> chain = d->chain;
    auto in_chain = [&](std::string_view n) { return std::find(chain.begin(), chain.end(), n) != chain.end(); };
    auto sub_chain = [&](std::string_view n) {
        return std::any_of(chain.begin(), chain.end(), [&](const std::string& x) { return has(x, n); });
    };
    const bool actor = in_chain("Actor");
    if (actor && has(cn, "PlayerController")) return Kind::PC;
    // Клеть: раньше была колёсным транспортом (B_Vehicle_Base_Elevator_C), теперь
    // B_Elevator_Big_C > B_Elevator_C > LeCage. Старое имя оставлено на случай отката игры.
    if (actor && (in_chain("LeCage") || sub_chain("Vehicle_Base_Elevator"))) return Kind::Elevator;
    if (actor && in_chain("RoHeroEquipmentActor")) return Kind::Equip;        // оружие В РУКАХ
    if (actor && has(cn, "FloorNumber")) return Kind::FloorNum;               // табличка «ЭТАЖ N»
    if (in_chain("GA_Attack_Base_C")) return Kind::Attack;   // удар руками/оружием: своя перезарядка
    // способности снаряжения: стрельба стволов и огнемёта (у него GA_TickedAbility_Base, а не RangedWeapon);
    // патронную стоимость тренер ищет сам, у остальных её просто нет
    if (in_chain("LyraGameplayAbility_Jump")) return Kind::Jump;              // прыжок (двойной — по его флагу)
    if (in_chain("LyraAbilitySwitchCameraMode")) return Kind::CamSwitch;      // 1-е / 3-е лицо (FirstPersonLyra)
    if (in_chain("LyraCameraMode")) return Kind::CamMode;                     // режимы камеры героя (поле зрения)
    if (in_chain("LyraGameplayAbility_FromEquipment")) return Kind::Fire;
    if (cn == "RecoilInputModifier") return Kind::Recoil;        // отдача в настройках ввода (свой клиент)
    if (cn == "LeCageAttributeSet" || cn == "RoVehicleAttributeSet") return Kind::WorldSet;   // клеть и машина
    if (cn.starts_with("GA_Interact")) return Kind::Interact;    // своя способность взаимодействия
    if (has(cn, "CombatSet")) return Kind::Combat;                // урон бойца: его берёт расчёт урона
    if (cn == "RoHeroAttributeSet") return Kind::HeroSet;        // фонарик, груз (свой — по владельцу)
    if (cn == "RoCreatureAttributeSet") return Kind::CreatureSet;   // скорость бега, своё время (свой — по владельцу)
    if (in_chain("RoQuestManager")) return Kind::Quest;          // задания этажа
    if (has(cn, "AttributeSet") || has(cn, "HealthSet")) {
        const auto& pm = u.props(c);
        return pm.contains("Health") && pm.contains("MaxHealth") ? Kind::Hp : Kind::None;
    }
    // машина — не ловушка по классу, но для нас это такая же опасность
    if (actor && cls::is_vehicle_class(cn, chain)) return Kind::Trap;
    if (cls::is_trap_class(cn, chain)) return Kind::Trap;
    // настоящий предмет в мире (а не точка спавна): исчезает, когда подобрали
    if (actor && sub_chain("WorldCollectable")) return Kind::Item;
    // по имени ИЛИ по наследованию (B_CL_Prison_C, полки, трупы с лутом)
    if (actor && cls::is_container(cn, chain)) return Kind::Container;
    if (cn == "LeResourceDataAsset") return Kind::Rarity;
    return Kind::None;
}

void drop(ScanState& S, uint64_t obj) {
    if (!obj) return;
    S.recs.erase(obj);
    S.pawns.erase(obj);
}

void classify(ScanState& S, uint32_t i, std::unordered_set<uint64_t>& validated) {
    Slot& s = S.slots[i];
    s.kind = Kind::None;
    s.cls = S.u->obj_class(s.obj);
    if (!s.cls) return;
    // новый этаж: по старому адресу мог оказаться другой класс — проверяем подпись
    const bool val = validated.insert(s.cls).second;
    ue::ClassData* d = S.u->cls(s.cls, val);
    if (!d) return;
    if (d->kind == Kind::Pending) {
        const Kind k = kind_of(*S.u, s.cls);
        d = S.u->cls(s.cls);
        // класс ещё догружается — ответ «ничего» мог быть ложным: не запоминаем
        if (k != Kind::None || d->complete) {
            d->kind = k;
        } else {
            s.kind = Kind::Pending;
            S.pending.push_back(i);
            return;
        }
    }
    s.kind = d->kind;
    if (s.kind != Kind::None) {
        const std::string& sn = S.u->fname(S.proc.u32(s.obj + 0x18));
        if (sn.empty() || sn.starts_with("Default__")) s.kind = Kind::None;   // CDO
    }
}

bool alive_obj(ScanState& S, uint64_t obj) {
    if (!vh(obj)) return false;
    const uint32_t idx = S.proc.u32(obj + 0xC);
    return idx < S.slots.size() && S.slots[idx].obj == obj && !(S.slots[idx].flags & ue::DEAD_FLAGS);
}

// ---------------- «уже не нужен» ----------------
// монумент: Used или PlayerInstigator; шкаф/холодильник/полка: Opened или OpenedBy;
// ящик/груша/туша: Destroyed; дверь интересна, только пока ЗАПЕРТА (LeLockable.bLocked)
std::vector<DoneFlag> done_recipes(ScanState& S, uint64_t obj, const std::string& name) {
    ue::UE& u = *S.u;
    const uint64_t c = u.obj_class(obj);
    ue::ClassData* d = u.cls(c);
    std::vector<DoneFlag> out;
    // дверью считаем и по наследованию, и по виду (пролом в стене, Hermodoor и пр.): иначе такие
    // «двери» уходили в общую ветку и висели как «запертая дверь», хотя открыть их нельзя вовсе
    if ((d && d->chain_has("RoDoorBase")) || cls::container_group(name) == "c_door") {
        auto lo = u.prop(c, "LeLockable");
        const uint64_t lk = lo ? S.proc.u64(obj + *lo) : 0;
        const BoolRecipe r = vh(lk) ? u.bool_recipe(lk, "bLocked") : BoolRecipe{};
        if (!r) return {DoneFlag{}};   // замка нет — не показываем
        out.push_back({DoneFlag::BitClear, r.addr, r.mask});
        if (BoolRecipe op = u.bool_recipe(obj, "bOpened")) out.push_back({DoneFlag::BitSet, op.addr, op.mask});
        return out;
    }
    const bool monument = has(lower(name), "monument");
    const std::vector<const char*> bools = monument ? std::vector<const char*>{"Used"}
                                                    : std::vector<const char*>{"Opened", "Destroyed"};
    const char* ptr_name = monument ? "PlayerInstigator" : "OpenedBy";
    for (const char* b : bools)
        if (BoolRecipe r = u.bool_recipe(obj, b)) out.push_back({DoneFlag::BitSet, r.addr, r.mask});
    if (auto off = u.prop(c, ptr_name)) out.push_back({DoneFlag::PtrSet, obj + *off, 0});
    return out;
}

std::optional<int> floor_number(ScanState& S, uint64_t actor) {
    if (!actor) return std::nullopt;
    const uint64_t c = S.u->obj_class(actor);
    auto it = S.floor_prop.find(c);
    if (it == S.floor_prop.end()) {
        // props() — неупорядоченная карта: при нескольких подходящих свойствах выбор был случаен.
        // Сначала ищем «floor», и только потом просто «number».
        std::optional<uint32_t> off;
        for (const char* key : {"floor", "number"}) {
            for (const auto& [nm, pr] : S.u->props(c))
                if (S.u->fname(pr.type) == "IntProperty" && has(lower(nm), key)) {
                    off = pr.off;
                    break;
                }
            if (off) break;
        }
        it = S.floor_prop.emplace(c, off).first;
    }
    if (!it->second) return std::nullopt;
    const uint32_t v = S.proc.u32(actor + *it->second);
    return v < 10000 ? std::optional<int>(int(v)) : std::nullopt;
}

PawnRec& pawn_rec(ScanState& S, uint64_t pawn, double now) {
    PawnRec& pr = S.pawns[pawn];
    ue::UE& u = *S.u;
    if (now - pr.t_static > REFRESH_S) {
        pr.t_static = now;
        auto [rc, rel] = u.root_recipe(pawn);
        pr.rc = rc;
        pr.rel = rel;
        pr.slot = u.slot_addr(pawn);
        pr.hidden = u.bool_recipe(pawn, "bHidden");
        const uint64_t c = u.obj_class(pawn);
        if (ue::ClassData* d = u.cls(c)) {
            pr.cname = d->name;
            pr.animal = d->chain_has("B_Animal_Base_C");
        }
        pr.label = cls::enemy_label(pr.cname);
        // истинный размер: корневой компонент персонажа — капсула. Без этого рамка у мелких
        // существ (слизь, крыса) строилась бы по росту человека.
        pr.cap_h = pr.cap_r = 0;
        if (vh(rc)) {
            const uint64_t rcc = u.obj_class(rc);
            auto ho = u.prop(rcc, "CapsuleHalfHeight");
            auto ro = u.prop(rcc, "CapsuleRadius");
            if (ho && ro) {
                const float h = S.proc.f32(rc + *ho), r = S.proc.f32(rc + *ro);
                if (std::isfinite(h) && std::isfinite(r) && h > 1 && h < 2000 && r > 1 && r < 2000)
                    pr.cap_h = h, pr.cap_r = r;
            }
        }
        pr.team_off = u.prop(c, "MyTeamID");
        pr.ctrl_off = u.prop(c, "Controller");
    }
    if ((!pr.mesh || !pr.lay) && now - pr.t_lay > 2.0) {
        pr.t_lay = now;
        pr.mesh = u.pawn_mesh(pawn);
        pr.lay = pr.mesh ? u.skel_layout(pr.mesh) : nullptr;
    }
    return pr;
}

CharRec char_rec(ScanState& S, uint64_t pawn, double now) {
    PawnRec& pr = pawn_rec(S, pawn, now);
    CharRec c;
    c.obj = pawn;
    c.slot = pr.slot;
    c.rc = pr.rc;
    c.rel = pr.rel;
    c.loc = S.u->read_loc(pr.rc, pr.rel).value_or(V3{});
    c.mesh = pr.mesh;
    c.lay = pr.lay;
    c.animal = pr.animal;
    c.cap_h = pr.cap_h;
    c.cap_r = pr.cap_r;
    return c;
}

std::string mesh_info(ScanState& S, uint64_t m) {
    ue::UE& u = *S.u;
    const uint64_t c = u.obj_class(m);
    uint64_t a = 0;
    for (const char* k : {"StaticMesh", "SkeletalMeshAsset", "SkinnedAsset"})
        if (auto o = u.prop(c, k)) {
            a = S.proc.u64(m + *o);
            break;
        }
    std::string name = vh(a) ? u.obj_name(a) : u.class_name(m);
    if (u.bool_prop(m, "bRenderCustomDepth").value_or(false)) {
        auto so = u.prop(c, "CustomDepthStencilValue");
        name += std::format("[обводка {}]", so ? int(S.proc.u32(m + *so)) : -1);
    }
    return name;
}

}  // namespace

// ======================= окно игры =======================
bool game_client_rect(DWORD pid, int& x, int& y, int& w, int& h) {
    struct Ctx {
        DWORD pid;
        RECT r;
        POINT pt;
        bool found;
    } ctx{pid, {}, {}, false};
    EnumWindows(
        [](HWND hw, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            DWORD p = 0;
            GetWindowThreadProcessId(hw, &p);
            if (p != c->pid || !IsWindowVisible(hw)) return TRUE;
            RECT r;
            GetClientRect(hw, &r);
            if (r.right <= 200 || r.bottom <= 200) return TRUE;
            POINT pt{0, 0};
            ClientToScreen(hw, &pt);
            c->r = r;
            c->pt = pt;
            c->found = true;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    if (!ctx.found) return false;
    x = ctx.pt.x;
    y = ctx.pt.y;
    w = ctx.r.right;
    h = ctx.r.bottom;
    return true;
}

bool game_rect_cached(HWND& hw, DWORD pid, int& x, int& y, int& w, int& h) {
    DWORD p = 0;
    if (hw && IsWindow(hw) && IsWindowVisible(hw) && GetWindowThreadProcessId(hw, &p) && p == pid) {
        RECT r;
        if (GetClientRect(hw, &r) && r.right > 200 && r.bottom > 200) {
            POINT pt{0, 0};
            ClientToScreen(hw, &pt);
            x = pt.x, y = pt.y, w = r.right, h = r.bottom;
            return true;
        }
    }
    hw = nullptr;
    struct Ctx {
        DWORD pid;
        HWND hw;
    } ctx{pid, nullptr};
    EnumWindows(
        [](HWND cand, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            DWORD q = 0;
            GetWindowThreadProcessId(cand, &q);
            RECT r;
            if (q != c->pid || !IsWindowVisible(cand) || !GetClientRect(cand, &r) || r.right <= 200 || r.bottom <= 200)
                return TRUE;
            c->hw = cand;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    if (!ctx.hw) return false;
    hw = ctx.hw;
    return game_rect_cached(hw, pid, x, y, w, h);
}

// ======================= Scanner =======================
Scanner::Scanner(SharedSettings& cfg, Options opt) : shared_(cfg), opt_(opt) {
    snap_ = std::make_shared<Snapshot>();
}

Scanner::~Scanner() { stop(); }

void Scanner::start() {
    stop_ = false;
    th_ = std::thread([this] { run(); });
}

void Scanner::stop() {
    {
        std::lock_guard lk(m_);
        stop_ = true;
    }
    cv_.notify_all();
    if (th_.joinable()) th_.join();
}

std::shared_ptr<const Snapshot> Scanner::snapshot() const {
    std::lock_guard lk(m_);
    return snap_;
}

Scanner::TickInfo Scanner::last_tick() const {
    std::lock_guard lk(m_);
    return tick_;
}

void Scanner::publish(std::shared_ptr<Snapshot> s) {
    std::lock_guard lk(m_);
    snap_ = std::move(s);
}

void Scanner::run() {
    Settings cfg;
    uint64_t cfg_seen = ~0ull;
    shared_.fetch(cfg, cfg_seen);
    RunLog runlog(cfg.b("runlog"));
    SessionStats stats;
    std::string toast;
    double toast_t = 0;
    int dump_seen = dump_req_.load();
    std::unique_ptr<ScanState> st;

    auto state = [&](const std::string& msg) {
        auto s = std::make_shared<Snapshot>();
        s->state = msg;
        publish(s);
    };
    auto wait = [&](double sec) {
        std::unique_lock lk(m_);
        cv_.wait_for(lk, std::chrono::duration<double>(sec), [&] { return stop_.load(); });
    };

    while (!stop_) {
        shared_.fetch(cfg, cfg_seen);
        if (!st) {
            auto ns = std::make_unique<ScanState>();
            const bool attached =
                opt_.internal ? ns->proc.attach_internal()
                              : ns->proc.attach(L"KLETKA-Win64-Shipping.exe", true);   // true — тренеру нужна запись
            if (!attached) {
                state("ожидание игры");
                wait(1.5);
                continue;
            }
            state("читаю таблицы движка…");
            ns->u = std::make_unique<ue::UE>(ns->proc);
            try {
                const double tr = now_s();
                ns->u->resolve();
                std::lock_guard lk(m_);
                tick_.resolve_ms = (now_s() - tr) * 1000;
                tick_.resolve_fast = ns->u->gnames_fast();
            } catch (const std::exception& e) {
                state(std::string("ожидание игры (") + e.what() + ")");
                wait(1.5);
                continue;
            }
            st = std::move(ns);
        }
        if (!st->proc.alive()) {
            st.reset();
            state("игра закрылась — ожидание");
            continue;
        }
        const double t0 = now_s();
        try {
            ScanState& S = *st;
            ue::UE& u = *S.u;
            const Process& P = S.proc;
            const double now = t0;

            // ===== фаза 1: таблица объектов пачками; классифицируем только изменения =====
            if (!u.read_table(S.table)) throw std::runtime_error("таблица объектов не читается");
            const size_t n = S.table.size();
            if (S.slots.size() > n) {
                for (size_t i = n; i < S.slots.size(); ++i) drop(S, S.slots[i].obj);
                S.slots.resize(n);
            } else {
                S.slots.resize(n);
            }
            std::unordered_set<uint64_t> validated;
            std::vector<uint32_t> pend;
            pend.swap(S.pending);
            size_t changed = 0;
            for (uint32_t i = 0; i < n; ++i) {
                const auto& t = S.table[i];
                Slot& s = S.slots[i];
                s.flags = t.flags;
                if (t.obj == s.obj && t.extra == s.extra) continue;
                drop(S, s.obj);
                s.obj = t.obj;
                s.extra = t.extra;
                s.cls = 0;
                s.kind = Kind::None;
                if (t.obj) {
                    classify(S, i, validated);
                    ++changed;
                }
            }
            for (uint32_t i : pend)
                if (i < n && S.slots[i].kind == Kind::Pending) classify(S, i, validated);
            // страховка: по кругу сверяем класс «спокойных» слотов (тот же адрес, другой объект)
            for (size_t k = 0; k < ROLL_PER_TICK && n; ++k) {
                S.roll = (S.roll + 1) % n;
                Slot& s = S.slots[S.roll];
                if (s.obj && s.kind != Kind::Pending && u.obj_class(s.obj) != s.cls) {
                    drop(S, s.obj);
                    classify(S, uint32_t(S.roll), validated);
                }
            }

            const double t_p1 = now_s();
            // ===== фаза 2: объекты нужных видов =====
            std::vector<PlayerRaw> players;
            std::vector<EnemyRaw> enemies;
            std::unordered_set<uint64_t> enemy_seen;
            std::unordered_map<uint64_t, std::pair<uint64_t, uint64_t>> hp_owner;
            std::vector<ItemRaw> items;
            std::vector<ContRaw> conts;
            std::vector<TrapRaw> traps;
            std::vector<uint64_t> elevators, equipment, pcs, rarity_assets, recoil_mods, hero_sets, attack_abils, combat_sets, world_sets, interacts, fire_abils, creature_sets, jumps, cam_switches, cam_modes;
            uint64_t quest_mgr = 0;
            uint64_t floor_actor = 0;

            auto obj_rec = [&](uint64_t o) -> ObjRec& { return S.recs[o]; };
            for (uint32_t i = 0; i < n; ++i) {
                const Slot& s = S.slots[i];
                if (s.kind == Kind::None || s.kind == Kind::Pending || !s.obj) continue;
                if (s.flags & ue::DEAD_FLAGS) continue;   // разбитый ящик / взорванная мина
                const uint64_t o = s.obj;
                switch (s.kind) {
                case Kind::PC: pcs.push_back(o); break;
                case Kind::Elevator: elevators.push_back(o); break;
                case Kind::Equip: equipment.push_back(o); break;
                case Kind::FloorNum: floor_actor = o; break;
                case Kind::Rarity: rarity_assets.push_back(o); break;
                // объекты-умолчания (RF_ClassDefaultObject) — не настоящие экземпляры
                case Kind::Recoil:
                    if (!(P.u32(o + 8) & 0x10)) recoil_mods.push_back(o);
                    break;
                case Kind::HeroSet:
                    if (!(P.u32(o + 8) & 0x10)) hero_sets.push_back(o);
                    break;
                case Kind::Attack:
                    if (!(P.u32(o + 8) & 0x10)) attack_abils.push_back(o);
                    break;
                case Kind::Fire:
                    if (!(P.u32(o + 8) & 0x10)) fire_abils.push_back(o);
                    break;
                case Kind::CreatureSet:
                    if (!(P.u32(o + 8) & 0x10)) creature_sets.push_back(o);
                    break;
                case Kind::Jump:
                    if (!(P.u32(o + 8) & 0x10)) jumps.push_back(o);
                    break;
                case Kind::CamSwitch:
                    if (!(P.u32(o + 8) & 0x10)) cam_switches.push_back(o);
                    break;
                case Kind::CamMode:
                    if (!(P.u32(o + 8) & 0x30)) cam_modes.push_back(o);
                    break;
                case Kind::Combat:
                    if (!(P.u32(o + 8) & 0x10)) combat_sets.push_back(o);
                    break;
                case Kind::WorldSet: {   // только живые: не шаблон класса (0x10) и не его подобъект (0x20)
                    const uint64_t ow = P.u64(o + 0x20);
                    if (!(P.u32(o + 8) & 0x30) && vh(ow) && !(P.u32(ow + 8) & 0x30)) world_sets.push_back(o);
                    break;
                }
                case Kind::Interact:
                    if (!(P.u32(o + 8) & 0x10)) interacts.push_back(o);
                    break;
                case Kind::Quest:
                    if (!(P.u32(o + 8) & 0x10)) quest_mgr = o;
                    break;
                case Kind::Hp: {
                    ObjRec& r = obj_rec(o);
                    if (now - r.t_static > REFRESH_S) {
                        r.t_static = now;
                        const auto& pm = u.props(s.cls);
                        r.owner = P.u64(o + 0x20);
                        r.h = o + pm.at("Health").off + 0xC;   // FGameplayAttributeData.CurrentValue
                        r.m = o + pm.at("MaxHealth").off + 0xC;
                        r.role = 0;
                        if (vh(r.owner)) {
                            const std::string oc = u.class_name(r.owner);
                            if (has(oc, "PlayerState")) {
                                r.role = 1;
                                r.pawn_off = u.prop(u.obj_class(r.owner), "PawnPrivate").value_or(0);
                                r.label = u.player_name(r.owner);
                            } else if (u.is_enemy_class(u.obj_class(r.owner))) {
                                r.role = 2;
                            }
                        }
                    }
                    if (!vh(r.owner)) break;
                    if (r.role == 1) {
                        if (r.label.empty()) r.label = u.player_name(r.owner);   // имя ещё не задано
                        if (r.label.empty()) break;
                        players.push_back({r.label, r.owner, r.pawn_off ? P.u64(r.owner + r.pawn_off) : 0, r.pawn_off, r.h, r.m});
                    } else if (r.role == 2) {
                        // у бота наборов здоровья несколько — берём пешку один раз
                        const uint64_t pawn = r.owner;
                        if (!enemy_seen.insert(pawn).second) break;
                        if (!alive_obj(S, pawn)) break;
                        PawnRec& pr = pawn_rec(S, pawn, now);
                        if (read_flag(P, pr.hidden)) break;   // скрытые/«спящие» боты — не враги
                        auto loc = u.read_loc(pr.rc, pr.rel);
                        if (!loc) break;
                        if (!pr.h) {
                            // авторитетный набор — тот, что держит компонент здоровья игры
                            const uint64_t main = u.health_component_set(pawn);
                            pr.h = r.h;
                            pr.m = r.m;
                            if (main && main != o) {
                                const auto& mp = u.props(u.obj_class(main));
                                if (mp.contains("Health") && mp.contains("MaxHealth")) {
                                    pr.h = main + mp.at("Health").off + 0xC;
                                    pr.m = main + mp.at("MaxHealth").off + 0xC;
                                }
                            }
                        }
                        enemies.push_back({pawn, *loc});
                    } else if (!hp_owner.contains(r.owner)) {
                        hp_owner[r.owner] = {r.h, r.m};   // ящики, двери…
                    }
                    break;
                }
                case Kind::Trap: {
                    ObjRec& r = obj_rec(o);
                    if (now - r.t_static > REFRESH_S || r.comps.empty() && now - r.t_static > 2.0) {
                        r.t_static = now;
                        r.cname = u.class_name(o);
                        ue::ClassData* cd = u.cls(u.obj_class(o));
                        if (cd && cls::is_vehicle_class(r.cname, cd->chain)) {
                            r.label = "машина";
                            r.group = "t_vehicle";
                        } else {
                            r.label = cls::trap_label(r.cname);
                            r.group = cls::trap_group(r.label);
                        }
                        std::tie(r.rc, r.rel) = u.root_recipe(o);
                        r.slot = u.slot_addr(o);
                        r.hidden = u.bool_recipe(o, "bHidden");
                        r.detonating = u.bool_recipe(o, "_performingDetonation");
                        r.activated = u.bool_recipe(o, "bActivated");   // уже сработала
                        r.cooldown = u.bool_recipe(o, "OnCooldown");    // капкан захлопнут
                        r.comps.clear();
                        r.vis.clear();
                        for (uint64_t m : u.actor_mesh_components(o)) {
                            r.comps.emplace_back(m, u.obj_class(m));
                            r.vis.emplace_back(u.bool_recipe(m, "bVisible"), u.bool_recipe(m, "bHiddenInGame"));
                        }
                    }
                    // игра расставляет ВАРИАНТЫ (мина ИЛИ огонь ИЛИ ничего): невыбранные
                    // скрыты — это неактивная заготовка, а не «невидимая мина»
                    if (read_flag(P, r.hidden)) break;
                    auto loc = u.read_loc(r.rc, r.rel);
                    if (!loc) {
                        r.t_static = -1e9;   // корня ещё нет — перечитать
                        break;
                    }
                    traps.push_back({o, &r, *loc});
                    break;
                }
                case Kind::Item: {
                    ObjRec& r = obj_rec(o);
                    if (r.cname.empty()) {
                        r.cname = u.class_name(o);
                        for (const char* ig : ITEM_IGNORE)
                            if (has(r.cname, ig)) r.ignored = true;
                    }
                    if (r.ignored) break;
                    if (now - r.t_static > REFRESH_S || (!r.info_ok || !r.mesh) && now - r.t_static > 2.0) {
                        r.t_static = now;
                        std::tie(r.rc, r.rel) = u.root_recipe(o);
                        r.slot = u.slot_addr(o);
                        r.hidden = u.bool_recipe(o, "bHidden");
                        uint64_t mesh = 0;
                        if (auto info = u.world_item_info(o, &mesh)) {
                            r.info_ok = true;
                            r.def_name = info->def_name;
                            r.category = info->category;
                            r.cost = info->cost;
                            r.upgrade = info->upgrade;
                        }
                        r.mesh = mesh;
                        r.ilabel = cls::pretty_item_name(r.def_name.empty() ? r.cname : r.def_name);
                        r.icat = cls::category_name(r.category);
                    }
                    auto loc = u.read_loc(r.rc, r.rel);
                    if (!loc) {
                        r.t_static = -1e9;
                        break;
                    }
                    ItemRaw it{o, &r, *loc, read_flag(P, r.hidden)};
                    it.label = r.ilabel;
                    it.cat = r.icat;
                    items.push_back(std::move(it));
                    break;
                }
                case Kind::Container: {
                    ObjRec& r = obj_rec(o);
                    if (now - r.t_static > REFRESH_S || r.meshes.empty() && now - r.t_static > 2.0) {
                        r.t_static = now;
                        r.cname = u.class_name(o);
                        std::tie(r.rc, r.rel) = u.root_recipe(o);
                        r.slot = u.slot_addr(o);
                        r.hidden = u.bool_recipe(o, "bHidden");
                        // у сейфа/холодильника несколько мешей — обводим ВСЕ
                        r.meshes = u.actor_mesh_components(o);
                        r.flags = done_recipes(S, o, r.cname);
                        r.group = cls::container_group(r.cname);
                        r.opened = u.bool_recipe(o, "Opened");
                        r.locked = {};
                        if (auto lo = u.prop(u.obj_class(o), "LockableComponent")) {
                            const uint64_t lc = P.u64(o + *lo);
                            if (vh(lc)) r.locked = u.bool_recipe(lc, "bLocked");
                        }
                        r.style = cls::container_style(r.cname);
                        r.lever = has(lower(r.cname), "lever");
                    }
                    if (read_flag(P, r.hidden)) break;   // невыбранная заготовка уровня
                    auto loc = u.read_loc(r.rc, r.rel);
                    if (!loc) {
                        r.t_static = -1e9;
                        break;
                    }
                    conts.push_back({o, &r, *loc});
                    break;
                }
                default: break;
                }
            }
            // у разрушаемых контейнеров есть здоровье: разбитый = HP <= 0 (актёр жив)
            {
                std::vector<ContRaw> keep;
                keep.reserve(conts.size());
                for (auto& c : conts) {
                    if (auto it = hp_owner.find(c.obj); it != hp_owner.end()) std::tie(c.h, c.m) = it->second;
                    if (cont_broken(P, c.h, c.m)) continue;
                    c.done = flags_done(P, c.r->flags);
                    const std::string& g = c.r->group;
                    if (g == "c_safe" || g == "c_locker" || g == "c_fridge" || g == "c_shelf") {
                        if (read_flag(P, c.r->opened)) c.r->looted = true;   // дверцу открывали — лут выпал
                        if (c.r->locked) {
                            if (read_flag(P, c.r->locked))
                                c.r->seen_locked = true;
                            else if (c.r->seen_locked)
                                c.r->looted = true;   // был заперт — теперь открыт: вскрыли
                        }
                        if (c.r->looted) c.done = true;
                    }
                    keep.push_back(c);
                }
                conts.swap(keep);
            }

            // ===== локальный игрок =====
            // только контроллер этого компьютера: у хоста рядом лежат контроллеры друзей (Player — соединение)
            auto pc_valid = [&](uint64_t pc) { return alive_obj(S, pc) && u.is_local_pc(pc); };
            if (!S.pc || !pc_valid(S.pc)) {
                S.pc = 0;
                for (uint64_t pc : pcs)
                    if (pc_valid(pc)) {
                        S.pc = pc;
                        break;
                    }
            }
            uint64_t local_pawn = 0;
            if (S.pc)
                for (const char* k : {"AcknowledgedPawn", "Pawn"})
                    if (auto o = u.prop(u.obj_class(S.pc), k)) {
                        const uint64_t v = P.u64(S.pc + *o);
                        if (vh(v)) {
                            local_pawn = v;
                            break;
                        }
                    }

            // Чья это игра: у своей одиночки и у хоста контроллер — ROLE_Authority (3), у клиента
            // в чужой сессии — AutonomousProxy (2). В чужой сессии тренер, телепорт и магнит не работают
            // (сервер — не мы) и не должны: инструмент только для своей игры / своего хоста.
            // своего контроллера нет (загрузка, меню) — не считаем игру своей
            bool authority = false;
            if (S.pc)
                if (auto ro = u.prop(u.obj_class(S.pc), "Role")) authority = P.u8(S.pc + *ro) == 3;
            // «Тренер в чужой игре» (по желанию): когда хостит друг — только свой персонаж; общее хоста
            // (лифт, машина, рюкзак, вещи на полу) не трогаем. Что считает хост — может не держаться.
            const bool own_mode = authority || cfg.b("client_mode");

            uint64_t own_ps = 0;
            if (S.pc)
                if (auto o = u.prop(u.obj_class(S.pc), "PlayerState")) own_ps = P.u64(S.pc + *o);

            // ===== тренер: бессмертие и прочность (только своё) =====
            {
                S.trainer.set_log(opt_.internal);   // во внутреннем режиме пишем в журнал: после краша видно последнее действие
                TrainerOpt topt{cfg.b("godmode"), cfg.b("nobreak"), cfg.b("nospread"), cfg.b("infammo")};
                topt.need_hp = true;   // своё HP — для карточки «Состояние» (только чтение)
                topt.dmg = step_of(DMG_STEPS, cfg.i("dmg_mult"));
                topt.speed = step_of(SPEED_STEPS, cfg.i("speed_mult"));
                topt.jump = step_of(JUMP_STEPS, cfg.i("jump_mult"));
                topt.norecoil = cfg.b("norecoil");
                topt.flashlight = cfg.b("flashlight");
                topt.fastattack = cfg.b("fastpunch");
                topt.onehit = cfg.b("onehit");
                topt.noheat = cfg.b("noheat");
                topt.noslow = cfg.b("noslow");
                topt.novfx = cfg.b("novfx");
                topt.nofall = cfg.b("nofall");
                topt.noclip = cfg.b("noclip") && opt_.internal;   // вызовы функций движка — только изнутри
                topt.clip_speed = step_of(CLIP_SPEED_STEPS, cfg.i("clip_speed"));
                topt.clip_boost = step_of(CLIP_BOOST_STEPS, cfg.i("clip_boost"));
                topt.clip_look = cfg.b("clip_look");
                topt.car_clip = cfg.b("car_noclip") && opt_.internal;
                {   // своя машина: «Жигули» (они в списке лифтов), которой управляет мой контроллер
                    uint64_t my_car = 0;
                    for (uint64_t e : elevators) {
                        ue::ClassData* cd = u.cls(u.obj_class(e));
                        if (!cd || !cd->chain_sub("Vehicle")) continue;
                        auto co = u.prop(u.obj_class(e), "Controller");
                        if (e == local_pawn || (co && S.pc && P.u64(e + *co) == S.pc)) my_car = e;
                    }
                    S.trainer.set_car(my_car);
                }
                topt.weight = step_of(WEIGHT_STEPS, cfg.i("weight_mult"));
                topt.luck = step_of(LUCK_STEPS, cfg.i("luck_mult"));
                topt.defuse = step_of(DEFUSE_STEPS, cfg.i("defuse_mult"));
                topt.reach = step_of(REACH_STEPS, cfg.i("reach"));
                topt.cage_fuel = cfg.b("cage_fuel");
                topt.cage_fix = cfg.b("cage_fix");
                topt.cage_speed = step_of(CAGE_SPEED_STEPS, cfg.i("cage_speed"));
                topt.cage_scan = step_of(CAGE_SCAN_STEPS, cfg.i("cage_scan"));
                topt.veh = step_of(VEH_STEPS, cfg.i("veh_power"));
                // веселье: только свой персонаж; размер, потолок и телепорт — вызовы движка, только изнутри
                topt.engine = opt_.internal;
                topt.scale = step_of(SCALE_STEPS, cfg.i("body_scale"));
                topt.gravity = step_of(GRAVITY_STEPS, cfg.i("gravity"));
                topt.anim = step_of(ANIM_STEPS, cfg.i("anim_rate"));
                topt.ceiling = cfg.b("ceiling");
                topt.ice = cfg.b("ice");
                topt.drunk = cfg.b("drunk");
                topt.vampire = cfg.b("vampire");
                topt.hedgehog = cfg.b("hedgehog");
                topt.kick = cfg.b("kick");
                topt.boom = cfg.b("boom");
                topt.third = cfg.b("third");
                topt.fov = step_of(FOV_STEPS, cfg.i("fov"));
                if (cfg.b("chaos")) {   // режим хаоса: эффект этой минуты поверх ползунков
                    const int fx = chaos_pick(cfg.i("chaos_seed"), (long long)std::floor(now_s() / CHAOS_PERIOD));
                    topt.chaos_fx = fx;
                    switch (fx) {
                    case 0: topt.scale = 0.4f; break;                                  // гном
                    case 1: topt.scale = 2.2f; break;                                  // великан
                    case 2: topt.ice = true; break;                                    // каток
                    case 3: topt.gravity = 0.17f, topt.ceiling = false; break;         // луна
                    case 4: topt.anim = 3.f, topt.speed = std::max(topt.speed, 1.5f); break;   // Бенни Хилл
                    case 5: topt.speed = 3.f; break;                                   // бег ×3
                    case 6: topt.self_time = 0.45f; break;                             // слоу-мо
                    default: topt.drunk = true; break;                                 // пьяный
                    }
                }
                if (!own_mode) {   // чужая сессия: ничего не пишем, прежние правки тренер вернёт сам
                    topt = TrainerOpt{};
                    topt.need_hp = true;
                } else if (!authority) {   // клиент по желанию: общее хоста и то, что считает хост, — нет
                    topt.cage_fuel = topt.cage_fix = topt.car_clip = false;
                    topt.cage_speed = topt.cage_scan = topt.veh = 1.f;
                    // здоровье, урон, патроны, прочность, атрибуты героя считает хост: запись у клиента лишь
                    // рисует неправду (полная полоса HP, пока на самом деле 130)
                    topt.god = topt.nobreak = topt.infammo = topt.onehit = topt.nofall = topt.flashlight = false;
                    topt.vampire = topt.hedgehog = topt.kick = topt.boom = false;
                    topt.dmg = topt.weight = topt.luck = topt.defuse = 1.f;
                    topt.reach = 0;
                }
                uint64_t hero = 0;   // свой набор героя: владелец — мой PlayerState или моя пешка
                for (uint64_t h : hero_sets) {
                    const uint64_t ow = P.u64(h + 0x20);
                    if (ow && (ow == own_ps || ow == local_pawn)) hero = h;
                }
                std::vector<uint64_t> my_attacks;   // только свои: висят на моём PlayerState
                for (uint64_t a : attack_abils)
                    if (own_ps && P.u64(a + 0x20) == own_ps) my_attacks.push_back(a);
                std::vector<uint64_t> my_combat;   // свой набор боя: владелец — я
                for (uint64_t cs : combat_sets) {
                    const uint64_t ow = P.u64(cs + 0x20);
                    if (ow && (ow == own_ps || ow == local_pawn)) my_combat.push_back(cs);
                }
                S.trainer.set_combat(std::move(my_combat));
                uint64_t cage_set = 0, veh_set = 0;
                for (uint64_t w : world_sets) {
                    const std::string wn = u.class_name(w);
                    if (!cage_set && wn == "LeCageAttributeSet") cage_set = w;
                    if (!veh_set && wn == "RoVehicleAttributeSet") veh_set = w;
                }
                std::vector<uint64_t> my_interact;   // своя способность взаимодействия
                for (uint64_t ia : interacts)
                    if (own_ps && P.u64(ia + 0x20) == own_ps) my_interact.push_back(ia);
                S.trainer.set_world(cage_set, veh_set, std::move(my_interact));
                S.trainer.set_attacks(std::move(my_attacks));
                std::vector<uint64_t> my_fire;   // свои способности стрельбы: висят на моём PlayerState
                for (uint64_t f : fire_abils)
                    if (own_ps && P.u64(f + 0x20) == own_ps) my_fire.push_back(f);
                S.trainer.set_fire(std::move(my_fire));
                {   // свой прыжок и свой переключатель камеры — на моём PlayerState; режимы камеры — у камеры моей пешки
                    uint64_t my_jump = 0, my_sw = 0;
                    for (uint64_t j : jumps)
                        if (own_ps && P.u64(j + 0x20) == own_ps) my_jump = j;
                    for (uint64_t c : cam_switches)
                        if (own_ps && P.u64(c + 0x20) == own_ps) my_sw = c;
                    std::vector<uint64_t> my_modes;
                    for (uint64_t m : cam_modes) {
                        const uint64_t comp = P.u64(m + 0x20);
                        if (local_pawn && vh(comp) && P.u64(comp + 0x20) == local_pawn) my_modes.push_back(m);
                    }
                    S.trainer.set_fun_refs(my_jump, my_sw, std::move(my_modes));
                }
                uint64_t my_creature = 0;   // свой набор существа: висит на моём PlayerState
                for (uint64_t cs : creature_sets)
                    if (own_ps && P.u64(cs + 0x20) == own_ps) my_creature = cs;
                S.trainer.set_creature(my_creature);
                S.trainer.set_targets(recoil_mods, hero);
                S.trainer.set_equipment(equipment);   // стволы в руках: у своего держим нагрев на нуле
                S.trainer.tick(u, S.table, S.pc, local_pawn, own_ps, topt, now);
            }

            // ===== смена этажа -> журнал =====
            runlog.enabled = cfg.b("runlog");
            if (floor_actor) runlog.new_floor(floor_actor, floor_number(S, floor_actor).value_or(-1));

            // ===== качество предметов (карта перечитывается, если появились незнакомые) =====
            {
                bool unknown = rarity_assets.size() != S.rarity_assets;
                for (const auto& it : items)
                    if (!it.r->def_name.empty() && !S.rarity.contains(it.r->def_name) &&
                        !S.rarity_miss.contains(it.r->def_name))
                        unknown = true;
                if (unknown && now - S.rarity_t > (S.rarity_assets ? 20.0 : 2.0)) {
                    S.rarity_t = now;
                    S.rarity_assets = rarity_assets.size();
                    S.rarity = u.rarity_from(rarity_assets);
                    for (const auto& it : items)
                        if (!S.rarity.contains(it.r->def_name)) S.rarity_miss.insert(it.r->def_name);
                }
                for (auto& it : items)
                    if (auto f = S.rarity.find(it.r->def_name); f != S.rarity.end()) it.rarity = f->second;
            }

            // ===== учёт подобранного: предмет исчез рядом со мной = я подобрал =====
            {
                std::optional<V3> my;
                if (local_pawn) {
                    auto [rc, rel] = u.root_recipe(local_pawn);
                    my = u.read_loc(rc, rel);
                }
                std::unordered_set<uint64_t> alive_set;
                for (const auto& it : items) alive_set.insert(it.obj);
                std::vector<std::tuple<uint64_t, V3, std::string, int>> gone;
                for (const auto& [obj, v] : S.last_loc)
                    if (!alive_set.contains(obj) && !alive_obj(S, obj))
                        gone.emplace_back(obj, std::get<0>(v), std::get<1>(v), std::get<2>(v));
                // подбирать можно и издалека (дальность взаимодействия), а автосбор берёт вещи
                // в радиусе — такие подборы тоже засчитываем
                const double reach = std::max(PICKUP_RADIUS, step_of(REACH_STEPS, cfg.i("reach")) + 100.0);
                // исчезло сразу много (смена этажа) — это выгрузка уровня, не подбор
                if (my && !gone.empty() && gone.size() <= 4)
                    for (const auto& [obj, loc, label, cost] : gone)
                        if (dist3(loc, *my) <= reach || picked_.contains(obj)) {
                            ++stats.picked[label];
                            ++stats.n;
                            stats.value += cost;
                            runlog.pickup(label, cost);
                        }
                S.last_loc.clear();
                for (const auto& it : items) S.last_loc[it.obj] = {it.loc, it.label, it.r->cost};
            }

            const double t_p2 = now_s();
            // ===== обводка (Frida) =====
            // хук ProcessEvent нужен обводке и телепорту: запускаем один раз, по требованию
            auto ensure_hl = [&]() {
                if (S.hl || S.hl_tried) return;
                S.hl_tried = true;
                std::string err;
                try {
                    uint64_t sample = 0;
                    for (const auto& s : S.slots)
                        if (s.obj && !(s.flags & ue::DEAD_FLAGS) && u.cls(s.cls) && u.cls(s.cls)->name == "StaticMeshComponent") {
                            sample = s.obj;
                            break;
                        }
                    if (!sample) throw std::runtime_error("нет StaticMeshComponent");
                    auto hits = u.find_process_event(sample);
                    if (hits.size() != 1) throw std::runtime_error(std::format("ProcessEvent: {} кандидатов", hits.size()));
                    const uint64_t mc = u.find_uclass(S.table, "MeshComponent");
                    const uint64_t fd = u.find_ufunction(mc, "SetRenderCustomDepth");
                    const uint64_t fs = u.find_ufunction(mc, "SetCustomDepthStencilValue");
                    for (uint64_t f : {fd, fs})
                        if (!f || !(P.u32(f + 0xB0) & 0x400)) throw std::runtime_error("UFunction рендера не найдена");
                    auto hl = std::make_unique<Outliner>();
                    if (!hl->start({S.proc.pid(), hits[0].second, fd, fs, u.guobj()}, err)) throw std::runtime_error(err);
                    S.hl = std::move(hl);
                    S.hl_status = "вкл";
                } catch (const std::exception& e) {
                    S.hl_status = std::string("недоступна: ") + e.what();
                }
            };
            // ===== телепорт своей пешки =====
            {
                V3 to;
                bool req = false;
                {
                    std::lock_guard lk(tp_m_);
                    req = tp_req_;
                    to = tp_to_;
                    tp_req_ = false;
                }
                if (req) {
                    if (!own_mode) {
                        tp_note_ = "телепорт — в своей игре, на своём хосте или с «Тренером в чужой игре»";
                    } else if (!opt_.internal) {
                        tp_note_ = "телепорт — только во внутреннем режиме";
                    } else if (!local_pawn) {
                        tp_note_ = "своя пешка не найдена";
                    } else {
                        if (S.hl_tried && !S.hl) S.hl_tried = false;   // ещё попытка
                        ensure_hl();
                        if (!actor_cls_) actor_cls_ = u.find_uclass(S.table, "Actor");
                        if (!fn_tp_ && actor_cls_) fn_tp_ = u.find_ufunction(actor_cls_, "K2_TeleportTo");
                        const uint64_t fn = fn_tp_;
                        if (!S.hl) {
                            tp_note_ = "нет доступа к потоку игры";
                        } else if (!fn) {
                            tp_note_ = "функция телепорта не найдена";
                        } else {
                            // параметры — по рефлексии: DestLocation (FVector), DestRotation (FRotator)
                            const auto dl = u.func_param(fn, "DestLocation"), dr = u.func_param(fn, "DestRotation");
                            if (!dl || !dr) {
                                tp_note_ = "непонятные параметры телепорта";
                            } else {
                                std::vector<uint8_t> parms(std::max(*dl, *dr) + 64, 0);   // + место под bool-результат
                                const double loc[3] = {to.x, to.y, to.z};
                                memcpy(parms.data() + *dl, loc, sizeof loc);
                                double rot[3] = {0, 0, 0};   // взгляд сохраняем: берём поворот контроллера
                                if (auto cr = u.prop(u.obj_class(S.pc), "ControlRotation")) {
                                    rot[1] = P.f64(S.pc + *cr + 8);
                                }
                                memcpy(parms.data() + *dr, rot, sizeof rot);
                                tp_note_ = S.hl->call(local_pawn, u.obj_class(local_pawn), fn, parms)
                                               ? std::format("телепорт: {:.0f} м", dist3(to, u.actor_location(local_pawn).value_or(to)) / 100)
                                               : "телепорт не отправлен";
                            }
                        }
                    }
                }
            }
            // ===== магнит: нужная вещь — к прицелу (только своя игра / свой хост, внутренний режим) =====
            {
                std::vector<std::pair<uint64_t, V3>> mv;
                {
                    std::lock_guard lk(tp_m_);
                    mv.swap(moves_);
                }
                if (!mv.empty() && authority && opt_.internal) {
                    ensure_hl();
                    if (!actor_cls_) actor_cls_ = u.find_uclass(S.table, "Actor");
                    if (!fn_setloc_ && actor_cls_) fn_setloc_ = u.find_ufunction(actor_cls_, "K2_SetActorLocation");
                    if (S.hl && fn_setloc_) {
                        const auto nl = u.func_param(fn_setloc_, "NewLocation"), tp = u.func_param(fn_setloc_, "bTeleport");
                        if (nl)
                            for (const auto& [o, to] : mv) {
                                if (!u.object_alive(o)) continue;
                                std::vector<uint8_t> parms(0x200, 0);   // параметры функции — 0x128 байт
                                const double loc[3] = {to.x, to.y, to.z};
                                memcpy(parms.data() + *nl, loc, sizeof loc);
                                if (tp && *tp < parms.size()) parms[*tp] = 1;   // без физики по пути
                                S.hl->call(o, u.obj_class(o), fn_setloc_, parms);
                            }
                    }
                }
            }
            // ===== автоподбор ШТАТНОЙ функцией игры (свой хост, внутренний режим) =====
            // Вещь не двигаем: спрашиваем у игры её IPickupable и отдаём своему инвентарю
            // тем же вызовом, что и обычный подбор, после чего убираем вещь из мира.
            {
                std::vector<uint64_t> pk;
                {
                    std::lock_guard lk(tp_m_);
                    pk.swap(picks_);
                }
                const int want_inv = step_of(INV_SIZE_STEPS, cfg.i("inv_size"));
                // размер инвентаря: пока не применён, плюс раз в 5 с — не сменился ли сам инвентарь
                const bool inv_work = want_inv && (want_inv != inv_size_done_ || now - inv_t_ > 5.0);
                if ((!pk.empty() || !pick_wait_.empty() || inv_work) && authority && opt_.internal) {
                    ensure_hl();
                    if (S.hl) {
                        if (!pick_looked_) {   // ищем статику и функции один раз
                            pick_looked_ = true;
                            if (const uint64_t c = u.find_uclass(S.table, "PickupableExtendStatics")) {
                                pick_cls_ = c;
                                pick_cdo_ = P.u64(c + 0x110);   // UClass::ClassDefaultObject
                                fn_getpick_ = u.find_ufunction(c, "GetFirstPickupableFromActor");
                                fn_addpick_ = u.find_ufunction(c, "AddPickupToInventory");
                            }
                            if (!actor_cls_) actor_cls_ = u.find_uclass(S.table, "Actor");
                            if (actor_cls_) fn_destroy_ = u.find_ufunction(actor_cls_, "K2_DestroyActor");
                        }
                        // Свой инвентарь: компонент, принадлежащий мне. Ищем раз в 5 с, а не каждый тик —
                        // обход всей таблицы объектов дорогой.
                        if (!vh(inv_) || !u.object_alive(inv_) || now - inv_t_ > 5.0) {
                            inv_t_ = now;
                            uint64_t found = 0;
                            for (const auto& sl : S.table) {
                                if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
                                const uint64_t ow = P.u64(sl.obj + 0x20);
                                if (ow != S.pc && ow != local_pawn && ow != own_ps) continue;
                                ue::ClassData* d = u.cls(u.obj_class(sl.obj));
                                if (d && d->chain_sub("InventoryExtendManagerComponent")) {
                                    found = sl.obj;
                                    break;
                                }
                            }
                            if (found != inv_) {   // новый этаж / возрождение — инвентарь другой
                                inv_ = found;
                                inv_size_done_ = -1;
                            }
                        }
                        const uint64_t inv = inv_;
                        // Размер инвентаря: та же функция, которой игра увеличивает сумку. ТОЛЬКО
                        // увеличиваем — при меньшем размере игра урезала бы слоты вместе с вещами.
                        if (want_inv && vh(inv) && want_inv != inv_size_done_) {
                            const uint64_t ic = u.obj_class(inv);
                            int have = 0;   // самый большой массив компонента — не меньше нынешнего размера
                            for (const auto& [nm, pr] : u.props(ic))
                                if (u.fname(pr.type) == "ArrayProperty") {
                                    const int32_t n = int32_t(P.u32(inv + pr.off + 8));
                                    const int32_t mx = int32_t(P.u32(inv + pr.off + 12));
                                    if (n >= 0 && n < 100000) have = std::max(have, int(n));
                                    if (mx >= 0 && mx < 100000) have = std::max(have, int(mx));
                                }
                            if (!fn_invsize_) fn_invsize_ = u.find_ufunction(ic, "SetInventorySize");
                            if (want_inv <= have) {
                                inv_size_done_ = want_inv;   // уже не меньше — не трогаем
                            } else if (fn_invsize_) {
                                std::vector<uint8_t> parms(8, 0);
                                memcpy(parms.data(), &want_inv, 4);
                                if (S.hl->call(inv, ic, fn_invsize_, parms)) inv_size_done_ = want_inv;
                            }
                        }
                        if (vh(inv) && !fn_freeslot_) fn_freeslot_ = u.find_ufunction(u.obj_class(inv), "GetNextFreeSlot");
                        // Без проверки свободного места подбор опасен: вещь убрали бы из мира, даже если
                        // она не влезла. Нет функции проверки — автосбор не работает вовсе.
                        if (pick_cdo_ && fn_getpick_ && fn_addpick_ && fn_destroy_ && fn_freeslot_ && vh(inv)) {
                            const uint64_t ic = u.obj_class(inv);
                            // шаг 1: спросить у игры IPickupable вещи и есть ли свободный слот
                            for (uint64_t o : pk) {
                                if (pick_wait_.size() >= 4 || !u.object_alive(o) || picked_.contains(o)) continue;
                                if (std::any_of(pick_wait_.begin(), pick_wait_.end(),
                                                [&](const PickWait& w) { return w.obj == o; }))
                                    continue;
                                std::vector<uint8_t> parms(24, 0);
                                memcpy(parms.data(), &o, 8);
                                // вещь передаётся параметром — она же «страж»: исчезла — вызова не будет
                                const uint32_t ia = S.hl->call_id(pick_cdo_, pick_cls_, fn_getpick_, parms, o, u.obj_class(o));
                                const uint32_t ib = S.hl->call_id(inv, ic, fn_freeslot_, std::vector<uint8_t>(16, 0));
                                if (ia && ib) pick_wait_.push_back({ia, ib, o, now});
                            }
                            // шаг 2: пришли оба ответа — отдать вещь инвентарю и только потом убрать из мира.
                            // Не больше одной вещи за тик: свободный слот проверялся для одной.
                            for (size_t k = 0; k < pick_wait_.size();) {
                                PickWait& w = pick_wait_[k];
                                if (!w.got_pick) w.got_pick = S.hl->take_result(w.id_pick, w.r_pick);
                                if (!w.got_slot) w.got_slot = S.hl->take_result(w.id_slot, w.r_slot);
                                if (!w.got_pick || !w.got_slot) {
                                    if (now - w.t > 3.0)
                                        pick_wait_.erase(pick_wait_.begin() + k);   // не дождались — бросаем
                                    else
                                        ++k;
                                    continue;
                                }
                                const PickWait done = std::move(w);
                                pick_wait_.erase(pick_wait_.begin() + k);
                                if (done.r_pick.size() < 24 || done.r_slot.size() < 4) continue;   // вызова не было
                                int32_t slot = -1;
                                memcpy(&slot, done.r_slot.data(), 4);
                                if (slot < 0) continue;   // места нет — вещь НЕ трогаем, иначе она пропала бы
                                uint64_t iobj = 0, iptr = 0;
                                memcpy(&iobj, done.r_pick.data() + 8, 8);
                                memcpy(&iptr, done.r_pick.data() + 16, 8);
                                if (!iobj || !iptr || !u.object_alive(done.obj) || picked_.contains(done.obj)) continue;
                                const uint64_t oc = u.obj_class(done.obj);
                                std::vector<uint8_t> add(24, 0);
                                memcpy(add.data(), &inv, 8);
                                memcpy(add.data() + 8, &iobj, 8);
                                memcpy(add.data() + 16, &iptr, 8);
                                S.hl->call(pick_cdo_, pick_cls_, fn_addpick_, add, done.obj, oc);
                                S.hl->call(done.obj, oc, fn_destroy_, {});
                                picked_[done.obj] = now;
                                break;
                            }
                        }
                    }
                }
                if (pick_wait_.size() > 16) pick_wait_.clear();
                std::erase_if(picked_, [&](const auto& kv) { return now - kv.second > 10.0; });
            }
            // вызовы функций движка, которые подготовил тренер (noclip): только изнутри, своя игра/свой хост
            if (auto calls = S.trainer.take_calls(); !calls.empty() && own_mode && opt_.internal) {
                ensure_hl();
                if (S.hl)
                    for (auto& c : calls) S.hl->call(c.obj, c.cls, c.fn, c.parms);
            }
            const bool haz = opt_.outline_allowed && cfg.b("outline");
            if (haz && !S.prev_haz && !S.hl) S.hl_tried = false;   // включили снова — новая попытка
            if (haz) {
                ensure_hl();
                if (S.hl) {
                    try {
                        // обводим только то, что не скрыто в меню; со скрытого обводка снимается
                        std::vector<Outliner::Comp> tc;
                        for (const auto& t : traps)
                            if (cfg.trap_visible(t.r->group))
                                for (const auto& c : t.r->comps) tc.push_back(c);
                        const int trap_stn = 3;
                        std::map<uint64_t, std::pair<uint64_t, int>> live;
                        for (const auto& it : items) {
                            if (it.hidden || !it.r->mesh) continue;
                            if (!cfg.item_visible(it.label, it.cat, it.rarity)) continue;
                            live[it.r->mesh] = {u.obj_class(it.r->mesh),
                                                cls::item_stencil(it.rarity, it.r->category)};
                        }
                        for (const auto& c : conts) {
                            if (c.done || !cfg.cont_visible(c.r->group)) continue;
                            if (c.r->style.stencil < 0) continue;   // запертая дверь: у игры своя подсветка
                            const int stn = c.r->style.stencil;
                            for (uint64_t m : c.r->meshes)
                                if (!live.contains(m)) live[m] = {u.obj_class(m), stn};
                        }
                        // Игра сама снимает подсветку с меша: наведёшь прицел на вещь — она ставит свою
                        // («можно взять», номер 1), отведёшь — выключает подсветку целиком, вместе с нашей. А мы
                        // помнили, что уже обвели, и не включали снова — обводка пропадала насовсем. Когда
                        // очередь заданий пуста, сверяем живое состояние и забываем сброшенные меши.
                        if (S.hl->pending() == 0) {
                            auto lost = [&](uint64_t m, int want) {
                                const BoolRecipe r = u.bool_recipe(m, "bRenderCustomDepth");
                                if (!r) return false;
                                if (!read_flag(P, r)) return true;
                                auto so = u.prop(u.obj_class(m), "CustomDepthStencilValue");
                                return so && int32_t(P.u32(m + *so)) != want;
                            };
                            for (const auto& [m, k] : tc)
                                if (S.hl->applied(m) && lost(m, trap_stn)) S.hl->forget(m);
                            for (const auto& [m, v] : live)
                                if (S.hl->applied(m) && lost(m, v.second)) S.hl->forget(m);
                        }
                        S.hl->sync_traps(tc, trap_stn);
                        S.hl->sync_items(live);
                        std::vector<Outliner::Comp> eq;
                        for (uint64_t e : equipment)
                            for (uint64_t m : u.actor_mesh_components(e)) eq.emplace_back(m, u.obj_class(m));
                        S.hl->scrub(eq);
                        S.hl_status = S.hl->status();
                    } catch (const std::exception& e) {
                        S.hl_status = std::string("ошибка: ") + e.what();
                    }
                }
            } else {
                if (S.prev_haz && S.hl) S.hl->clear();
                S.hl_status = opt_.outline_allowed ? "выкл" : "тест (без обводки)";
            }
            S.prev_haz = haz;

            const double t_hl = now_s();
            // ===== снимок =====
            auto snap = std::make_shared<Snapshot>();
            Snapshot& sn = *snap;
            sn.ready = true;
            sn.state = "ok";
            sn.pid = S.proc.pid();
            sn.has_rect = game_rect_cached(S.game_hwnd, sn.pid, sn.rx, sn.ry, sn.rw, sn.rh);
            sn.cam_base = u.camera_base(S.pc);
            sn.level = vh(local_pawn) ? P.u64(local_pawn + 0x20) : (S.pc ? P.u64(S.pc + 0x20) : 0);   // Outer = уровень
            for (uint64_t ia : interacts) {   // свои способности на моём PlayerState: дальность взаимодействия, занят ли сбор
                if (!own_ps || P.u64(ia + 0x20) != own_ps) continue;
                const uint64_t ic = u.obj_class(ia);
                ue::ClassData* cd = ic ? u.cls(ic) : nullptr;
                if (!cd) continue;
                if (cd->chain_has("GA_Interact")) {
                    if (auto ro = u.prop(ic, "InteractionScanRange")) sn.ia_range = P.f32(ia + *ro);
                } else if (cd->chain_has("GA_Interaction_Collect_Base_C") && sn.collect_busy.size() < 8) {
                    if (BoolRecipe b = u.bool_recipe(ia, "bIsActive")) sn.collect_busy.push_back(b);
                }
            }
            // подбор без прицела: SendGameplayEventToActor(своя пешка, «Ability.Interaction.Activate», цель — вещь)
            if (opt_.internal && !S.ev_tried) {
                S.ev_tried = true;
                const uint64_t lib = u.find_uclass(S.table, "AbilitySystemBlueprintLibrary");
                const uint64_t fn = lib ? u.find_ufunction(lib, "SendGameplayEventToActor") : 0;
                auto pa = fn ? u.func_param(fn, "Actor") : std::nullopt;
                auto pt = fn ? u.func_param(fn, "EventTag") : std::nullopt;
                auto pp = fn ? u.func_param(fn, "Payload") : std::nullopt;
                uint64_t pst = 0;   // FGameplayEventData — структура параметра Payload
                for (uint64_t node = fn ? P.u64(fn + 0x50) : 0, k = 0; vh(node) && k < 16 && !pst; node = P.u64(node + 0x18), ++k)
                    if (u.fname(P.u32(node + 0x20)) == "Payload")
                        for (uint32_t so : {0x70u, 0x78u, 0x80u}) {
                            const uint64_t c = P.u64(node + so);
                            if (vh(c) && u.class_name(c) == "ScriptStruct") {
                                pst = c;
                                break;
                            }
                        }
                auto field = [&](const char* n) -> int64_t {
                    for (uint64_t node = pst ? P.u64(pst + 0x50) : 0, k = 0; vh(node) && k < 32; node = P.u64(node + 0x18), ++k)
                        if (u.fname(P.u32(node + 0x20)) == n) return P.u32(node + 0x44);
                    return -1;
                };
                const int64_t ft = field("EventTag"), fi = field("Instigator"), fg = field("Target");
                if (lib && fn && pa && pt && pp && ft >= 0 && fi >= 0 && fg >= 0) {
                    S.ev_cdo = P.u64(lib + ue::CDO_OFF), S.ev_cls = u.obj_class(S.ev_cdo), S.ev_fn = fn;
                    S.ev_size = P.u32(fn + 0xB6) & 0xFFFF, S.ev_actor = *pa, S.ev_tagoff = *pt, S.ev_payload = *pp;
                    S.pl_tag = uint32_t(ft), S.pl_inst = uint32_t(fi), S.pl_target = uint32_t(fg);
                }
            }
            if (S.ev_fn && !S.ev_tag)   // тег запуска сбора — из AbilityTriggers своих способностей сбора
                for (uint64_t ia : interacts)
                    if (auto to = u.prop(u.obj_class(ia), "AbilityTriggers")) {
                        const uint64_t data = P.u64(ia + *to);
                        if (vh(data) && P.u32(ia + *to + 8) > 0 && u.fname(P.u32(data)) == "Ability.Interaction.Activate") {
                            S.ev_tag = P.u64(data);
                            break;
                        }
                    }
            if (S.ev_fn && S.ev_tag && own_mode && vh(local_pawn)) {
                sn.pawn = local_pawn;
                sn.ev_obj = S.ev_cdo, sn.ev_cls = S.ev_cls, sn.ev_fn = S.ev_fn, sn.ev_tag = S.ev_tag;
                sn.ev_size = S.ev_size, sn.ev_actor = S.ev_actor, sn.ev_tagoff = S.ev_tagoff, sn.ev_payload = S.ev_payload;
                sn.pl_tag = S.pl_tag, sn.pl_inst = S.pl_inst, sn.pl_target = S.pl_target;
            }
            for (const auto& p : players) {
                uint64_t pawn = p.pawn;
                if (!vh(pawn) || pawn == local_pawn) continue;
                CharRec c = char_rec(S, pawn, now);
                c.name = p.name;
                c.hp = p.h;
                c.mx = p.m;
                sn.players.push_back(std::move(c));
            }
            const std::optional<int> my_team = local_pawn ? u.team_of(local_pawn) : std::nullopt;
            const uint64_t my_world = local_pawn ? u.world_of(local_pawn) : 0;
            if (local_pawn && local_pawn != S.warm_pawn)   // смещения костей общие для класса — находим по своему герою
                if (const uint64_t m = u.pawn_mesh(local_pawn); m && u.skel_layout(m)) S.warm_pawn = local_pawn;
            struct Cand {
                uint64_t pawn;
                V3 loc;
                std::string cname;
                bool idle;      // без контроллера и с полным HP
                bool no_ctrl;   // без контроллера вовсе: живой враг всегда с контроллером
            };
            std::vector<Cand> cand;
            for (const auto& e : enemies) {
                PawnRec& pr = S.pawns[e.pawn];
                // своя команда = союзник/спутник (фамильяр едет с тобой в лифте)
                const std::optional<int> team =
                    pr.team_off ? std::optional<int>(P.u8(e.pawn + *pr.team_off)) : std::nullopt;
                if (my_team && team && *team == *my_team) continue;
                // бот из другого мира (превью в PocketWorlds для UI) — не враг
                if (my_world) {
                    const uint64_t w = u.world_of(e.pawn);
                    if (w && w != my_world) continue;
                }
                const float hp = P.f32(pr.h), mx = P.f32(pr.m);
                const bool ctrl = pr.ctrl_off && vh(P.u64(e.pawn + *pr.ctrl_off));
                cand.push_back({e.pawn, e.loc, pr.cname, !ctrl && mx > 0 && hp >= mx, !ctrl});
            }
            // «ВИТРИНА»: в лифте по одному боту каждого типа стоят без контроллера с полным HP
            std::vector<V3> elev_locs;
            for (uint64_t e : elevators)
                if (auto l = u.actor_location(e)) elev_locs.push_back(*l);
            for (const auto& c : cand) {
                // в лифте стоит «витрина» — по боту каждого вида с этажа. Контроллера у них нет,
                // поэтому ранить витрину можно, а HP уже не признак: смотрим только на контроллер.
                if (c.no_ctrl && std::any_of(elev_locs.begin(), elev_locs.end(),
                                             [&](const V3& l) { return dist3(c.loc, l) <= ELEVATOR_PREVIEW_R; }))
                    continue;
                if (c.idle && std::any_of(cand.begin(), cand.end(), [&](const Cand& o) {
                        return &o != &c && o.idle && o.cname != c.cname && dist3(o.loc, c.loc) <= PREVIEW_CLUSTER_R;
                    }))
                    continue;
                PawnRec& pr = S.pawns[c.pawn];
                CharRec r = char_rec(S, c.pawn, now);
                r.name = pr.label;
                if (ue::ClassData* cd = u.cls(u.obj_class(c.pawn)))
                    r.boss = cd->chain_sub("Boss") || has(lower(cd->name), "motherof");
                r.hp = pr.h;
                r.mx = pr.m;
                if (r.loc.x == 0 && r.loc.y == 0 && r.loc.z == 0) r.loc = c.loc;
                sn.enemies.push_back(std::move(r));
            }
            S.drawn_enemies.clear();
            for (const auto& e : sn.enemies) S.drawn_enemies.insert(e.obj);
            // предмет внутри ещё не открытого шкафа/холодильника/полки/сейфа — не показываем:
            // его всё равно не взять, а подпись торчит сквозь дверцу
            // морозилка (B_FreezerBox_C) — ловушка-комната: туши и лут внутри неё видно сквозь стены.
            // Замер на живой игре: содержимое в 233…417 см, ближайшее снаружи — 558 см.
            std::vector<V3> freezers;
            for (const auto& t : traps)
                if (has(lower(t.r->cname), "freezer")) freezers.push_back(t.loc);
            auto inside_freezer = [&](const V3& loc) {
                for (const V3& f : freezers)
                    if (dist3(loc, f) <= 470.0) return true;
                return false;
            };
            // в каком закрытом контейнере лежит предмет: -2 морозилка, -1 ни в каком
            auto closed_owner = [&](const V3& loc) -> int {
                if (inside_freezer(loc)) return -2;
                for (size_t k = 0; k < conts.size(); ++k) {
                    const auto& c = conts[k];
                    if (c.done) continue;
                    const std::string& g = c.r->group;
                    if (g != "c_locker" && g != "c_fridge" && g != "c_shelf" && g != "c_safe") continue;
                    if (hdist(loc, c.loc) <= 60.0 && std::fabs(loc.z - c.loc.z) <= 130.0) return int(k);
                }
                return -1;
            };
            std::vector<std::map<std::string, int>> inside(conts.size());
            for (const auto& it : items) {
                if (it.hidden) continue;
                ItemRec r;
                const int own = closed_owner(it.loc);
                r.in_closed = own != -1;
                if (own >= 0) ++inside[size_t(own)][it.label];
                r.obj = it.obj;
                r.slot = it.r->slot;
                r.rc = it.r->rc;
                r.rel = it.r->rel;
                r.loc = it.loc;
                r.label = it.label;
                r.cat = it.cat;
                r.cost = it.r->cost;
                r.rarity = it.rarity;
                r.upgrade = it.r->upgrade;
                sn.items.push_back(std::move(r));
            }
            for (size_t ck = 0; ck < conts.size(); ++ck) {
                const auto& c = conts[ck];
                if (c.done) continue;   // открыт/использован/разбит — скрываем
                ContRec r;
                for (const auto& [label, n] : inside[ck]) r.inside.emplace_back(label, n);
                std::sort(r.inside.begin(), r.inside.end(), [](auto& a, auto& b) { return a.second > b.second; });
                r.obj = c.obj;
                r.slot = c.r->slot;
                r.rc = c.r->rc;
                r.rel = c.r->rel;
                r.loc = c.loc;
                r.name = c.r->cname;
                r.group = c.r->group;
                r.style = c.r->style;
                r.hp = c.h;
                r.mx = c.m;
                r.flags = c.r->flags;
                r.lever = c.r->lever;
                r.in_closed = inside_freezer(c.loc);
                sn.containers.push_back(std::move(r));
            }
            for (const auto& t : traps) {
                if (read_flag(P, t.r->detonating)) continue;   // мина уже взрывается
                // Сработавшая ловушка больше не опасна: растяжка порвана, капкан захлопнут.
                // Мин это НЕ касается: ошибись я с флагом — пропавшая мина хуже лишней метки,
                // а взорвавшаяся мина и так исчезает из таблицы объектов.
                if (t.r->group != "t_mine" && t.r->group != "t_vehicle" &&
                    (read_flag(P, t.r->activated) || read_flag(P, t.r->cooldown)))
                    continue;
                TrapRec r;
                r.obj = t.obj;
                r.slot = t.r->slot;
                r.rc = t.r->rc;
                r.rel = t.r->rel;
                r.loc = t.loc;
                r.label = t.r->label;
                r.group = t.r->group;
                r.cname = t.r->cname;
                // активная ловушка со скрытой моделью — в игре её НЕ ВИДНО
                bool seen = t.r->vis.empty();
                for (const auto& [v, hid] : t.r->vis) {
                    const bool visible = !v || read_flag(P, v);
                    if (visible && !read_flag(P, hid)) seen = true;
                }
                if (!seen) r.label += " (невидимая)";
                sn.traps.push_back(std::move(r));
            }
            for (uint64_t e : elevators) {
                if (u.bool_prop(e, "bHidden").value_or(false)) continue;
                auto [rc, rel] = u.root_recipe(e);
                auto l = u.read_loc(rc, rel);
                if (!l) continue;
                ElevRec r;
                r.obj = e;
                r.slot = u.slot_addr(e);
                r.rc = rc;
                r.rel = rel;
                r.loc = *l;
                if (const ue::ClassData* cd = u.cls(u.obj_class(e)))
                    r.car = cd->chain_sub("Vehicle");
                sn.elevators.push_back(r);
                // клеть: топливо, техсостояние и груз (атрибуты GAS: CurrentValue @+0xC)
                if (!r.car && !sn.cage.ok)
                    if (auto co = u.prop(u.obj_class(e), "CageSet")) {
                        const uint64_t set = P.u64(e + *co);
                        if (vh(set)) {
                            const auto& pm = u.props(u.obj_class(set));
                            auto at = [&](const char* n) -> float {
                                auto it = pm.find(n);
                                return it == pm.end() ? -1.f : P.f32(set + it->second.off + 0xC);
                            };
                            CageInfo ci;
                            ci.fuel = at("Fuel"), ci.fuel_max = at("MaxFuel");
                            ci.tech = at("TechnicalState"), ci.tech_max = at("MaxTechnicalState");
                            ci.weight = at("Weight"), ci.weight_max = at("MaxWeight");
                            auto sane = [](float v, float m) {
                                return std::isfinite(v) && std::isfinite(m) && m > 0 && m < 1e6 && v >= 0 && v <= m * 1.5f;
                            };
                            ci.ok = sane(ci.fuel, ci.fuel_max) && sane(ci.tech, ci.tech_max);
                            if (!sane(ci.weight, ci.weight_max)) ci.weight = ci.weight_max = 0;
                            if (ci.ok) sn.cage = ci;
                        }
                    }
            }
            if (vh(quest_mgr)) read_quests(u, quest_mgr, sn.quests);
            // меню/инвентарь игры открыт = контроллер показывает курсор (автоскрытие)
            if (S.pc) sn.cursor = u.bool_recipe(S.pc, "bShowMouseCursor");
            sn.hl_status = S.hl_status;
            sn.stats = stats;
            sn.floor = runlog.num;
            sn.trainer = S.trainer.info();
            sn.can_tp = opt_.internal && own_mode;
            sn.host = authority;
            sn.tp_note = tp_note_;

            // ===== F9: дамп «что под прицелом» =====
            if (dump_req_.load() != dump_seen) {
                dump_seen = dump_req_.load();
                ue::Cam cam;
                if (!ue::read_camera(P, sn.cam_base, cam)) {
                    toast = "F9: нет камеры";
                } else {
                    const double pr = cam.rot.x * 3.14159265358979 / 180, yr = cam.rot.y * 3.14159265358979 / 180;
                    const V3 fwd{std::cos(pr) * std::cos(yr), std::cos(pr) * std::sin(yr), std::sin(pr)};
                    std::unordered_map<uint64_t, std::pair<float, float>> hpv;
                    for (const auto& s : S.slots)
                        if (s.kind == Kind::Hp)
                            if (auto it = S.recs.find(s.obj); it != S.recs.end() && !hpv.contains(it->second.owner))
                                hpv[it->second.owner] = {P.f32(it->second.h), P.f32(it->second.m)};
                    std::unordered_map<uint64_t, std::string> marked;
                    for (const auto& i : sn.items) marked[i.obj] = "предмет";
                    for (const auto& c : sn.containers) marked[c.obj] = "контейнер";
                    for (const auto& t : sn.traps) marked[t.obj] = "ловушка";
                    std::unordered_set<uint64_t> foe_pawns;
                    for (const auto& e : enemies) foe_pawns.insert(e.pawn);
                    struct Row {
                        double key, t, perp;
                        uint64_t o;
                        uint32_t idx;
                        V3 loc;
                    };
                    std::vector<Row> rows;
                    for (uint32_t i = 0; i < n; ++i) {
                        const Slot& s = S.slots[i];
                        if (!s.obj || !s.cls) continue;
                        ue::ClassData* d = u.cls(s.cls);
                        if (!d || !d->chain_has("Actor")) continue;
                        auto loc = u.actor_location(s.obj);
                        if (!loc) continue;
                        const V3 v = *loc - cam.loc;
                        const double t = v.x * fwd.x + v.y * fwd.y + v.z * fwd.z;
                        if (!(t > 0 && t <= DUMP_RANGE)) continue;
                        const double perp = dist3(v, V3{t * fwd.x, t * fwd.y, t * fwd.z});
                        if (perp > 120 + t * 0.12 || dist3(*loc, cam.loc) < 120) continue;
                        const std::string& sname = u.fname(P.u32(s.obj + 0x18));
                        if (sname.empty() || sname.starts_with("Default__")) continue;
                        // невидимое (эффекты, контроллеры ИИ) не интересно
                        if (s.kind == Kind::None && u.actor_mesh_components(s.obj).empty()) continue;
                        rows.push_back({perp / std::max(t, 100.0), t, perp, s.obj, i, *loc});
                    }
                    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.key < b.key; });
                    std::string out = std::format("KLETKA ESP — F9 дамп {}\n", local_time("%Y-%m-%d %H:%M:%S"));
                    out += std::format("камера [{:.0f}, {:.0f}, {:.0f}]  поворот [{:.1f}, {:.1f}, {:.1f}]\n", cam.loc.x,
                                       cam.loc.y, cam.loc.z, cam.rot.x, cam.rot.y, cam.rot.z);
                    out += "Объекты вдоль взгляда (ближние к центру экрана первыми):\n\n";
                    const std::optional<int> myteam = local_pawn ? u.team_of(local_pawn) : std::nullopt;
                    int shown = 0;
                    for (const auto& r : rows) {
                        if (shown++ >= DUMP_MAX) break;
                        const Slot& s = S.slots[r.idx];
                        ue::ClassData* d = u.cls(s.cls);
                        const std::string cn = d ? d->name : "?";
                        std::vector<std::string> chain = d ? d->chain : std::vector<std::string>{};
                        std::string why;
                        auto mk = marked.find(r.o);
                        const bool alive = !(s.flags & ue::DEAD_FLAGS);
                        const bool hidden = u.bool_prop(r.o, "bHidden").value_or(false);
                        if (u.is_enemy_class(s.cls)) {
                            if (S.drawn_enemies.contains(r.o)) why = "ОТМЕЧЕН как враг";
                            else if (!alive) why = "не отмечен: удалён (Garbage)";
                            else if (hidden) why = "не отмечен: актёр скрыт (bHidden)";
                            else if (!foe_pawns.contains(r.o)) why = "не отмечен: у пешки не найден набор здоровья";
                            else if (myteam && u.team_of(r.o) == myteam) why = std::format("не отмечен: та же команда, что у тебя ({})", *myteam);
                            else if (local_pawn && u.world_of(r.o) && u.world_of(r.o) != u.world_of(local_pawn)) why = "не отмечен: другой мир (превью UI)";
                            else if (!u.has_controller(r.o)) why = "не отмечен: без контроллера и с полным HP — принят за «витрину»";
                            else why = "не отмечен: отсеян фильтром витрины";
                        } else if (mk != marked.end()) {
                            why = "ОТМЕЧЕН как " + mk->second;
                        } else if (!alive) {
                            why = "не отмечен: объект удалён (Garbage)";
                        } else if (hidden) {
                            why = "не отмечен: скрыт игрой (невыбранная заготовка уровня, неактивна)";
                        } else if (s.kind == Kind::Container) {
                            auto h = hpv.find(r.o);
                            why = (h != hpv.end() && h->second.first <= 0 && h->second.second > 0)
                                      ? std::format("не отмечен: считается разбитым (HP {}/{})", h->second.first, h->second.second)
                                      : "не отмечен: контейнер открыт/использован/разбит по флагу";
                        } else if (s.kind == Kind::Item) {
                            why = "не отмечен: предмет отфильтрован";
                        } else if (s.kind != Kind::None && s.kind != Kind::Pending) {
                            why = "класс распознан, но не в списке";
                        } else if (cls::is_container(cn, chain)) {
                            why = "не отмечен: класс подходит, но ещё не просканирован";
                        } else {
                            why = "не отмечен: класс не распознан как предмет/контейнер/ловушка/враг";
                        }
                        std::string flags;
                        for (const char* f : {"Opened", "Used", "Destroyed", "bHidden", "bActivated", "_performingDetonation"})
                            if (auto v = u.bool_prop(r.o, f)) flags += std::format("{}={} ", f, *v ? "да" : "нет");
                        for (const char* f : {"OpenedBy", "PlayerInstigator"})
                            if (auto off = u.prop(s.cls, f)) {
                                const uint64_t pp = P.u64(r.o + *off);
                                flags += std::format("{}={} ", f, vh(pp) ? u.class_name(pp) : std::string("нет"));
                            }
                        // облутанность сейфа/шкафа: все возможные постоянные признаки + содержимое лут-компонента
                        if (s.kind == Kind::Container) {
                            for (const char* f : {"IsLocallyBroken", "bLooted", "Looted", "bWasOpened", "WasOpened",
                                                  "bOpenedOnce", "HasBeenOpened", "bInteracted", "Interacted", "bLootSpawned",
                                                  "LootSpawned", "bEmptied", "Emptied", "bRobbed", "bContentTaken", "IsOpen"})
                                if (auto v = u.bool_prop(r.o, f)) flags += std::format("{}={} ", f, *v ? "да" : "нет");
                            std::string up;   // все игровые bool (смещение ≥ 0x2a0), что сейчас подняты
                            for (const auto& [nm, pr] : u.props(s.cls))
                                if (pr.off >= 0x2a0 && u.fname(pr.type) == "BoolProperty")
                                    if (auto v = u.bool_prop(r.o, nm); v && *v && nm != "Opened") up += nm + " ";
                            if (!up.empty()) flags += "[true: " + up + "] ";
                            for (const char* comp : {"LootSpawnContainerComponent", "LootContainer", "Inventory", "InventoryComponent"})
                                if (auto co = u.prop(s.cls, comp)) {
                                    const uint64_t cc = P.u64(r.o + *co);
                                    if (!vh(cc)) continue;
                                    for (const char* arr : {"ResolvedLoot", "Loot", "Items", "ItemList", "SpawnedActors"})
                                        if (auto ao = u.prop(u.obj_class(cc), arr))
                                            flags += std::format("{}.{}#{} ", comp, arr, P.u32(cc + *ao + 8));
                                    break;
                                }
                        }
                        std::string meshes;
                        auto ms = u.actor_mesh_components(r.o);
                        for (size_t k = 0; k < ms.size() && k < 3; ++k) meshes += (k ? ", " : "") + mesh_info(S, ms[k]);
                        std::string ch;
                        for (size_t k = 0; k < chain.size() && k < 6; ++k) ch += (k ? " > " : "") + chain[k];
                        auto h = hpv.find(r.o);
                        out += std::format("{:5.1f}м (от центра {:.1f}м)  {}  [{}]\n", r.t / 100, r.perp / 100, cn,
                                           u.fname(P.u32(r.o + 0x18)));
                        out += "      " + why + "\n";
                        out += "      цепочка: " + ch + "\n";
                        out += std::format("      HP={}  флаги: {} слот={:#x}\n",
                                           h != hpv.end() ? std::format("{}/{}", h->second.first, h->second.second) : std::string("нет"),
                                           flags, s.flags);
                        out += std::format("      меши: [{}]  поз: [{:.0f}, {:.0f}, {:.0f}]\n", meshes, r.loc.x, r.loc.y, r.loc.z);
                    }
                    if (rows.empty()) out += "(ничего не найдено)\n";
                    out += "\nВ руках / экипировка (группа обводки 3 = красная):\n";
                    for (uint64_t e : equipment) {
                        std::string ms;
                        bool ours = false;
                        for (uint64_t m : u.actor_mesh_components(e)) {
                            ms += (ms.empty() ? "" : ", ") + mesh_info(S, m);
                            if (S.hl && S.hl->touched(m)) ours = true;
                        }
                        out += std::format("   {}: [{}]  обводили ли мы этот адрес: {}\n", u.class_name(e), ms, ours ? "да" : "нет");
                    }
                    write_utf8_file(exe_dir() + L"\\esp_dump.txt", out);
                    toast = std::format("F9: сохранено {} объектов в esp_dump.txt", std::min<size_t>(rows.size(), DUMP_MAX));
                }
                toast_t = now_s();
            }
            sn.toast = toast;
            sn.toast_t = toast_t;
            publish(snap);
            std::lock_guard lk(m_);
            tick_.ms = (now_s() - t0) * 1000;
            tick_.p1 = (t_p1 - t0) * 1000;
            tick_.p2 = (t_p2 - t_p1) * 1000;
            tick_.hl = (t_hl - t_p2) * 1000;
            tick_.snap = (now_s() - t_hl) * 1000;
            tick_.objects = n;
            tick_.changed = changed;
            tick_.classes = validated.size();
        } catch (const std::exception& e) {
            state(std::string("ошибка скана: ") + e.what());
        }
        const double spent = now_s() - t0;
        wait(std::max(0.05, opt_.tick_s - spent));
    }
    runlog.close();
    if (st && st->hl && st->u) {   // noclip: вернуть столкновения и ходьбу, пока хук игрового потока жив
        st->trainer.release_noclip(*st->u);
        for (auto& c : st->trainer.take_calls()) st->hl->call(c.obj, c.cls, c.fn, c.parms);
    }
    if (st) st->trainer.restore_all(st->proc);   // урон, скорость, разброс — как было
    if (st && st->hl) st->hl->stop(true);
}
