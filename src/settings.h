// Настройки «что показывать» (esp_settings.json рядом с exe; формат — как у Python-версии).
#pragma once
#include "common.h"

#include <nlohmann/json.hpp>

#include <mutex>

struct Group {
    const char* key;    // c_crate / t_mine …
    const char* title;  // подпись в меню
    const char* hint;   // мелкая подсказка (может быть "")
};
extern const Group CONT_GROUPS[10];
extern const Group TRAP_GROUPS[8];
extern const char* const ITEM_CATS[9];   // «оружие» … «разное»
extern const char* const PALETTES[3];
extern const char* const PRESET_NAMES[4];

constexpr double ITEM_DIST_STEPS[] = {4000.0, 8000.0, 15000.0, 1e9};
constexpr double RADAR_RANGES[] = {2500.0, 4000.0, 6000.0, 10000.0};   // см
constexpr double ALERT_ENEMY[] = {500.0, 800.0, 1200.0, 2000.0};       // враг ближе — тревога
constexpr float FONT_STEPS[] = {0.85f, 1.0f, 1.15f, 1.3f, 1.5f};
constexpr double CARD_FULL_STEPS[] = {1000.0, 2500.0, 5000.0, 1e9};    // полная карточка персонажа до …
constexpr double VEH_ALERT_STEPS[] = {800.0, 1300.0, 2000.0, 3000.0};  // «машина рядом» с …
// Шаги ползунков: в настройках хранится номер шага, значение — отсюда (подписи в меню строятся по ним же)
constexpr float DMG_STEPS[] = {1.f, 1.5f, 2.f, 3.f, 5.f, 10.f};                 // урон ×
constexpr float SPEED_STEPS[] = {1.f, 1.25f, 1.5f, 1.75f, 2.f, 2.5f, 3.f};       // скорость бега ×
constexpr float JUMP_STEPS[] = {1.f, 1.25f, 1.5f, 2.f, 2.5f, 3.f};               // сила прыжка ×
constexpr double MAGNET_STEPS[] = {500.0, 1000.0, 2000.0, 4000.0};               // радиус автоподбора, см
constexpr double REACH_STEPS[] = {0, 500.0, 1000.0, 2000.0, 4000.0};   // дальность взаимодействия, см (0 — как в игре)
constexpr float WEIGHT_STEPS[] = {1.f, 1.5f, 2.f, 3.f, 5.f, 10.f};     // грузоподъёмность ×
constexpr float LUCK_STEPS[] = {1.f, 1.5f, 2.f, 3.f, 5.f};             // удача ×
constexpr float DEFUSE_STEPS[] = {1.f, 2.f, 3.f, 5.f, 10.f};           // скорость обезвреживания ×
constexpr float CAGE_SPEED_STEPS[] = {1.f, 1.5f, 2.f, 3.f};            // скорость лифта ×
constexpr float CAGE_SCAN_STEPS[] = {1.f, 2.f, 4.f};                   // сканер лифта ×
constexpr float VEH_STEPS[] = {1.f, 1.5f, 2.f, 3.f};                   // мощность и управляемость машины ×
constexpr int INV_SIZE_STEPS[] = {0, 30, 50, 99};                      // размер инвентаря (0 — как в игре)
constexpr double TRAP_DIST_STEPS[] = {3000.0, 6000.0, 10000.0, 1e9};    // дальность показа ловушек, см
constexpr double ENEMY_DIST_STEPS[] = {6000.0, 12000.0, 25000.0, 1e9};  // дальность показа врагов, см
constexpr float CLIP_SPEED_STEPS[] = {600.f, 1200.f, 2000.f, 3500.f, 6000.f};   // полёт: скорость, см/с
constexpr float CLIP_BOOST_STEPS[] = {2.f, 3.f, 5.f};                           // полёт: ускорение на Shift ×
constexpr float SCALE_STEPS[] = {0.3f, 0.5f, 0.75f, 1.f, 1.5f, 2.f, 3.f};    // веселье: размер персонажа ×
constexpr float GRAVITY_STEPS[] = {1.f, 0.5f, 0.17f, 0.05f};                  // гравитация: обычная, Марс, Луна, космос
constexpr float ANIM_STEPS[] = {0.3f, 0.5f, 1.f, 2.f, 3.f};                   // скорость своих анимаций ×
constexpr double CRUMB_STEPS[] = {15000.0, 30000.0, 60000.0, 1e9};             // длина хлебных крошек, см
constexpr float FOV_STEPS[] = {0.f, 80.f, 90.f, 105.f, 115.f, 125.f};         // поле зрения, ° (0 — как в игре)
// Режим хаоса: раз в минуту случайный эффект на своего персонажа. Эффект минуты считается из (зерно,
// номер минуты) — сканер и меню получают одно и то же без переписки; «Мне повезёт» меняет зерно.
constexpr int CHAOS_N = 8;
constexpr double CHAOS_PERIOD = 60.0;
extern const char* const CHAOS_NAMES[CHAOS_N];
int chaos_pick(int seed, long long minute);
// функции, которые считает хост: в чужой игре (клиент) они не работают и тренер их не трогает
bool host_only(std::string_view key);
// значение шага по номеру из настроек (номер вне диапазона — ближайший край)
template <class T, size_t N>
constexpr T step_of(const T (&a)[N], int i) {
    return a[std::clamp(i, 0, int(N) - 1)];
}

// действия, которые можно повесить на клавишу (бинды); bool-настройки переключаются,
// остальные — команды. Порядок = порядок в меню.
struct BindAction {
    const char* id;
    const char* title;
    int def_vk;   // клавиша по умолчанию (0 — нет)
};
extern const BindAction BIND_ACTIONS[];
extern const int BIND_ACTIONS_N;

std::string dist_text(int step);   // «40 м» / «без огр.»

class Settings {
public:
    Settings();                      // значения по умолчанию
    nlohmann::json j;
    uint64_t rev = 1;   // растёт при каждой правке: по нему отрисовка обновляет кэш флагов

    bool b(const char* k) const;
    int i(const char* k) const;
    std::string s(const char* k) const;
    void set(const char* k, nlohmann::json v) {
        j[k] = std::move(v);
        ++rev;
    }
    void flip(const char* k) {
        j[k] = !b(k);
        ++rev;
    }

    bool kind_hidden(const std::string& label) const;
    void toggle_kind(const std::string& label);

    bool load(const std::wstring& path);   // false — файла нет/битый (остаются умолчания)
    void save(const std::wstring& path) const;
    std::string text() const;                                         // то, что save() пишет в файл
    static bool read_json(const std::wstring& path, nlohmann::json& out);   // false — нет файла/битый
    void merge(const nlohmann::json& data);                           // как load(), но из готового JSON

    bool apply_preset(const std::string& name);
    std::string next_preset(int step = 1);

    bool item_visible(const std::string& label, const std::string& cat, const std::string& rarity) const;
    bool cont_visible(const std::string& group) const { return b(group.c_str()); }
    bool trap_visible(const std::string& group) const { return b("traps") && b(group.c_str()); }

    double item_max_dist() const;
    double radar_range() const;
    double alert_dist() const;
    float font_scale() const;
};

std::wstring settings_path();
long long file_mtime(const std::wstring& path);   // 0 — нет файла

// Общие настройки между потоком отрисовки (меню меняет) и сканером (читает)
struct SharedSettings {
    std::mutex m;
    Settings s;
    uint64_t ver = 0;
    void publish(const Settings& v) {
        std::lock_guard lk(m);
        s = v;
        ++ver;
    }
    bool fetch(Settings& out, uint64_t& seen) {
        std::lock_guard lk(m);
        if (seen == ver) return false;
        out = s;
        seen = ver;
        return true;
    }
};
