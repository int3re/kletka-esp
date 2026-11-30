// «Снимок» сцены: сканер собирает раз в ~0.5 с, отрисовка читает по нему
// только сырые значения (жив ли, позиция, HP, флаги) — без рефлексии в кадре.
#pragma once
#include "classify.h"

#include <map>
#include <memory>

// признак «уже не нужен» (открыт/использован/разбит/отперт): одно чтение на признак
struct DoneFlag {
    enum Kind : uint8_t { Never, PtrSet, BitSet, BitClear } kind = Never;
    uint64_t addr = 0;
    uint8_t mask = 0;
};

struct BoolRecipe {
    uint64_t addr = 0;
    uint8_t mask = 0;
    explicit operator bool() const { return addr != 0; }
};

// раскладка скелета конкретного меша (смещения + кости ассета)
struct SkelLayout {
    std::vector<int> bones;                    // какие кости читать
    std::vector<std::pair<int, int>> links;    // что соединять
    int head = -1, neck = -1, pelvis = -1;
    bool humanoid = false;
    uint32_t bone_arr = 0, c2w = 0, nbones = 0;
    int max_bone = 0;
};

struct Recipe {             // как быстро прочитать жив ли объект и где он
    uint64_t obj = 0, slot = 0, rc = 0;
    uint32_t rel = 0;
    V3 loc;                 // последняя позиция от сканера
};

// клеть-лифт: топливо, техсостояние, груз (LeCageAttributeSet, только чтение)
struct CageInfo {
    bool ok = false;
    float fuel = 0, fuel_max = 0, tech = 0, tech_max = 0, weight = 0, weight_max = 0;
};

// задание этажа (RoQuestBase из ActiveQuests менеджера заданий)
struct QuestRec {
    std::string title;
    float cur = 0, target = 0;   // target 0 — без счётчика
};

struct ElevRec : Recipe {   // лифт; на локации с дорогой «лифт» — машина игроков (Жигули)
    bool car = false;
};

struct CharRec : Recipe {
    std::string name;
    uint64_t hp = 0, mx = 0;          // адреса HP / MaxHP
    bool animal = false;
    bool boss = false;
    float cap_h = 0, cap_r = 0;       // половина высоты и радиус капсулы: истинный размер существа
    uint64_t mesh = 0;
    std::shared_ptr<const SkelLayout> lay;
    // демо-режим (без игры)
    float hp_val = 100, mx_val = 100;
    std::vector<V3> demo_bones;       // по номерам костей lay
};

struct ItemRec : Recipe {
    std::string label;      // «отмычка»
    std::string cat;        // «инструмент»
    int cost = 0;
    std::string rarity;     // Rare / Legendary / Common / ""
    bool in_closed = false; // лежит внутри ещё не открытого шкафа/холодильника/сейфа
    bool upgrade = false;   // апгрейд: такое с этажа не уносить нельзя, показываем всегда
};

struct ContRec : Recipe {
    std::string name;       // имя класса
    std::string group;      // c_crate …
    cls::ContStyle style;
    uint64_t hp = 0, mx = 0;
    std::vector<DoneFlag> flags;
    bool lever = false;
    bool in_closed = false;   // внутри морозилки — видно сквозь стены, показывать не нужно
    std::vector<std::pair<std::string, int>> inside;   // что лежит внутри закрытого (вид, сколько)
};

struct TrapRec : Recipe {
    std::string label;      // «мина взрывная», «… (невидимая)»
    std::string group;      // t_mine …
    std::string cname;      // класс (для разведки)
};

// что делает тренер (бессмертие / прочность) — для HUD и для записи из кадра
// что включено в разделе «Тренер»
struct TrainerOpt {
    bool god = false, nobreak = false, nospread = false, infammo = false;
    bool need_hp = false;                       // знать своё HP (карточка «Состояние») даже без бессмертия
    bool fastattack = false;
    bool noheat = false;                        // своё оружие не клинит от нагрева
    bool noslow = false;                        // своего персонажа ничто не замедляет
    bool novfx = false;                         // без экранных эффектов на своей камере
    bool nofall = false;                        // без урона от падения
    bool noclip = false;                        // полёт сквозь стены (свой персонаж)
    float clip_speed = 1200, clip_boost = 3;    // noclip: скорость полёта и ускорение на Shift
    bool clip_look = true;                      // noclip: W ведёт по взгляду (вверх-вниз)
    bool car_clip = false;                      // своя машина за рулём — полёт сквозь стены
    bool onehit = false;                        // ломать и убивать с одного удара
    float weight = 1, luck = 1, defuse = 1;     // множители моего набора героя
    double reach = 0;                           // дальность взаимодействия, см (0 — как в игре)
    bool cage_fuel = false, cage_fix = false;   // клеть: топливо не тратится, держать целой
    float cage_speed = 1, cage_scan = 1;        // клеть: ход и сканер
    float veh = 1;                              // тяга и управляемость машины
    bool norecoil = false, flashlight = false;  // без отдачи (свой ввод), фонарик не садится (свой набор)
    float dmg = 1, speed = 1, jump = 1;         // множители своего урона, бега, прыжка
    // веселье — только свой персонаж
    float scale = 1, gravity = 1, anim = 1, self_time = 1;   // размер, гравитация, скорость анимаций, своё время
    bool ceiling = false, ice = false, drunk = false;          // потолочник, каток, пьяная камера
    bool vampire = false, hedgehog = false, kick = false, boom = false;   // вампир, ёж, пинок, взрывные кулаки
    bool third = false;    // вид от третьего лица (штатный режим камеры игры)
    float fov = 0;         // поле зрения своей камеры, ° (0 — как в игре)
    bool engine = false;   // можно звать функции движка (внутренний режим, своя игра): размер, потолок, телепорт
    int chaos_fx = -1;     // эффект режима хаоса в эту минуту (-1 — хаос выключен)
};

struct TrainerInfo {
    bool god = false, nobreak = false, nospread = false, infammo = false;
    uint64_t hp_cur = 0, hp_max = 0;   // адреса CurrentValue здоровья и максимума своего персонажа
    // чтобы не писать в уже освобождённый объект: сверяем слот в таблице движка и класс
    uint64_t hp_obj = 0, hp_slot = 0, hp_cls = 0;
    int items = 0, weapons = 0;        // своих вещей держим целыми / своих стволов правим
    std::string note;
    struct Item {
        std::string name;
        int cur = 0, max = 0;          // прочность сейчас и потолок
    };
    std::vector<Item> list;            // свои вещи с прочностью — для карточки «Сейчас» в меню
    std::string weapon;                // что в руках
    // Бег, прыжок, без замедлений. Движение героя (RoCharacterMovementComponent) берёт скорость и силу
    // прыжка из атрибутов своего набора существа (RoCreatureAttributeSet), а не из MaxWalkSpeed/JumpZVelocity.
    // Держим их КАЖДЫЙ кадр (move_top_up): текущее значение = посчитанное игрой × множитель, а при «без
    // замедлений» — не ниже базы. Адреса — начала FGameplayAttributeData (база +8, текущее +0xC).
    uint64_t cr_obj = 0, cr_slot = 0, cr_cls = 0;
    uint64_t cr_speed = 0, cr_jump = 0, cr_time = 0;   // MoveSpeed, JumpStrength, LocalTimeDilation
    float speed = 1, jump = 1;                         // множители бега и прыжка
    bool noslow = false;
    uint64_t td_obj = 0, td_slot = 0, td_cls = 0, td_addr = 0;   // пешка и её CustomTimeDilation (без замедлений)
    // Без визуальных эффектов: камера героя и элементы её WeightedBlendables (адрес элемента, материал),
    // чей вес держим нулевым каждый кадр — игра подмешивает их туда (опьянение и т. п.)
    uint64_t fx_cam = 0, fx_slot = 0, fx_cls = 0;
    std::vector<std::pair<uint64_t, uint64_t>> fx_kill;
    // Без урона от падения: вершину падения пешки (FallingWorldApexZ) держим на текущей высоте
    uint64_t fl_obj = 0, fl_slot = 0, fl_cls = 0, fl_apex = 0, fl_z = 0;
    // Noclip: скорость по вертикали в режиме полёта — пробел вверх, Ctrl вниз
    uint64_t nc_obj = 0, nc_slot = 0, nc_cls = 0, nc_mode = 0, nc_vel = 0, nc_fly = 0;   // Velocity, MaxFlySpeed
    float nc_speed = 0, nc_boost = 1;
    bool nc_look = false;
    // Машина сквозь стены: актёр, его корневой компонент (положение/поворот) и функция переноса
    uint64_t cc_obj = 0, cc_slot = 0, cc_cls = 0, cc_loc = 0, cc_rot = 0, cc_fn = 0;
    uint32_t cc_size = 0, cc_p_loc = 0, cc_p_rot = 0, cc_p_tp = 0;
    // веселье: каток (MoveBrakingFriction набора существа) и своё время (слоу-мо хаоса)
    uint64_t cr_brake = 0;
    float brake = 1, self_time = 1;
    // пьяная камера: свой контроллер и его ControlRotation (кадр хозяина качает взгляд)
    uint64_t dr_obj = 0, dr_slot = 0, dr_cls = 0, dr_rot = 0;
    // двойной прыжок: свой GA_Hero_Jump (флаг PerformingDoubleJump) и скорость своей пешки — подбросило, ×множитель
    uint64_t dj_obj = 0, dj_slot = 0, dj_cls = 0, dj_cm = 0, dj_cm_slot = 0, dj_cm_cls = 0, dj_vel = 0;
    BoolRecipe dj_flag;
    float dj_mult = 1;
    int chaos_fx = -1;
    // телепорт куда смотришь: LineTraceSingle (KismetSystemLibrary) и K2_TeleportTo своей пешки — оба
    // на игровом потоке, перенос сразу после трассировки
    struct LookTp {
        uint64_t pawn = 0, pawn_cls = 0, cdo = 0, cdo_cls = 0, trace = 0, tp = 0;
        uint32_t t_size = 0, t_world = 0, t_start = 0, t_end = 0, t_chan = 0, t_self = 0, t_hit = 0, t_ret = 0;
        uint32_t h_point = 0, h_normal = 0;   // ImpactPoint / ImpactNormal в FHitResult
        uint32_t tp_size = 0, tp_loc = 0, tp_rot = 0;
    } lk;
};

struct SessionStats {
    std::map<std::string, int> picked;   // подобрано за сессию
    int n = 0, value = 0;
};

struct Snapshot {
    bool ready = false;
    std::string state = "подключение…";
    DWORD pid = 0;
    bool has_rect = false;
    int rx = 0, ry = 0, rw = 0, rh = 0;   // клиентская область окна игры
    uint64_t cam_base = 0;
    uint64_t level = 0;                    // уровень (Outer своей пешки): сменился — новая карта
    float ia_range = 0;                    // дальность взаимодействия своей способности (InteractionScanRange)
    // Подбор без прицела: событие «Ability.Interaction.Activate» своей пешке с целью-вещью —
    // AbilitySystemBlueprintLibrary::SendGameplayEventToActor; игра сама запускает сбор, как по E.
    uint64_t pawn = 0, ev_obj = 0, ev_cls = 0, ev_fn = 0, ev_tag = 0;   // ev_tag — FName тега (8 байт)
    uint32_t ev_size = 0, ev_actor = 0, ev_tagoff = 0, ev_payload = 0, pl_tag = 0, pl_inst = 0, pl_target = 0;
    // свои способности сбора: bIsActive — подбор идёт (анимация, откат), другие способности он блокирует
    std::vector<BoolRecipe> collect_busy;
    std::vector<CharRec> players, enemies;
    std::vector<ItemRec> items;
    std::vector<ContRec> containers;
    std::vector<TrapRec> traps;
    std::vector<ElevRec> elevators;
    CageInfo cage;
    std::vector<QuestRec> quests;
    BoolRecipe cursor;                    // меню/инвентарь игры открыт (виден курсор)
    std::string hl_status = "—";
    SessionStats stats;
    std::string toast;
    double toast_t = 0;
    int floor = -1;                       // номер этажа (-1 — неизвестен)
    TrainerInfo trainer;
    bool can_tp = false;                  // телепорт доступен (внутренний режим)
    bool host = true;                     // эта игра — своя (одиночка или я хост): только тогда тренер пишет
    std::string tp_note;                  // чем закончился последний телепорт
};
