// Тренер: бессмертие и «вещи не ломаются».
// Строго своё: здоровье — только набор СВОЕГО персонажа, прочность — только вещи
// в СВОЁМ инвентаре/снаряжении. Чужих игроков и NPC не трогаем вообще.
// Перед каждой записью проверяем, что объект ещё жив: иначе попали бы в чужую память.
#pragma once
#include "ue.h"

#include <nlohmann/json.hpp>

#include <map>
#include <utility>
#include <unordered_set>

class Trainer {
public:
    // Вызывается сканером раз в тик. table/pc/pawn — то, что сканер уже прочитал.
    void tick(ue::UE& u, const std::vector<ue::UE::SlotRaw>& table, uint64_t pc, uint64_t pawn, uint64_t ps,
              const TrainerOpt& opt, double now);
    const TrainerInfo& info() const { return info_; }
    void set_dry(bool v) { dry_ = v; }    // проверка без записи
    void set_log(bool v) { log_ = v; }    // дублировать в esp_internal_log.txt
    const std::vector<std::string>& report() const { return report_; }
    void restore_all(Process& p);         // вернуть всё, что меняли (выгрузка)
    // Вызовы функций движка на игровом потоке (noclip): тренер готовит, сканер отправляет через свой хук
    struct Call {
        uint64_t obj = 0, cls = 0, fn = 0;
        std::vector<uint8_t> parms;
    };
    std::vector<Call> take_calls() { return std::exchange(calls_, {}); }
    // выгрузка: подготовить возврат noclip (столкновения, ходьба) — сканер отправит, пока хук жив
    void release_noclip(ue::UE& u);   // и размер, гравитацию, камеру — тоже
    // что нашёл сканер: модификаторы отдачи своего ввода и свой набор героя (фонарик)
    void set_attacks(std::vector<uint64_t> a) { attacks_ = std::move(a); }   // свои способности атаки
    void set_fire(std::vector<uint64_t> f) { fire_ = std::move(f); }         // свои способности стрельбы
    void set_creature(uint64_t s) { creature_ = s; }                         // свой набор существа (скорость)
    void set_car(uint64_t c) { car_ = c; }                                   // своя машина (за рулём) или 0
    void set_fun_refs(uint64_t jump, uint64_t cam_switch, std::vector<uint64_t> cam_modes) {   // свой прыжок, камера
        jump_ = jump;
        camsw_ = cam_switch;
        cam_modes_ = std::move(cam_modes);
    }
    void set_combat(std::vector<uint64_t> c) { combat_ = std::move(c); }     // свой набор боя (урон)
    // наборы и способности мира: клеть, машина, своё взаимодействие
    void set_world(uint64_t cage, uint64_t veh, std::vector<uint64_t> interact) {
        cage_ = cage;
        veh_ = veh;
        interact_ = std::move(interact);
    }
    void set_equipment(std::vector<uint64_t> e) { equip_ = std::move(e); }   // актёры оружия в руках (все)
    void set_targets(std::vector<uint64_t> recoil, uint64_t hero) {
        recoil_ = std::move(recoil);
        hero_ = hero;
    }

private:
    struct MyItem {
        uint64_t obj = 0, slot = 0, cls = 0;
    };

    void find_hp(ue::UE& u, const std::vector<ue::UE::SlotRaw>& table, uint64_t pawn, uint64_t ps);
    // свои вещи и своё снаряжение в руках (оружие)
    void my_stuff(ue::UE& u, const std::vector<ue::UE::SlotRaw>& table, uint64_t pc, uint64_t pawn, uint64_t ps,
                  std::vector<MyItem>& items, std::vector<MyItem>& weapons);
    int keep_whole(ue::UE& u, const MyItem& it, bool dura, bool ammo);
    void apply_weapon(ue::UE& u, const MyItem& w, const TrainerOpt& opt);
    void apply_move(ue::UE& u, uint64_t pawn, const TrainerOpt& opt);
    void apply_recoil(ue::UE& u, bool on);
    void apply_attack(ue::UE& u, bool on, bool onehit, float dmg);
    bool apply_ammo_cost(ue::UE& u, bool on);   // выстрел не тратит патрон (стоимость способности = 0)
    void apply_extras(ue::UE& u, const TrainerOpt& opt);
    // атрибут GAS: правим обе половины (база +8, текущее +0xC)
    bool attr(ue::UE& u, const char* cat, uint64_t set, const char* name, float mult, float to = -1);
    bool keep_flashlight(ue::UE& u);
    // Правка float-свойства с памятью исходного значения: игра поменяла его сама —
    // принимаем новое за базу; выключили — возвращаем базу.
    struct FPatch {
        double base = 0, lastw = 0;
        MyItem owner;
        bool dbl = false;   // свойство движка — double, а не float
        // Атрибут GAS: игра пересчитывает текущее значение ОТ нашей же базы, поэтому «игра поменяла
        // сама — новая база» здесь неверно (множитель накручивался бы раз за разом). База
        // запоминается один раз и при снятии возвращается принудительно.
        bool gas = false;
        std::string key;   // атрибут для файла состояния (только у базы атрибута)
    };
    void fpatch(Process& p, const char* cat, uint64_t addr, const MyItem& owner, double mult, double set = -1,
                bool dbl = false, bool gas = false);
    void funpatch(Process& p, const char* cat);
    std::string item_name(ue::UE& u, uint64_t item);
    int def_durability(ue::UE& u, uint64_t item);   // «полная» прочность из определения вещи
    void say(const std::string& s);                 // строка в отчёт (--god-test) или в журнал

    TrainerInfo info_;
    std::vector<Call> calls_;
    bool dry_ = false, log_ = false;
    std::vector<std::string> report_;
    int writes_logged_ = 0;
    bool one_hit_ok_ = false;
    uint64_t pawn_ = 0, hp_set_ = 0, hp_cls_ = 0;
    double t_items_ = -1e9;
    std::vector<uint64_t> recoil_, attacks_, combat_, interact_, fire_;
    // оружие, у которого мы включили bAllowFirstShotAccuracy: вернуть при выключении разброса
    std::unordered_map<uint64_t, std::pair<BoolRecipe, MyItem>> first_shot_;
    void undo_first_shot(Process& p);
    // оружие, у которого мы выключили bApplyJammedWhenReachedMaxHeat: вернуть при выключении функции
    std::unordered_map<uint64_t, std::pair<BoolRecipe, MyItem>> jam_;
    void undo_jam(Process& p);
    std::vector<uint64_t> equip_;
    uint64_t creature_ = 0;
    bool move_logged_ = false;
    void apply_fun(ue::UE& u, const std::vector<ue::UE::SlotRaw>& table, uint64_t pc, uint64_t pawn, uint64_t ps,
                   const TrainerOpt& opt, double now);
    uint64_t jump_ = 0, camsw_ = 0, asc_ = 0;   // свой прыжок, свой переключатель камеры, своя система способностей
    std::vector<uint64_t> cam_modes_;           // свои режимы камеры
    double cam_try_t_ = -1e9;
    int cam_tries_ = 0;
    bool cam_switched_ = false, releasing_ = false;   // третье лицо включили мы; выгрузка — без пауз
    // Атрибуты набора героя игра хранит вместе с персонажем: закрыли игру с тренером — завышенное значение
    // осталось бы навсегда. Что и поверх чего поставили — в файле рядом с программой; в следующий раз
    // «наше» значение узнаётся, и сначала возвращается исходное.
    nlohmann::json state_;
    bool state_loaded_ = false;
    void state_load();
    void state_save();
    uint64_t scale_pawn_ = 0, scale_base_pawn_ = 0, ceil_cm_ = 0;   // кому меняли размер / гравитацию
    double scale_base_ = 1;                                        // свой размер пешки до нас
    bool lk_tried_ = false;
    TrainerInfo::LookTp lk_;      // трассировка для телепорта по взгляду (ищется один раз)
    uint64_t lk_tp_cls_ = 0;      // класс пешки, для которого найден K2_TeleportTo
    void apply_novfx(ue::UE& u, uint64_t pc, uint64_t pawn, bool on);
    void apply_nofall(ue::UE& u, uint64_t pawn, bool on);
    void apply_noclip(ue::UE& u, uint64_t pawn, const TrainerOpt& opt);
    float clip_fly_orig_ = 0;   // MaxFlySpeed до полёта (вернуть при выключении)
    void apply_car_clip(ue::UE& u, uint64_t car, const TrainerOpt& opt);
    uint64_t car_ = 0, car_clip_ = 0, car_clip_root_ = 0;   // своя машина; кому выключили физику и столкновения
    uint64_t clip_pawn_ = 0;   // кому включили полёт и выключили столкновения (вернуть при выключении)
    void undo_novfx(Process& p);
    // что выключили ради «без визуальных эффектов» — вернуть при выключении функции
    std::unordered_map<uint64_t, std::pair<BoolRecipe, MyItem>> fx_mods_;   // модификатор камеры -> его bDisabled
    std::unordered_map<uint64_t, float> fx_weights_;                         // материал -> исходный вес на камере
    uint64_t fx_cam_ = 0, fx_bl_ = 0;                                        // камера героя и смещение её смесей
    int fx_logged_ = 0;
    std::unordered_set<uint64_t> fx_keep_on_;   // постоянные модификаторы, которые вернуть включёнными
    uint64_t fx_slot_ = 0, fx_cls_ = 0;   // слот и класс камеры героя — сверка перед возвратом весов
    int ammo_logged_ = 0;   // добивку патронов пишем в журнал отдельно (общий счётчик съедают правки)
    // прочность как правило (внутренний режим): прослойка на RemoveStatTagStack, см. wear.h
    uint32_t dur_idx_ = 0;          // FName тега Lyra.Inventory.Item.Durability (узнаём из счётчиков вещей)
    bool wear_tried_ = false;
    uint64_t wear_logged_ = 0;      // сколько заблокированных списаний уже сообщили в журнал
    void apply_wear(ue::UE& u, const std::vector<ue::UE::SlotRaw>& table, bool on);
    int cost_logged_ = 0;   // и обнуление расхода патронов у способностей стрельбы
    uint64_t cage_ = 0, veh_ = 0;
    uint64_t hero_ = 0;
    std::vector<MyItem> items_;                   // свои вещи (LyraInventoryItemInstance)
    std::vector<MyItem> weapons_;                 // своё оружие в руках (LyraWeaponInstance)
    std::unordered_map<uint64_t, int> high_;      // максимум прочности, который видели у вещи
    std::map<std::pair<uint64_t, std::string>, int> high_tag_;   // (вещь, тег) -> самое большое значение
    std::unordered_map<uint64_t, int> def_max_;   // класс определения вещи -> прочность «из коробки»
    std::map<std::string, std::unordered_map<uint64_t, FPatch>> fp_;   // категория -> адрес -> правка
};

// Жив ли ещё объект: слот в таблице движка указывает на него и не помечен мёртвым,
// класс тот же. Без этой проверки запись могла бы уйти в освобождённую память.
bool obj_still_alive(const Process& p, uint64_t obj, uint64_t slot, uint64_t cls);

// Поднять здоровье до максимума (вызывается и из кадра хозяина — там только запись).
void god_top_up(const Process& p, const TrainerInfo& t);
// Бег, прыжок, без замедлений (каждый кадр хозяина): атрибуты своего набора существа.
void move_top_up(const Process& p, const TrainerInfo& t);
// Выгрузка (кадры уже не идут): вернуть игре её значения атрибутов движения.
void move_release(const Process& p);
// Пьяная камера (каждый кадр): плавная качка взгляда своего контроллера.
void drunk_top_up(const Process& p, const TrainerInfo& t, double now);
// Двойной прыжок (каждый кадр): свой двойной прыжок подбросил пешку — вертикаль × множитель прыжка.
void djump_top_up(const Process& p, const TrainerInfo& t, double now);
// Телепорт куда смотришь (по клавише, из кадра хозяина): луч из камеры и перенос — на игровом потоке.
bool look_teleport(const Process& p, const TrainerInfo& t, uint64_t cam_base);
// Без визуальных эффектов (каждый кадр хозяина): веса подмешанных к камере материалов — ноль.
void vfx_top_up(const Process& p, const TrainerInfo& t);
// Без урона от падения (каждый кадр): вершина падения не выше текущей высоты.
void fall_top_up(const Process& p, const TrainerInfo& t);
// Noclip (каждый кадр): вертикаль полёта с клавиш; input — окно игры в фокусе и меню закрыто.
void noclip_top_up(const Process& p, const TrainerInfo& t, bool input, uint64_t cam_base);
// Машина сквозь стены (каждый кадр): новое место и поворот машины — вызовом на игровой поток.
void car_top_up(const Process& p, const TrainerInfo& t, bool input, uint64_t cam_base, double now);
