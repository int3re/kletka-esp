// UE 5.7 reflection для KLETKA: сами находим глобалы движка (GNames, GUObjectArray)
// структурным поиском и читаем его же таблицы — без хардкода адресов (ASLR).
// Только чтение памяти. Объект UE используется ОДНИМ потоком (сканером).
#pragma once
#include "memory.h"
#include "snapshot.h"

#include <memory>
#include <optional>
#include <unordered_map>

namespace ue {

constexpr uint32_t NPC = 65536;            // объектов в чанке GUObjectArray
constexpr uint32_t ITEM = 24;              // FUObjectItem: +4 флаги, +8 Object, +16 серийный
constexpr uint32_t BLOCKSZ = 0x20000;      // блок FName-пула
constexpr uint32_t AACTOR_ROOT = 0x1b8;    // AActor::RootComponent (запасной)
constexpr uint32_t SCENE_RELLOC = 0x148;   // USceneComponent::RelativeLocation (запасной)
constexpr uint32_t CAM_POV_LOC = 0x10, CAM_POV_ROT = 0x28, CAM_POV_FOV = 0x40;
constexpr uint32_t CDO_OFF = 0x110;        // UClass::ClassDefaultObject
constexpr uint32_t TRANSFORM_SIZE = 96, T_TRANS = 0x20, T_SCALE = 0x40;
constexpr uint32_t FLAG_GARBAGE = 1u << 21, FLAG_UNREACHABLE = 1u << 28;
constexpr uint32_t DEAD_FLAGS = FLAG_GARBAGE | FLAG_UNREACHABLE;

struct Prop {
    uint32_t off = 0;
    uint32_t type = 0;    // FName-индекс типа свойства (ObjectProperty, BoolProperty…)
    uint64_t node = 0;    // FProperty*
};
// хеш по string_view: искать можно прямо по литералу, без временной std::string на каждый поиск
struct SvHash {
    using is_transparent = void;
    size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
};
using PropMap = std::unordered_map<std::string, Prop, SvHash, std::equal_to<>>;

enum class Kind : uint8_t { Pending, None, PC, Elevator, Equip, FloorNum, Hp, Trap, Item, Container, Rarity, Recoil, HeroSet, Quest, Attack, Combat, WorldSet, Interact, Fire, CreatureSet, Jump, CamSwitch, CamMode };

struct ClassData {
    uint32_t name_idx = 0;
    uint64_t super = 0;
    std::string name;
    std::vector<std::string> chain;   // [сам класс, предок, … , Object]
    bool complete = false;            // цепочка дошла до Object
    std::shared_ptr<PropMap> props;   // все свойства по цепочке (лениво)
    std::vector<uint32_t> obj_props;  // смещения ObjectProperty (для поиска мешей)
    Kind kind = Kind::Pending;
    std::optional<bool> enemy;
    std::unordered_map<std::string, std::pair<uint32_t, uint8_t>, SvHash, std::equal_to<>> bools;   // имя -> (смещение байта, маска); маска 0 = нет
    std::optional<std::pair<uint32_t, uint32_t>> skel;                     // (массив костей, ComponentToWorld)
    bool chain_has(std::string_view n) const;
    bool chain_sub(std::string_view n) const;
};

struct ItemInfo {
    std::string def_name;   // ID_Lockpick_C
    int category = 0;
    int cost = 0;
    bool upgrade = false;   // апгрейд (EInventoryItemCategory::Upgrade или фрагмент апгрейда)
};

struct Cam {
    V3 loc, rot;   // rot: pitch, yaw, roll (градусы)
    float fov = 90;
};

class UE {
public:
    explicit UE(Process& p) : p_(p) {}
    Process& proc() { return p_; }

    // поиск глобалов движка; бросает std::runtime_error с понятным текстом
    void resolve();
    uint64_t guobj() const { return guobj_; }
    bool gnames_fast() const { return gnames_fast_; }   // GNames найден быстрым путём (по модулю)

    // ---- FName / строки ----
    const std::string& fname(uint32_t idx);
    std::string obj_name(uint64_t o) { return fname(p_.u32(o + 0x18)); }
    std::string read_fstring(uint64_t addr, uint32_t max = 256);

    // ---- классы ----
    uint64_t obj_class(uint64_t o) {
        const uint64_t c = p_.u64(o + 0x10);
        return vh(c) ? c : 0;
    }
    // данные класса; validate=true сверяет подпись (имя, предок) и сбрасывает устаревшее
    ClassData* cls(uint64_t c, bool validate = false);
    std::string class_name(uint64_t o);
    const PropMap& props(uint64_t c);
    std::optional<uint32_t> prop(uint64_t c, std::string_view name);
    bool is_enemy_class(uint64_t c);

    // ---- таблица объектов ----
    struct SlotRaw {
        uint32_t flags;
        uint64_t obj;
        uint64_t extra;
    };
    bool read_table(std::vector<SlotRaw>& out);   // весь GUObjectArray пачками по чанку
    uint64_t slot_addr(uint64_t obj);
    bool object_alive(uint64_t obj);

    // ---- свойства-флаги ----
    std::optional<bool> bool_prop(uint64_t obj, std::string_view name);
    BoolRecipe bool_recipe(uint64_t obj, std::string_view name);

    // ---- актёры ----
    std::pair<uint64_t, uint32_t> root_recipe(uint64_t actor);
    std::optional<V3> read_loc(uint64_t rc, uint32_t rel);
    std::optional<V3> actor_location(uint64_t actor);
    std::vector<uint64_t> actor_mesh_components(uint64_t actor);
    uint64_t world_of(uint64_t actor);
    std::optional<int> team_of(uint64_t actor);
    bool has_controller(uint64_t pawn);
    // контроллер этого компьютера: Player — LocalPlayer. У хоста есть и контроллеры друзей,
    // их Player — сетевое соединение; их персонажи не наши
    bool is_local_pc(uint64_t pc);
    uint64_t health_component_set(uint64_t pawn);
    std::string player_name(uint64_t player_state);

    // ---- предметы ----
    std::optional<ItemInfo> world_item_info(uint64_t actor, uint64_t* mesh_out);
    std::unordered_map<std::string, std::string> rarity_from(const std::vector<uint64_t>& assets);

    // ---- скелет ----
    uint64_t pawn_mesh(uint64_t pawn);
    std::shared_ptr<const SkelLayout> skel_layout(uint64_t mesh);

    // ---- функции движка (для обводки) ----
    uint64_t find_uclass(const std::vector<SlotRaw>& table, const std::string& name);
    uint64_t find_ufunction(uint64_t cls, const std::string& name);
    std::vector<std::pair<int, uint64_t>> find_process_event(uint64_t sample_obj);
    // смещение параметра UFunction по имени (props() не годится: отсекает смещение 0)
    std::optional<uint32_t> func_param(uint64_t fn, const std::string& name);

    // ---- камера ----
    uint64_t camera_base(uint64_t pc);

private:
    using ModRegions = std::vector<std::pair<uint64_t, std::vector<uint8_t>>>;
    bool resolve_gnames_fast(const ModRegions& mod);
    void resolve_gnames(const ModRegions& mod);
    void resolve_guobj(const ModRegions& mod);
    std::optional<std::pair<uint32_t, uint32_t>> skel_offsets(uint64_t mesh);
    std::shared_ptr<const SkelLayout> skel_asset_map(uint64_t sk, uint32_t nbones);

    Process& p_;
    uint64_t gnames_ = 0, blocks_ = 0, guobj_ = 0;
    bool gnames_fast_ = false;
    std::unordered_map<uint32_t, uint64_t> block_cache_;
    std::unordered_map<uint32_t, std::string> names_;
    std::unordered_map<uint64_t, ClassData> classes_;
    struct ItemDefEntry {
        uint32_t sig = 0;
        ItemInfo info;
    };
    std::unordered_map<uint64_t, ItemDefEntry> itemdefs_;
    struct SkAssetEntry {
        uint32_t sig = 0;
        std::shared_ptr<const SkelLayout> lay;
    };
    std::unordered_map<uint64_t, SkAssetEntry> skassets_;   // ключ: ассет ^ (nbones << 48)
};

// чтение для отрисовки (без рефлексии, поток-безопасно): кости по раскладке
bool read_bones(const Process& p, uint64_t mesh, const SkelLayout& lay, std::vector<V3>& out);
bool read_camera(const Process& p, uint64_t base, Cam& out);

}  // namespace ue
