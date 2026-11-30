// Классификация объектов игры: что это, как подписать, каким цветом и иконкой.
// Перенос правил из Python-версии (проверены на живой игре).
#pragma once
#include "common.h"

namespace cls {

// ---- цвета дизайна (0xRRGGBB), палитра смыслов из макета «KLETKA ESP — новый дизайн» ----
constexpr uint32_t C_TEXT = 0xe7e9ef, C_TEXT2 = 0x9aa0ad, C_TEXT3 = 0x7d8291;
constexpr uint32_t C_THREAT = 0xff6b6f;   // враги, ловушки, машины
constexpr uint32_t C_ANIMAL = 0xff9a4d;   // крысы
constexpr uint32_t C_FRIEND = 0x6ee7a0;   // тиммейты
constexpr uint32_t C_OBJ = 0x5ccff2;      // лифт, щиток, двери
constexpr uint32_t C_GOLD = 0xf5c451;     // сейф, легендарное, ₽
constexpr uint32_t C_RARE = 0xb39cff;     // редкое
constexpr uint32_t C_MONU = 0xef86fb;     // монумент
constexpr uint32_t C_SEARCH = 0xffe066;   // искомый предмет
constexpr uint32_t C_UPGRADE = 0x36e3a8;  // апгрейд: такое с этажа уносить обязательно
constexpr uint32_t C_STEEL = 0xc9d3dc;    // ящики, шкафы, обычные предметы
constexpr uint32_t C_PANEL = 0x0b0c10;

enum class Icon : uint8_t { None, Hazard, Crate, Locker, Safe, Lever, Monument, Door, Elevator, Diamond, Search, Enemy, Friend, Upgrade };

// ---- предметы ----
std::string pretty_item_name(std::string_view id);       // ID_Canister_Big_C -> «канистра (бол.)»
const char* category_name(int category);                  // 1 -> «оружие», 0/? -> «разное»
const std::vector<std::string>& known_item_names();       // для меню «Виды предметов»
struct RarityInfo {
    const char* name;  // «редкий»
    uint32_t color;
    int stencil;       // группа обводки, -1 = по типу
};
const RarityInfo* rarity(std::string_view r);             // "Rare" / "Legendary" / "Common"
bool rare_or_better(std::string_view r);
int item_stencil(std::string_view rarity, int category);

// ---- контейнеры и объекты ----
struct ContStyle {
    std::string label;   // «ящик», «СЕЙФ»…
    std::string sub;     // подпись мелко (вид монумента)
    uint32_t color = C_STEEL;
    int stencil = 2;     // группа обводки, -1 = не обводить
    double maxd = 1e9;   // дальность показа, см (ящики/шкафы ограничивает дальность предметов)
    int prio = 2;        // 0 сейф, 1 важные объекты, 2 обычные
    bool big = false;
    Icon icon = Icon::Crate;
};
bool is_safe(std::string_view cls_name);
bool is_container(std::string_view cls_name, const std::vector<std::string>& chain);
ContStyle container_style(std::string_view cls_name);
std::string container_group(std::string_view cls_name);   // c_crate, c_locker, …

// ---- ловушки ----
bool is_trap_class(std::string_view cls_name, const std::vector<std::string>& chain);
std::string trap_label(std::string_view cls_name);
std::string trap_group(std::string_view label);           // t_mine, t_bear, …

// ---- враги ----
bool is_enemy_class(std::string_view cls_name, const std::vector<std::string>& chain);
std::string enemy_label(std::string_view cls_name);

// ---- шаблоны «уже не нужен» ----
inline bool is_monument(std::string_view cls_name) { return has(lower(cls_name), "monument"); }
// апгрейды лежат в /ElevatorCore/Equipment/Upgrades/: узнаём их и по имени определения
bool is_upgrade_item(std::string_view def_name);
// машина на новой локации: сама по себе опасность. Клеть лифта тоже «vehicle» — её исключаем
bool is_vehicle_class(std::string_view cls_name, const std::vector<std::string>& chain);

}  // namespace cls
