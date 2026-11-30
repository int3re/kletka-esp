#include "settings.h"

#include <cstdio>

using nlohmann::json;

const Group CONT_GROUPS[10] = {
    {"c_crate", "Ящики", "разбиваются, лут выпадает"},
    {"c_locker", "Шкафы и шкафчики", "открытые скрываются сами"},
    {"c_fridge", "Холодильники", ""},
    {"c_shelf", "Оружейные полки", ""},
    {"c_safe", "Сейфы", "стрелка, если не в кадре"},
    {"c_fuse", "Электрощитки и рычаги", ""},
    {"c_monument", "Монументы", "использованные скрываются"},
    {"c_door", "Запертые двери", "отпертые не показываются"},
    {"c_corpse", "Трупы и туши", "с лутом"},
    {"c_other", "Прочее разрушаемое", "лестницы и т. п."},
};
const Group TRAP_GROUPS[8] = {
    {"t_vehicle", "Машины", "враждебные, ездят сами"},
    {"t_road", "Пески и грязь", "машина в них вязнет"},
    {"t_mine", "Мины", ""},
    {"t_bear", "Капканы", ""},
    {"t_wire", "Растяжки", ""},
    {"t_turret", "Турели", ""},
    {"t_slime", "Слизь", "её раскидано десятками"},
    {"t_other", "Прочие ловушки", "рои, пар, шипы, барнаклы"},
};
const char* const ITEM_CATS[9] = {"оружие", "инструмент", "ресурс",  "патроны", "одежда",
                                  "стройка", "апгрейд",   "крафт",   "разное"};
const char* const PALETTES[3] = {"стандартные", "яркие", "приглушённые"};
const char* const PRESET_NAMES[4] = {"Всё", "Лут", "Безопасность", "Минимум"};
const char* const CHAOS_NAMES[CHAOS_N] = {"Гном", "Великан", "Каток", "Луна", "Бенни Хилл", "Бег ×3", "Слоу-мо", "Пьяный"};

bool host_only(std::string_view key) {
    static constexpr std::string_view K[] = {"godmode",  "nobreak", "infammo",  "onehit",      "nofall",     "flashlight",
                                             "vampire",  "hedgehog", "kick",    "boom",        "dmg_mult",   "weight_mult",
                                             "luck_mult", "defuse_mult", "reach", "cage_fuel", "cage_fix",   "cage_speed",
                                             "cage_scan", "veh_power", "car_noclip", "inv_size"};
    return std::find(std::begin(K), std::end(K), key) != std::end(K);
}

int chaos_pick(int seed, long long minute) {
    auto raw = [&](long long m) {   // splitmix64 от номера минуты и зерна
        uint64_t x = uint64_t(m) * 0x9E3779B97F4A7C15ull ^ (uint64_t(uint32_t(seed)) + 1) * 0xBF58476D1CE4E5B9ull;
        x ^= x >> 31;
        x *= 0x94D049BB133111EBull;
        x ^= x >> 29;
        return int(x % CHAOS_N);
    };
    const int k = raw(minute);
    return k == raw(minute - 1) ? (k + 1) % CHAOS_N : k;   // два раза подряд одно и то же — скучно
}

std::string dist_text(int step) {
    const double d = ITEM_DIST_STEPS[std::clamp(step, 0, 3)];
    return d >= 1e8 ? std::string("без огр.") : std::format("{} м", int(d / 100));
}

const BindAction BIND_ACTIONS[] = {
    {"map", "План этажа", VK_F1},
    {"items", "Предметы", VK_F2},
    {"players", "Тиммейты", VK_F3},
    {"dist_step", "Дальность предметов", VK_F4},
    {"traps", "Ловушки", VK_F5},
    {"skeleton", "Скелеты", VK_F6},
    {"enemies", "Враги", VK_F7},
    {"hud", "Панель HUD", VK_F8},
    {"dump", "Сохранить то, что под прицелом", VK_F9},
    {"waypoint", "Поставить метку", VK_F11},
    {"tp_lift", "Телепорт к лифту", 0},
    {"godmode", "Бессмертие", 0},
    {"nofall", "Без урона от падения", 0},
    {"noslow", "Без замедлений", 0},
    {"noclip", "Полёт сквозь стены", 0},
    {"car_noclip", "Машина сквозь стены", 0},
    {"tp_look", "Телепорт куда смотришь", 0},
    {"novfx", "Без экранных эффектов", 0},
    {"flashlight", "Вечный фонарик", 0},
    {"nospread", "Без разброса", 0},
    {"norecoil", "Без отдачи", 0},
    {"infammo", "Бесконечные патроны", 0},
    {"noheat", "Без перегрева", 0},
    {"onehit", "Один удар", 0},
    {"fastpunch", "Быстрые удары", 0},
    {"nobreak", "Вещи не ломаются", 0},
    {"radar", "Мини-радар", 0},
    {"autoloot", "Автоподбор", 0},
    {"chaos", "Режим хаоса", 0},
    {"chaos_roll", "Мне повезёт", 0},
    {"crumbs", "Хлебные крошки", 0},
    {"drunk", "Пьяная камера", 0},
    {"third", "Вид от третьего лица", 0},
};
const int BIND_ACTIONS_N = int(std::size(BIND_ACTIONS));

Settings::Settings() {
    j = json{
        {"players", true}, {"enemies", true}, {"animals", true}, {"skeleton", true},
        {"traps", true},   {"outline", true}, {"items", true},   {"rare_only", false},
        {"hud", true},     {"stats", true},   {"dist_step", 1},
        {"hidden_kinds", json::array({"мяч"})},   // по просьбе: мячи не показывать
        {"arrows", true},  {"arrow_enemies", true},
        {"radar", true},   {"radar_range", 1}, {"radar_loot", false},
        {"alert", true},   {"alert_dist", 1},
        {"search", ""},    {"route", false},   {"elevator", true},
        {"items_closed", false},   // предметы внутри закрытых шкафов — по умолчанию не показывать
        {"autoloot", false}, {"autoloot_kind", "бутылка"},   // автоподбор: жмём клавишу взаимодействия
        {"upgrades", true},  {"checklist", true},   // апгрейды и монументы: их нельзя пропустить
        {"godmode", false},  {"nobreak", false},    // тренер: только своему персонажу и своим вещам
        {"nospread", false}, {"infammo", false},    // своё оружие: без разброса и с патронами
        {"noheat", false},                          // своё оружие не клинит от нагрева
        {"noslow", false},                          // своего персонажа ничто не замедляет
        {"novfx", false},                           // без экранных эффектов (опьянение, тряска, виньетка…)
        {"nofall", false}, {"noclip", false},       // без урона от падения; полёт сквозь стены (свой персонаж)
        {"clip_speed", 1}, {"clip_boost", 1}, {"clip_look", true},   // noclip: 12 м/с, Shift ×3, вверх-вниз взглядом
        {"car_noclip", false},                      // машина за рулём летает сквозь стены
        {"norecoil", false}, {"flashlight", false}, // свой ввод — без отдачи; свой фонарик
        {"fastpunch", false},  {"onehit", false},                       // быстрые удары: обрыв доигрывания замаха
        {"accent", 0},       {"accent_out", true},  // цвет акцента меню; он же у радара, HUD и курсора
        {"spread_labels", true},                    // разводить соседние подписи
        {"card_full", 1},    {"veh_alert", 1},      // полная карточка до 25 м; «машина рядом» с 13 м
        {"reach", 0},        {"weight_mult", 0},    // дальность взаимодействия, грузоподъёмность
        {"luck_mult", 0},    {"defuse_mult", 0},    // удача, обезвреживание ловушек
        {"cage_fuel", false}, {"cage_fix", false},  // лифт: топливо не тратится, не ломается
        {"cage_speed", 0},   {"cage_scan", 0},      // лифт: скорость и сканер
        {"veh_power", 0},    {"inv_size", 0},       // машина и размер инвентаря
        {"trap_dist", 1},    {"enemy_dist", 1},     // дальность ловушек 60 м, врагов 120 м
        {"far_names", true},                        // подписывать и дальние предметы при «без огр.»
        {"cont_inside", true}, {"boss_bar", true},  // что внутри закрытых шкафов; полоска босса
        {"autoloot_kinds", json::array({"бутылка"})},   // что подбирать (несколько видов)
        {"magnet_r", 1},                            // радиус автоподбора 10 м (свой хост)
        {"autoopen", false},                        // открывать шкафы вплотную
        {"dmg_mult", 0},     {"speed_mult", 0}, {"jump_mult", 0},
        {"binds", json::object()},
        {"summary", true}, {"font_step", 1},   {"palette", 0},  {"autohide", true},
        {"runlog", true},  {"preset", ""},
        {"menu_x", 0},     {"menu_y", 0},   // сдвиг окна меню от центра экрана (перетаскивание), px
        {"menu_anim", true}, {"menu_anim_speed", 1},   // анимации меню и их скорость (плавнее / обычно / быстрее)
        {"body_scale", 3}, {"gravity", 0},  {"anim_rate", 2},   // веселье: размер ×1, гравитация, анимации ×1
        {"ceiling", false}, {"ice", false},                       // потолочник, каток
        {"vampire", false}, {"hedgehog", false}, {"kick", false}, {"boom", false},   // драка
        {"drunk", false},  {"chaos", false}, {"chaos_seed", 0},   // пьяная камера, режим хаоса
        {"crumbs", false}, {"crumb_len", 1}, {"deaths", true},    // хлебные крошки (300 м), метки смерти
        {"third", false},  {"fov", 0},                            // вид от третьего лица, поле зрения
        {"client_mode", false},                                   // тренер и когда хостит друг (только свой персонаж)
        {"cfg_ver", 2},    // 2 — ползунки с более мелкими шагами (старые номера шагов переводятся в merge)
    };
    for (const auto& g : CONT_GROUPS) j[g.key] = std::string_view(g.key) != "c_other";  // лестницы — нет
    for (const auto& g : TRAP_GROUPS) j[g.key] = std::string_view(g.key) != "t_slime";   // слизи слишком много
    for (const char* c : ITEM_CATS) j[std::string("cat:") + c] = true;
    for (const auto& a : BIND_ACTIONS)
        if (a.def_vk) j["binds"][a.id] = a.def_vk;
}

bool Settings::b(const char* k) const {
    auto it = j.find(k);
    return it != j.end() && it->is_boolean() ? it->get<bool>() : true;
}
int Settings::i(const char* k) const {
    auto it = j.find(k);
    return it != j.end() && it->is_number_integer() ? it->get<int>() : 0;
}
std::string Settings::s(const char* k) const {
    auto it = j.find(k);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool Settings::kind_hidden(const std::string& label) const {
    const auto& hk = j["hidden_kinds"];
    for (const auto& v : hk)
        if (v.is_string() && v.get_ref<const std::string&>() == label) return true;
    return false;
}

void Settings::toggle_kind(const std::string& label) {
    ++rev;
    auto& hk = j["hidden_kinds"];
    for (auto it = hk.begin(); it != hk.end(); ++it)
        if (it->is_string() && it->get_ref<const std::string&>() == label) {
            hk.erase(it);
            return;
        }
    hk.push_back(label);
}

static bool same_type(const json& a, const json& b) {
    if (a.is_boolean() || b.is_boolean()) return a.is_boolean() && b.is_boolean();
    if (a.is_number_integer() || b.is_number_integer()) return a.is_number_integer() && b.is_number_integer();
    return a.type() == b.type();
}

bool Settings::read_json(const std::wstring& path, json& out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return false;
    std::string txt;
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) txt.append(buf, n);
    fclose(f);
    out = json::parse(txt, nullptr, false);
    return out.is_object();
}

bool Settings::load(const std::wstring& path) {
    json data;
    if (!read_json(path, data)) return false;
    merge(data);
    return true;
}

void Settings::merge(const json& data) {
    ++rev;
    for (auto it = data.begin(); it != data.end(); ++it) {
        auto d = j.find(it.key());
        if (d == j.end() || !same_type(*d, *it)) continue;
        if (d->is_object() && it->is_object())
            for (auto kv = it->begin(); kv != it->end(); ++kv) (*d)[kv.key()] = *kv;   // бинды: новые по умолчанию не теряем
        else
            *d = *it;
    }
    if (!data.contains("autoloot_kinds") && data.contains("autoloot_kind") && data["autoloot_kind"].is_string())
        j["autoloot_kinds"] = json::array({data["autoloot_kind"]});
    // бинды убранных функций (автолечение, магнит…) — выбросить, чтобы не занимали клавиши
    if (auto& b = j["binds"]; b.is_object())
        for (auto it = b.begin(); it != b.end();)
            if (std::none_of(BIND_ACTIONS, BIND_ACTIONS + BIND_ACTIONS_N, [&](const BindAction& a) { return it.key() == a.id; }))
                it = b.erase(it);
            else
                ++it;
    // Файл старше версии 2: у ползунков стало больше шагов — тот же множитель теперь под другим номером.
    const auto v = data.find("cfg_ver");
    if (v == data.end() || !v->is_number_integer() || v->get<int>() < 2) {
        struct Remap {
            const char* key;
            std::vector<int> to;   // старый номер шага -> новый
        };
        const Remap maps[] = {{"dmg_mult", {0, 2, 3, 4, 5}},  {"speed_mult", {0, 1, 2, 4}}, {"jump_mult", {0, 1, 2, 3}},
                              {"reach", {0, 2, 3, 4}},        {"weight_mult", {0, 2, 4, 5}}, {"luck_mult", {0, 2, 4}},
                              {"defuse_mult", {0, 2, 4}},     {"veh_power", {0, 2, 3}}};
        for (const auto& m : maps) {
            const int old = i(m.key);
            if (old >= 0 && old < int(m.to.size())) j[m.key] = m.to[old];
        }
        j["cfg_ver"] = 2;
    }
}

std::string Settings::text() const { return j.dump(1, ' ', false); }
void Settings::save(const std::wstring& path) const { write_utf8_file(path, text()); }

bool Settings::apply_preset(const std::string& name) {
    ++rev;
    auto all_c = [&](auto pred) {
        for (const auto& g : CONT_GROUPS) j[g.key] = bool(pred(std::string_view(g.key)));
    };
    if (name == "Всё") {
        j.update(json{{"players", true}, {"enemies", true}, {"animals", true}, {"traps", true},
                      {"items", true}, {"rare_only", false}, {"arrows", true}, {"radar", true},
                      {"alert", true}, {"route", false}, {"hud", true}});
        all_c([](std::string_view k) { return k != "c_other"; });
    } else if (name == "Лут") {
        j.update(json{{"players", true}, {"enemies", true}, {"animals", false}, {"traps", false},
                      {"items", true}, {"rare_only", false}, {"arrows", true}, {"radar", true},
                      {"alert", true}, {"route", true}, {"hud", true}});
        all_c([](std::string_view k) { return k != "c_other"; });
    } else if (name == "Безопасность") {
        j.update(json{{"players", true}, {"enemies", true}, {"animals", true}, {"traps", true},
                      {"items", false}, {"arrows", true}, {"radar", true}, {"alert", true},
                      {"route", false}, {"hud", true}});
        all_c([](std::string_view) { return false; });
    } else if (name == "Минимум") {
        j.update(json{{"players", true}, {"enemies", true}, {"animals", false}, {"traps", true},
                      {"items", true}, {"rare_only", true}, {"arrows", false}, {"radar", false},
                      {"alert", true}, {"route", false}, {"hud", false}});
        all_c([](std::string_view k) { return k == "c_safe" || k == "c_monument"; });
    } else {
        return false;
    }
    j["preset"] = name;
    return true;
}

std::string Settings::next_preset(int step) {
    const std::string cur = s("preset");
    int idx = -1;
    for (int k = 0; k < 4; ++k)
        if (cur == PRESET_NAMES[k]) idx = k;
    const int n = ((idx + step) % 4 + 4) % 4;
    apply_preset(PRESET_NAMES[n]);
    return PRESET_NAMES[n];
}

bool Settings::item_visible(const std::string& label, const std::string& cat, const std::string& rarity) const {
    if (!b("items") || kind_hidden(label)) return false;
    if (!b(("cat:" + (cat.empty() ? std::string("разное") : cat)).c_str())) return false;
    if (b("rare_only") && rarity != "Rare" && rarity != "Legendary") return false;
    return true;
}

double Settings::item_max_dist() const { return ITEM_DIST_STEPS[std::clamp(i("dist_step"), 0, 3)]; }
double Settings::radar_range() const { return RADAR_RANGES[((i("radar_range") % 4) + 4) % 4]; }
double Settings::alert_dist() const { return ALERT_ENEMY[((i("alert_dist") % 4) + 4) % 4]; }
float Settings::font_scale() const { return FONT_STEPS[((i("font_step") % 5) + 5) % 5]; }

std::wstring settings_path() { return exe_dir() + L"\\esp_settings.json"; }

long long file_mtime(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return 0;
    return (long long(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime;
}
