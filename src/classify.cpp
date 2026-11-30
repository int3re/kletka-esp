#include "classify.h"

#include <utility>

namespace cls {
namespace {

using Pair = std::pair<const char*, const char*>;

// порядок важен: сначала точное совпадение, потом подстрока — в этом порядке
const Pair ITEM_NAMES[] = {
    // апгрейды (идут первыми: подстрочный поиск не должен их перебить)
    {"Essence_Acid", "эссенция: кислота"}, {"Essence_Freeze", "эссенция: холод"},
    {"Essence_Burn", "эссенция: огонь"}, {"Essence_Shock", "эссенция: ток"}, {"Essence", "эссенция"},
    {"TapedeckCassette_Pressure", "кассета: давление"}, {"TapedeckCassette", "кассета"},
    {"UpgradeBattery", "батарея улучш."}, {"UpgradeManual", "мануал улучш."},
    {"HogweedSpore", "спора борщевика"},
    {"Flamethrower", "огнемёт"}, {"Boltspitter", "болтомёт"}, {"EyeRoller", "глазокрут"},
    {"Nailgun", "гвоздомёт"}, {"RepairKit", "ремкомплект"}, {"Lockpick", "отмычка"},
    {"Gigawrench", "гигаключ"}, {"Whip", "кнут"}, {"Canister_Big", "канистра (бол.)"},
    {"Canister_Small", "канистра (мал.)"}, {"Canister", "канистра"},
    {"Medkit", "аптечка"}, {"Battery", "батарея"}, {"Fuse", "предохранитель"},
    {"Key", "ключ"}, {"Ammo", "патроны"}, {"Grenade", "граната"},
    {"Wrench", "гаечный ключ"}, {"Vodka", "водка"}, {"SprayPaint", "баллончик"},
    {"Bandage", "бинт"}, {"Painkiller", "таблетки"}, {"Scrap", "хлам"},
    {"Crowbar", "монтировка"}, {"Flashlight", "фонарик"}, {"Rope", "верёвка"},
    {"Chifir", "чифир"}, {"Mop", "швабра"}, {"Shmauser", "шмайсер"},
    {"Molocannon", "молокопушка"}, {"Coggy", "когги"},
    {"MeatConcentrate", "мясной концентрат"}, {"FoodConcentrate", "концентрат"},
    {"Panaceator", "панацеатор"}, {"Cog", "шестерня"}, {"Bread", "хлеб"},
    {"Gruel", "баланда"}, {"BasketballBall", "мяч"}, {"Shank", "заточка"},
    {"MineBomb", "мина-бомба"}, {"MineGas", "газовая мина"}, {"MineFire", "огненная мина"},
    {"MineFreeze", "ледяная мина"}, {"MineElectric", "электрическая мина"}, {"Pipe", "труба"}, {"Knife", "нож"},
    {"Bottle", "бутылка"}, {"FlareGun", "ракетница"}, {"UpgradeBag", "сумка улучш."},
    {"HumanFlesh", "плоть"}, {"Soapun", "мыльня"}, {"Rake", "грабли"},
    {"Rat", "крыса"}, {"Molotov", "молотов"}, {"XRayMushroom", "рентген-гриб"},
    {"LiveBeer", "живое пиво"}, {"BloodPack", "пакет крови"}, {"CarePackage", "посылка"},
    {"Megaphone", "мегафон"}, {"GovnyakBox", "ящик говняка"}, {"Kalak", "калак"},
    // добавлено по списку определений из игры (--names ID_)
    {"Familiar_FlySucker", "кукла: мухосос"}, {"Ability_Dash", "рывок"}, {"Ability_Defense", "защита"},
    {"Ability_Fly", "полёт"}, {"Ability_God", "неуязвимость"},
    {"Fuel_Wasted", "отработка"}, {"UnknownBerry", "неизвестная ягода"}, {"Wolfberry", "волчья ягода"},
    {"PotatoTuber", "картофелина"}, {"Screechroot", "визгокорень"}, {"SlimeBall", "комок слизи"},
    {"Throwstick", "метательная палка"}, {"WorkStation", "верстак"}, {"Glowstick", "светлячок"},
    {"HumanArm", "рука"}, {"HumanLeg", "нога"}, {"Gigabooze", "гигабухло"},
    {"Rozochka", "розочка"}, {"Campfire", "костёр"}, {"Journal", "журнал"},
    {"Shotgun", "дробовик"}, {"Pistol", "пистолет"}, {"PotatoTuber", "картофелина"},
    {"Apple", "яблоко"}, {"Bed", "кровать"}, {"Rock", "камень"}, {"Tree", "дерево"},
};

// EInventoryItemCategory игры: None, Weapon, Tools, Resource, Ammo, Clothes, Building, Upgrade, CraftResource
const char* CATEGORY_NAMES[] = {"разное", "оружие", "инструмент", "ресурс",  "патроны",
                                "одежда", "стройка", "апгрейд",   "крафт"};
// группы обводки штатного пост-процесса PP_OutlineExtended:
//   3 = красный, 32 = жёлтый, 4 = розовый, 6..31 = зелёный, 1/2/5 = белый
const int STENCIL_BY_CATEGORY[] = {6, 32, 4, 6, 6, 6, 6, 32, 6};

const RarityInfo R_LEG{"легендарный", C_GOLD, 32};
const RarityInfo R_RARE{"редкий", C_RARE, 4};
const RarityInfo R_COMMON{"обычный", 0x9aa5b4, -1};

// ---- контейнеры ----
const char* CONTAINER_KEYWORDS[] = {"crate",     "chest",   "locker",  "safecase", "fridge",
                                    "freezer",   "container", "toolbox", "footlocker", "stash",
                                    "drawer",    "cabinet", "barrel",  "fusebox",  "monument"};
const char* CONTAINER_SKIP[] = {"decal", "particle", "vfx",  "sound", "spawnpoint", "definition",
                                "icon",  "widget",   "zone", "volume", "door",      "trash"};
// gameplay cue/ability/effect — только как ПРЕФИКС (подстрокой "ge_" ловился «fridGE_C»)
const char* CONTAINER_SKIP_PREFIX[] = {"gc_", "ga_", "ge_", "gcn_", "gcnl_"};
// по наследованию: лут при разрушении / открывается / монумент / дверь
const char* CONTAINER_BASES[] = {"B_DstrContainer_Base_C", "RoInteractableLocker", "B_Locker_Base_C",
                                 "B_InteractiveMonument_Base_C", "RoDoorBase"};
const char* CONTAINER_EXCLUDE[] = {"punchbag"};  // боксёрские груши — не показывать
const Pair CONTAINER_LABELS[] = {
    {"crate", "ящик"},          {"chest", "сундук"},    {"weaponshelf", "оружейная полка"},
    {"cl_prison", "шкаф"},      {"locker", "шкафчик"},  {"safecase", "сейф"},
    {"fridge", "холодильник"},  {"freezer", "морозилка"}, {"barrel", "бочка"},
    {"toolbox", "ящик с инстр."}, {"drawer", "тумба"},  {"cabinet", "шкаф"},
    {"deadprisoner", "труп (лут)"}, {"porkmeat", "туша (лут)"},
};
const char* SAFE_KEYWORDS[] = {"safecase", "safebox", "vault", "strongbox", "lockbox"};
const Pair MONUMENT_LABELS[] = {{"perksreroll", "смена перков"}, {"randombuff", "случайный бафф"},
                                {"revive", "воскрешение"},       {"sacrafice", "жертва"},
                                {"sacrifice", "жертва"}};

// ---- ловушки ----
const char* TRAP_TOKENS[] = {"tripwire", "beartrap", "claymore", "landmine", "spiketrap",
                             "lasertrap", "vacuummine", "turrettrap", "trap", "barbedwire"};
const char* TRAP_IGNORE[] = {"GC_", "Explosion", "Collectable", "Instance_Spawn", "Spawner",
                             "DataAsset", "Definition", "Equippable", "WeaponInstance", "Ghost",
                             "NavArea", "Spawn_"};
const char* TRAP_ABSTRACT[] = {"LeTrapBase", "RoTrapBase", "B_Mine_C"};
// конкретные типы — раньше общих (первые 7 проверяются до разбора мин)
const Pair TRAP_LABELS[] = {
    {"Tripwire_Explosive", "растяжка со взрывчаткой"}, {"BearTrap", "капкан"},
    {"Tripwire", "растяжка"},          {"VacuumMine", "вакуумная мина"},
    {"TurretTrap", "турель-ловушка"},  {"DeadHand", "мёртвая рука (граната)"},
    {"BarbedWire", "колючая проволока"},
    {"Claymore", "клеймор"},           {"Spike", "шипы"},
    {"Laser", "лазер"},                {"Freezer", "морозилка-ловушка"},
    {"Napalm", "напалм"},              {"Barnacle", "барнакл (хватает с потолка)"},
    {"BeesSwarm", "пчелиный рой"},     {"InsectSwarm", "рой насекомых"},
    {"FliesSwarm", "рой механических мух"}, {"PipeSteam", "пар из трубы"},
    {"Slime_Magnetic", "магнитная слизь"}, {"Slime", "слизь"},
    {"Tornado_Sand", "песчаный смерч"}, {"Tornado_Spores", "споровый смерч"}, {"Tornado", "смерч"},
    {"Sands", "пески"},                {"Mud", "грязь"},
    {"VehicleObstacle", "препятствие для машины"},
    {"Trap", "ловушка"},
};
const Pair MINE_TYPES[] = {{"explosive", "взрывная"}, {"gas", "газовая"},  {"fire", "огненная"},
                           {"napalm", "напалм"},      {"freeze", "ледяная"}, {"ice", "ледяная"},
                           {"electric", "электрическая"}, {"shock", "электрическая"},
                           {"poison", "ядовитая"},    {"acid", "кислотная"}, {"smoke", "дымовая"},
                           {"flash", "светошумовая"}, {"stun", "оглушающая"}};

// ---- враги ----
const char* ENEMY_HINTS[] = {"bot_", "enemy", "creature", "monster", "zombie", "mutant", "boss"};
const char* ENEMY_SKIP[] = {"hero", "player", "spectator", "corpse", "familiar", "puppet", "pet_"};
const Pair ENEMY_LABELS[] = {
    {"worm_meat", "мясной червь"}, {"worm", "червь"},       {"livingslime", "живая слизь"},
    {"bombardiro", "бомбардир"},   {"livingcone", "живой конус"}, {"gretchin", "гретчин"},
    {"inmate", "зэк"},             {"fakesoul", "фальшивая душа"}, {"warden", "надзиратель"},
    {"crawler", "ползун"},         {"explosive", "взрывной"}, {"spider", "паук"},
    {"rat", "крыса"},              {"dog", "пёс"},           {"boss", "босс"},
    {"guard", "охранник"},         {"bighead", "большеголовый"}, {"human", "человек"},
    {"prisoner", "заключённый"},   {"zombie", "зомби"},
};

template <class Arr>
bool any_in(std::string_view s, const Arr& arr) {
    for (const char* k : arr)
        if (has(s, k)) return true;
    return false;
}

bool chain_has(const std::vector<std::string>& chain, std::string_view n, size_t from = 0) {
    for (size_t i = from; i < chain.size(); ++i)
        if (chain[i] == n) return true;
    return false;
}

bool chain_sub(const std::vector<std::string>& chain, std::string_view sub) {
    for (const auto& c : chain)
        if (has(c, sub)) return true;
    return false;
}

std::vector<std::string> tokens(std::string_view cls_name) {
    std::string s(cls_name);
    if (s.starts_with("B_")) s = s.substr(2);
    if (s.ends_with("_C")) s.resize(s.size() - 2);
    return split(lower(s), '_');
}

std::string clean_class(std::string_view cls_name, std::initializer_list<const char*> junk) {
    std::string s(cls_name);
    for (const char* j : junk) s = replace_all(s, j, "");
    return strip(replace_all(s, "_", " "));
}

}  // namespace

// ================= предметы =================
std::string pretty_item_name(std::string_view id) {
    std::string s(id);
    if (s.starts_with("ID_")) s = s.substr(3);
    if (s.ends_with("_C")) s.resize(s.size() - 2);
    const std::string ls = lower(s);
    for (const auto& [k, ru] : ITEM_NAMES)
        if (lower(k) == ls) return ru;
    // Короткие ключи (до 4 букв) — только целыми словами между «_»: иначе «Rat» ловит
    // «concentRATe», а «Rock» — «RocketLauncher». Длинные ключи точны и подстрокой.
    std::vector<std::string> toks;
    for (size_t a = 0; a <= ls.size();) {
        size_t b = ls.find('_', a);
        if (b == std::string::npos) b = ls.size();
        toks.push_back(ls.substr(a, b - a));
        a = b + 1;
    }
    auto words = [&](const std::string& key) {
        std::vector<std::string> kt;
        for (size_t a = 0; a <= key.size();) {
            size_t b = key.find('_', a);
            if (b == std::string::npos) b = key.size();
            kt.push_back(key.substr(a, b - a));
            a = b + 1;
        }
        for (size_t j = 0; j + kt.size() <= toks.size(); ++j)
            if (std::equal(kt.begin(), kt.end(), toks.begin() + j)) return true;
        return false;
    };
    for (const auto& [k, ru] : ITEM_NAMES) {
        const std::string lk = lower(k);
        if (lk.size() <= 4 ? words(lk) : has(ls, lk)) return ru;
    }
    return replace_all(s, "_", " ");
}

// всё из папки апгрейдов игры: эссенции, кассеты, сумка/батарея улучшений, мануалы,
// шестерёнка, ремкомплект, рентген-гриб, спора борщевика, панацеатор
bool is_upgrade_item(std::string_view def_name) {
    // «ability_» с подчёркиванием: ID_AbilityGrenade_C — обычная граната, а не апгрейд
    static const char* const KEYS[] = {"upgrade",      "essence",      "cassette",  "repairkit",
                                       "cog_",         "xraymushroom", "hogweedspore", "panaceator",
                                       "ability_",     "familiar"};
    const std::string l = lower(def_name);
    for (const char* k : KEYS)
        if (has(l, k)) return true;
    return false;
}

const char* category_name(int c) { return (c >= 1 && c <= 8) ? CATEGORY_NAMES[c] : CATEGORY_NAMES[0]; }

const std::vector<std::string>& known_item_names() {
    static std::vector<std::string> v = [] {
        std::vector<std::string> r;
        for (const auto& [k, ru] : ITEM_NAMES)
            if (std::find(r.begin(), r.end(), ru) == r.end()) r.emplace_back(ru);
        return r;
    }();
    return v;
}

const RarityInfo* rarity(std::string_view r) {
    if (r == "Legendary") return &R_LEG;
    if (r == "Rare") return &R_RARE;
    if (r == "Common") return &R_COMMON;
    return nullptr;
}

bool rare_or_better(std::string_view r) { return r == "Rare" || r == "Legendary"; }

int item_stencil(std::string_view r, int category) {
    if (const RarityInfo* ri = rarity(r); ri && ri->stencil >= 0) return ri->stencil;
    return (category >= 1 && category <= 8) ? STENCIL_BY_CATEGORY[category] : 6;
}

// Машина на новой локации: сама по себе опасность.
// Клеть лифта в игре тоже наследник «vehicle» — её и всё служебное исключаем.
bool is_vehicle_class(std::string_view cn, const std::vector<std::string>& chain) {
    static const char* const VETO[] = {"elevator", "cage", "upgrade", "slot", "data", "mesh",
                                       "component", "anim", "widget", "sound", "obstacle"};
    static const char* const YES[] = {"vehicle", "car_", "_car", "truck", "forklift", "trolley"};
    auto look = [](const std::string& s, int& yes) {
        const std::string l = lower(s);
        for (const char* v : VETO)
            if (has(l, v)) return false;   // запрет сильнее совпадения
        for (const char* k : YES)
            if (has(l, k)) yes = 1;
        return true;
    };
    int yes = 0;
    if (!look(std::string(cn), yes)) return false;
    for (const auto& c : chain)
        if (!look(c, yes)) return false;
    return yes && std::find(chain.begin(), chain.end(), "Actor") != chain.end();
}

// ================= контейнеры =================
bool is_safe(std::string_view cn) {
    const std::string l = lower(cn);
    return any_in(l, SAFE_KEYWORDS) && !has(l, "zone");
}

bool is_container(std::string_view cn, const std::vector<std::string>& chain) {
    const std::string l = lower(cn);
    for (const char* p : CONTAINER_SKIP_PREFIX)
        if (l.starts_with(p)) return false;
    if (any_in(l, CONTAINER_EXCLUDE)) return false;
    for (const char* b : CONTAINER_BASES)
        if (chain_has(chain, b, 1)) return true;
    return any_in(l, CONTAINER_KEYWORDS) && !any_in(l, CONTAINER_SKIP);
}

ContStyle container_style(std::string_view cn) {
    const std::string l = lower(cn);
    ContStyle st;
    if (is_safe(cn)) {
        st.label = "сейф"; st.color = C_GOLD; st.stencil = 32; st.maxd = 1e9; st.prio = 0;
        st.big = true; st.icon = Icon::Safe;
        return st;
    }
    if (has(l, "fusebox")) {
        const bool lever = has(l, "lever");
        st.label = lever ? "рычаг щитка" : "электрощиток"; st.color = C_OBJ; st.stencil = 5;
        st.maxd = 15000; st.prio = 1; st.big = !lever; st.icon = Icon::Lever;
        return st;
    }
    if (has(l, "monument")) {
        st.label = "монумент"; st.color = C_MONU; st.stencil = 32; st.maxd = 1e9; st.prio = 1;
        st.big = true; st.icon = Icon::Monument;
        for (const auto& [k, ru] : MONUMENT_LABELS)
            if (has(l, k)) { st.sub = ru; break; }
        return st;
    }
    if (has(l, "door") || has(l, "brokenwall")) {
        st.label = "запертая дверь"; st.color = C_OBJ; st.stencil = -1;  // у игры своя подсветка
        st.maxd = 3000; st.prio = 1; st.icon = Icon::Door;
        return st;
    }
    for (const auto& [k, ru] : CONTAINER_LABELS)
        if (has(l, k)) {
            st.label = ru;
            st.icon = (has(l, "locker") || has(l, "cabinet") || has(l, "cl_prison") || has(l, "fridge") ||
                       has(l, "freezer") || has(l, "weaponshelf") || has(l, "drawer"))
                          ? Icon::Locker : Icon::Crate;
            return st;
        }
    // незнакомый класс (нашёлся по наследованию) — показываем его имя: «B_Box_01_C» -> «Box 01»
    st.label = clean_class(cn, {"B_", "_C"});
    if (st.label.empty()) st.label = "контейнер";
    return st;
}

std::string container_group(std::string_view cn) {
    const std::string l = lower(cn);
    if (any_in(l, SAFE_KEYWORDS)) return "c_safe";
    if (has(l, "fusebox")) return "c_fuse";
    if (has(l, "monument")) return "c_monument";
    if (has(l, "door") || has(l, "brokenwall")) return "c_door";
    if (has(l, "fridge") || has(l, "freezer")) return "c_fridge";
    if (has(l, "weaponshelf")) return "c_shelf";
    if (has(l, "deadprisoner") || has(l, "porkmeat") || has(l, "corpse")) return "c_corpse";
    for (const char* k : {"crate", "chest", "toolbox", "barrel", "box"})
        if (has(l, k)) return "c_crate";
    for (const char* k : {"locker", "cabinet", "b_cl_", "drawer", "stash"})
        if (has(l, k)) return "c_locker";
    return "c_other";  // B_DstrContainer_Base_C (лестницы) и прочее
}

// ================= ловушки =================
bool is_trap_class(std::string_view cn, const std::vector<std::string>& chain) {
    const std::string lcn = lower(cn);
    for (const char* j : TRAP_IGNORE)
        if (has(lcn, lower(j))) return false;
    for (const char* a : TRAP_ABSTRACT)
        if (cn == a) return false;
    if (cn.ends_with("_Base_C")) return false;  // базовые классы-шаблоны
    if (!chain_has(chain, "Actor") || chain_sub(chain, "Collectable")) return false;
    if (chain_has(chain, "RoTrapBase") || chain_has(chain, "LeTrapBase")) return true;
    for (const auto& t : tokens(cn))
        for (const char* k : TRAP_TOKENS)
            if (t == k) return true;
    return false;
}

std::string trap_label(std::string_view cn) {
    const std::string l = lower(cn);
    for (size_t i = 0; i < 7; ++i)
        if (has(l, lower(TRAP_LABELS[i].first))) return TRAP_LABELS[i].second;
    const auto tok = tokens(cn);
    auto it = std::find(tok.begin(), tok.end(), "mine");
    if (it != tok.end()) {
        std::vector<std::string> rest;
        for (auto j = it + 1; j != tok.end(); ++j)
            if (*j != "base") rest.push_back(*j);
        if (rest.empty()) return "мина";
        for (const auto& [k, ru] : MINE_TYPES)
            if (has(rest[0], k)) return std::string("мина ") + ru;
        std::string r = "мина (";
        for (size_t k = 0; k < rest.size(); ++k) r += (k ? " " : "") + rest[k];
        return r + ")";
    }
    for (size_t i = 7; i < std::size(TRAP_LABELS); ++i)
        if (has(l, lower(TRAP_LABELS[i].first))) return TRAP_LABELS[i].second;
    return "ловушка";
}

std::string trap_group(std::string_view label) {
    if (has(label, "слизь")) return "t_slime";   // её раскидано десятками — своя группа, чтобы гасить отдельно
    if (has(label, "мина")) return "t_mine";
    if (label == "пески" || label == "грязь" || label == "препятствие для машины") return "t_road";
    if (label.starts_with("капкан")) return "t_bear";
    if (label.starts_with("растяжка")) return "t_wire";
    if (has(label, "турел")) return "t_turret";
    return "t_other";
}

// ================= враги =================
bool is_enemy_class(std::string_view cn_, const std::vector<std::string>& chain) {
    const std::string cn = lower(cn_);
    const bool worm = chain_sub(chain, "Worm") && !has(cn, "bodychain");
    const bool hint = any_in(cn, ENEMY_HINTS) || worm || chain_has(chain, "B_Bot_Base_C") ||
                      chain_has(chain, "B_Animal_Base_C");
    if (!hint || any_in(cn, ENEMY_SKIP)) return false;
    if (!chain_has(chain, "Pawn") && !worm) return false;
    // Клеть (лифт) — колёсный транспорт; «Elevator» в имени само по себе не признак лифта
    for (const auto& c : chain)
        if (has(c, "Vehicle") || has(c, "Familiar") || has(c, "Puppet")) return false;
    return true;
}

std::string enemy_label(std::string_view cn) {
    const std::string l = lower(cn);
    std::vector<std::string> parts;
    for (const auto& [k, ru] : ENEMY_LABELS) {
        if (!has(l, k)) continue;
        bool dup = false;
        for (const auto& p : parts)
            if (has(p, ru)) dup = true;  // «мясной червь», не «… червь»
        if (!dup) parts.emplace_back(ru);
        if (parts.size() == 2) break;
    }
    if (!parts.empty()) return parts.size() == 1 ? parts[0] : parts[0] + " " + parts[1];
    std::string s = clean_class(cn, {"B_Bot_", "B_Enemy_", "B_", "_C"});
    return s.empty() ? "враг" : s;
}

}  // namespace cls
