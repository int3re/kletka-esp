#include "trainer.h"

#include "outline.h"
#include "reads.h"
#include "settings.h"
#include "wear.h"

#include <cmath>
#include <cstring>
#include <unordered_set>

namespace {

// Теги прочности в Lyra-инвентаре (нашлись в пуле имён игры)
constexpr const char* TAG_DUR = "Lyra.Inventory.Item.Durability";
constexpr const char* TAG_MAX = "Lyra.Inventory.Item.MaxDurability";

// FGameplayTagStackContainer: внутри два хранилища с тегами —
//   массив Stacks:   элемент 24 байта, FName тега на +12, счётчик на +20
//   карта тег->счёт: элемент 20 байт, FName тега на +0,  счётчик на +8
struct TagLayout {
    uint32_t stride, name_off, count_off;
};
constexpr TagLayout LAYOUTS[2] = {{24, 12, 20}, {20, 0, 8}};
constexpr uint32_t CONTAINER_SPAN = 0x170;   // столько байт занимает контейнер в объекте
constexpr size_t MAX_PROBES = 6000;          // предел «ощупываний» указателей за один поиск вещей

// TArray в буфере объекта: указатель + число + запас. limit — сколько элементов считаем разумным.
bool array_at(const std::vector<uint8_t>& body, size_t off, uint64_t& ptr, uint32_t& num, uint32_t& max,
              uint32_t limit = 64) {
    if (off + 16 > body.size()) return false;
    memcpy(&ptr, body.data() + off, 8);
    memcpy(&num, body.data() + off + 8, 4);
    memcpy(&max, body.data() + off + 12, 4);
    return vh(ptr) && num && num <= limit && max >= num && max <= limit * 4;
}
// Массив счётчиков вещи бывает длинным: у болтомёта каждое заклинивание добавляет запись
// UsageCooldown.Jammed (видели 153). При пределе 64 массив отбрасывался, и правилась только карта —
// а игра считает по массиву, так что патроны и прочность «откатывались».
constexpr uint32_t TAG_ARRAY_LIMIT = 1024;

// веселье
constexpr float ICE = 0.03f;          // каток: трение и торможение ног ×
constexpr float VAMPIRE = 0.5f;       // вампир: HealthDrain (доля урона, что возвращается здоровьем)
constexpr float KICK = 25.f;          // пинок в стратосферу: отбрасывание ×
constexpr float BOOM = 4.f;           // взрывные кулаки: площадь удара ×
constexpr double LOOK_RANGE = 8000;   // телепорт по взгляду: дальше 80 м не ищем

}  // namespace

bool obj_still_alive(const Process& p, uint64_t obj, uint64_t slot, uint64_t cls) {
    if (!vh(obj) || !vh(slot) || !vh(cls)) return false;
    uint8_t b[16];
    if (!p.read(slot, b, sizeof b)) return false;
    uint32_t flags;
    uint64_t o;
    memcpy(&flags, b + 4, 4);
    memcpy(&o, b + 8, 8);
    if (o != obj || (flags & ue::DEAD_FLAGS)) return false;
    return p.u64(obj + 0x10) == cls;   // класс на месте — объект не переиспользован
}

void god_top_up(const Process& p, const TrainerInfo& t) {
    if (!t.god || !t.hp_cur || !t.hp_max) return;
    if (!obj_still_alive(p, t.hp_obj, t.hp_slot, t.hp_cls)) return;
    const float mx = p.f32(t.hp_max);
    const float hp = p.f32(t.hp_cur);
    if (!(mx > 0) || !std::isfinite(mx) || mx > 1e6f) return;
    if (!std::isfinite(hp) || hp >= mx - 0.01f) return;
    p.wr<float>(t.hp_cur, mx);
    p.wr<float>(t.hp_cur - 4, mx);   // FGameplayAttributeData: BaseValue на 4 байта раньше CurrentValue
}

namespace {
// Атрибут, который держим каждый кадр поверх игры. game — значение, которое посчитала сама игра
// (база с эффектами), wrote — что записали мы. Прочли не то, что писали, — значит, игра пересчитала
// (эффект пришёл или ушёл): это и есть новое значение игры, множитель берём от него, а не от своего.
struct Hold {
    uint64_t addr = 0, obj = 0, slot = 0, cls = 0;
    float game = 0, wrote = NAN;
};
Hold g_hold[4];   // бег, прыжок, своё время, трение ног — живут в потоке кадра
bool g_td_slowed = false;   // слоу-мо хаоса замедлило пешку — вернуть 1, когда закончится

void hold_release(const Process& p, Hold& h) {   // вернуть игре её значение, если его не меняли поверх нас
    if (h.addr && obj_still_alive(p, h.obj, h.slot, h.cls) && p.f32(h.addr + 0xC) == h.wrote)
        p.wr<float>(h.addr + 0xC, h.game);
    h = {};
}

void hold(const Process& p, Hold& h, const TrainerInfo& t, uint64_t a, float mult, bool floor) {
    if (!a || (mult == 1.f && !floor) || !obj_still_alive(p, t.cr_obj, t.cr_slot, t.cr_cls)) {
        hold_release(p, h);
        return;
    }
    const float cur = p.f32(a + 0xC), base = p.f32(a + 8);
    if (!std::isfinite(cur) || !std::isfinite(base) || std::fabs(cur) > 1e6f || std::fabs(base) > 1e6f) return;
    if (h.addr != a) {
        hold_release(p, h);
        h = {a, t.cr_obj, t.cr_slot, t.cr_cls, cur, NAN};
    }
    if (cur != h.wrote) h.game = cur;
    const float want = (floor ? std::max(h.game, base) : h.game) * mult;
    if (cur != want) p.wr<float>(a + 0xC, want);
    h.wrote = want;
}
}  // namespace

void move_top_up(const Process& p, const TrainerInfo& t) {
    hold(p, g_hold[0], t, t.cr_speed, t.speed, t.noslow);
    hold(p, g_hold[1], t, t.cr_jump, t.jump, t.noslow);
    hold(p, g_hold[2], t, t.cr_time, t.self_time, t.noslow && t.self_time >= 1.f);
    hold(p, g_hold[3], t, t.cr_brake, t.brake, false);
    if (!t.td_addr || !obj_still_alive(p, t.td_obj, t.td_slot, t.td_cls)) return;
    const float v = p.f32(t.td_addr);
    if (!std::isfinite(v) || v <= 0) return;
    if (t.self_time < 1.f) {   // слоу-мо: своё время пешки медленнее
        if (std::fabs(v - t.self_time) > 1e-3f) p.wr<float>(t.td_addr, t.self_time);
        g_td_slowed = true;
    } else if (g_td_slowed || (t.noslow && v < 0.999f)) {
        p.wr<float>(t.td_addr, 1.f);
        g_td_slowed = false;
    }
}

// Двойной прыжок. Игра подбрасывает вторым прыжком из скрипта способности (GetVelocity → новая вертикаль →
// запуск) — числом внутри скрипта, его не трогаем (он общий для всех). Ловим свой двойной прыжок по флагу
// PerformingDoubleJump своей способности и в момент подброса умножаем вертикальную скорость своей пешки.
void djump_top_up(const Process& p, const TrainerInfo& t, double now) {
    static bool boosted = false;
    static double prev_vz = 0, rise_t = -1e9;
    if (!t.dj_flag || t.dj_mult == 1.f || !obj_still_alive(p, t.dj_obj, t.dj_slot, t.dj_cls) ||
        !obj_still_alive(p, t.dj_cm, t.dj_cm_slot, t.dj_cm_cls)) {
        boosted = false;
        return;
    }
    double vz = p.f64(t.dj_vel + 16);
    if (!std::isfinite(vz)) return;
    if (vz > 150 && vz - prev_vz > 150) rise_t = now;   // только что подбросило
    if (!read_flag(p, t.dj_flag)) {
        boosted = false;
    } else if (!boosted && vz > 50 && now - rise_t < 0.25) {
        vz *= t.dj_mult;
        p.wr<double>(t.dj_vel + 16, vz);
        boosted = true;
    }
    prev_vz = vz;
}

// Пьяная камера: к взгляду (ControlRotation своего контроллера) каждый кадр добавляется ПРИРОСТ плавной
// качки — сама мышь продолжает работать, а выключение ничего не оставляет.
void drunk_top_up(const Process& p, const TrainerInfo& t, double now) {
    static double prev = -1;
    if (!t.dr_rot || !obj_still_alive(p, t.dr_obj, t.dr_slot, t.dr_cls)) {
        prev = -1;
        return;
    }
    if (prev < 0 || now - prev > 0.5) {
        prev = now;
        return;
    }
    auto sp = [](double x) { return 1.6 * std::sin(x * 0.9) + 0.7 * std::sin(x * 2.3 + 1.0); };   // наклон, градусы
    auto sy = [](double x) { return 2.4 * std::sin(x * 0.6 + 2.0) + 0.9 * std::sin(x * 1.7); };   // поворот
    double r[2];   // FRotator: Pitch, Yaw (double)
    if (!p.read(t.dr_rot, r, sizeof r) || !std::isfinite(r[0]) || !std::isfinite(r[1])) return;
    r[0] += sp(now) - sp(prev);
    r[1] += sy(now) - sy(prev);
    p.write(t.dr_rot, r, sizeof r);
    prev = now;
}

// Телепорт куда смотришь: луч из камеры (LineTraceSingle, канал Visibility, себя не задевает) и сразу,
// на том же игровом потоке, K2_TeleportTo своей пешки к точке попадания с отступом по нормали.
bool look_teleport(const Process& p, const TrainerInfo& t, uint64_t cam_base) {
    const TrainerInfo::LookTp k = t.lk;
    if (!k.trace || !k.tp || !k.pawn || !k.cdo) return false;
    ue::Cam cam;
    if (!cam_base || !ue::read_camera(p, cam_base, cam)) return false;
    const double d2r = 3.14159265358979 / 180.0, pt = cam.rot.x * d2r, yw = cam.rot.y * d2r;
    const double dir[3] = {std::cos(yw) * std::cos(pt), std::sin(yw) * std::cos(pt), std::sin(pt)};
    const double st[3] = {cam.loc.x + dir[0] * 40, cam.loc.y + dir[1] * 40, cam.loc.z + dir[2] * 40};
    const double en[3] = {cam.loc.x + dir[0] * LOOK_RANGE, cam.loc.y + dir[1] * LOOK_RANGE, cam.loc.z + dir[2] * LOOK_RANGE};
    std::vector<uint8_t> b(size_t(k.t_size) + 32, 0);
    memcpy(b.data() + k.t_world, &k.pawn, 8);
    memcpy(b.data() + k.t_start, st, sizeof st);
    memcpy(b.data() + k.t_end, en, sizeof en);
    b[k.t_chan] = 0;   // TraceTypeQuery1 = Visibility
    b[k.t_self] = 1;   // bIgnoreSelf: сама пешка лучу не мешает
    const double yaw = cam.rot.y;
    return pe_post_then(k.cdo, k.cdo_cls, k.trace, std::move(b), [k, yaw](std::vector<uint8_t>& r) {
        if (r.size() < size_t(k.t_hit) + k.h_normal + 24 || r.size() <= k.t_ret || !r[k.t_ret]) return;   // никуда не попали
        double ip[3], n[3];
        memcpy(ip, r.data() + k.t_hit + k.h_point, sizeof ip);
        memcpy(n, r.data() + k.t_hit + k.h_normal, sizeof n);
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(ip[i]) || !std::isfinite(n[i]) || std::fabs(ip[i]) > 1e7) return;
        // встать над точкой: отступ по нормали на полкапсулы (на полу — ровно на пол, у стены — от стены)
        const double dest[3] = {ip[0] + n[0] * 100, ip[1] + n[1] * 100, ip[2] + n[2] * 100};
        const double rot[3] = {0, yaw, 0};
        std::vector<uint8_t> tb(size_t(k.tp_size) + 32, 0);
        memcpy(tb.data() + k.tp_loc, dest, sizeof dest);
        memcpy(tb.data() + k.tp_rot, rot, sizeof rot);
        pe_now(k.pawn, k.pawn_cls, k.tp, tb.data());
    });
}

void move_release(const Process& p) {
    for (Hold& h : g_hold) hold_release(p, h);
}

void vfx_top_up(const Process& p, const TrainerInfo& t) {
    if (t.fx_kill.empty() || !obj_still_alive(p, t.fx_cam, t.fx_slot, t.fx_cls)) return;
    for (const auto& [e, mat] : t.fx_kill)   // элемент на месте (массив не переехал) и вес не ноль — обнулить
        if (p.u64(e + 8) == mat && p.f32(e) != 0.f) p.wr<float>(e, 0.f);
}

void fall_top_up(const Process& p, const TrainerInfo& t) {
    if (!t.fl_apex || !t.fl_z || !obj_still_alive(p, t.fl_obj, t.fl_slot, t.fl_cls)) return;
    const double z = p.f64(t.fl_z), apex = p.f64(t.fl_apex);
    if (std::isfinite(z) && std::isfinite(apex) && std::fabs(z) < 1e7 && apex > z + 1.0) p.wr<double>(t.fl_apex, z);
}

void noclip_top_up(const Process& p, const TrainerInfo& t, bool input, uint64_t cam_base) {
    if (!t.nc_vel || !obj_still_alive(p, t.nc_obj, t.nc_slot, t.nc_cls)) return;
    if (p.u8(t.nc_mode) != 5) return;   // не в полёте (ещё не переключился / лестница) — не трогаем
    auto down = [&](int vk) { return input && (GetAsyncKeyState(vk) & 0x8000) != 0; };
    // Shift — ускорение: скорость полёта игры (MaxFlySpeed) ставим каждый кадр, без задержки
    const float speed = t.nc_speed * (down(VK_LSHIFT) ? t.nc_boost : 1.f);
    if (t.nc_fly) {
        const float cur = p.f32(t.nc_fly);
        if (!std::isfinite(cur) || std::fabs(cur - speed) > 1.f) p.wr<float>(t.nc_fly, speed);
    }
    // Скорость целиком наша: разгон и предел скорости игры по горизонтали у KLETKA не от MaxFlySpeed,
    // поэтому направление считаем сами — W/S вдоль взгляда (с наклоном, если «туда, куда смотришь»),
    // A/D вбок, пробел/Ctrl вверх-вниз; сумма нормируется — во все стороны скорость одна и та же.
    ue::Cam cam;
    double v[3] = {0, 0, 0};
    if (input && cam_base && ue::read_camera(p, cam_base, cam)) {
        const double k = 3.14159265358979 / 180.0, pitch = cam.rot.x * k, yaw = cam.rot.y * k;
        const double f = (down('W') ? 1 : 0) - (down('S') ? 1 : 0), r = (down('D') ? 1 : 0) - (down('A') ? 1 : 0),
                     up = (down(VK_SPACE) ? 1 : 0) - (down(VK_LCONTROL) ? 1 : 0);
        const double cp = t.nc_look ? std::cos(pitch) : 1.0, sp = t.nc_look ? std::sin(pitch) : 0.0;
        v[0] = f * cp * std::cos(yaw) - r * std::sin(yaw);
        v[1] = f * cp * std::sin(yaw) + r * std::cos(yaw);
        v[2] = f * sp + up;
        const double n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (n > 1e-6)
            for (double& c : v) c = c / n * speed;
    }
    p.write(t.nc_vel, v, sizeof v);   // в полёте гравитации нет: без клавиш — висим на месте
}

void car_top_up(const Process& p, const TrainerInfo& t, bool input, uint64_t cam_base, double now) {
    static double last = 0;
    const double dt = std::clamp(now - last, 0.0, 0.1);
    last = now;
    if (!t.cc_fn || !t.cc_loc || !t.cc_rot || !obj_still_alive(p, t.cc_obj, t.cc_slot, t.cc_cls)) return;
    double loc[3], rot[3];   // RelativeLocation / RelativeRotation корня (физика выключена — это мир)
    if (!p.read(t.cc_loc, loc, sizeof loc) || !p.read(t.cc_rot, rot, sizeof rot)) return;
    for (double c : loc)
        if (!std::isfinite(c) || std::fabs(c) > 1e7) return;
    auto down = [&](int vk) { return input && (GetAsyncKeyState(vk) & 0x8000) != 0; };
    const double speed = t.nc_speed * (down(VK_LSHIFT) ? t.nc_boost : 1.f);
    const double k = 3.14159265358979 / 180.0;
    double yaw = rot[1] + ((down('D') ? 1 : 0) - (down('A') ? 1 : 0)) * 90.0 * dt;   // A/D — поворот кузова, 90°/с
    double v[3] = {0, 0, 0};
    ue::Cam cam;
    if (input && cam_base && ue::read_camera(p, cam_base, cam)) {   // W/S — вдоль взгляда, как у noclip
        const double f = (down('W') ? 1 : 0) - (down('S') ? 1 : 0), up = (down(VK_SPACE) ? 1 : 0) - (down(VK_LCONTROL) ? 1 : 0);
        const double pitch = t.nc_look ? cam.rot.x * k : 0.0, cy = cam.rot.y * k;
        v[0] = f * std::cos(pitch) * std::cos(cy);
        v[1] = f * std::cos(pitch) * std::sin(cy);
        v[2] = f * std::sin(pitch) + up;
        const double n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (n > 1e-6)
            for (double& c : v) c = c / n * speed;
    }
    const bool moving = v[0] || v[1] || v[2] || yaw != rot[1];
    if (!moving) return;   // стоим — машину не трогаем (без физики она и так висит)
    std::vector<uint8_t> parms(t.cc_size, 0);
    const double nl[3] = {loc[0] + v[0] * dt, loc[1] + v[1] * dt, loc[2] + v[2] * dt}, nr[3] = {0, yaw, 0};
    memcpy(parms.data() + t.cc_p_loc, nl, sizeof nl);
    memcpy(parms.data() + t.cc_p_rot, nr, sizeof nr);
    if (t.cc_p_tp) parms[t.cc_p_tp] = 1;   // телепорт: без протягивания физики по пути
    pe_post(t.cc_obj, t.cc_cls, t.cc_fn, parms);
}

void Trainer::say(const std::string& s) {
    if (dry_) report_.push_back(s);
    if (log_) append_utf8_file(exe_dir() + L"\\esp_internal_log.txt", local_time("[%H:%M:%S] тренер: ") + s);
}

std::string Trainer::item_name(ue::UE& u, uint64_t item) {
    const uint64_t c = u.obj_class(item);
    if (auto o = u.prop(c, "ItemDef")) {
        const uint64_t d = u.proc().u64(item + *o);
        if (vh(d)) return cls::pretty_item_name(u.obj_name(d));
    }
    return u.class_name(item);
}

// ---------------- своё здоровье ----------------
void Trainer::find_hp(ue::UE& u, const std::vector<ue::UE::SlotRaw>& table, uint64_t pawn, uint64_t ps) {
    Process& p = u.proc();
    auto take = [&](uint64_t set) {
        info_.hp_cur = info_.hp_max = info_.hp_obj = info_.hp_slot = info_.hp_cls = 0;
        if (!vh(set)) return false;
        const uint64_t c = u.obj_class(set);
        if (!c) return false;
        const auto& pm = u.props(c);
        auto h = pm.find("Health"), m = pm.find("MaxHealth");
        if (h == pm.end() || m == pm.end()) return false;
        const uint64_t slot = u.slot_addr(set);
        if (!vh(slot)) return false;
        hp_set_ = set;
        hp_cls_ = c;
        info_.hp_obj = set;
        info_.hp_slot = slot;
        info_.hp_cls = c;
        info_.hp_cur = set + h->second.off + 0xC;
        info_.hp_max = set + m->second.off + 0xC;
        say(std::format("свой набор здоровья {} @ {:#x}", u.class_name(set), set));
        return true;
    };
    // набор ещё тот же и жив — ничего не ищем
    if (hp_set_ && pawn == pawn_ && info_.hp_cur && obj_still_alive(p, info_.hp_obj, info_.hp_slot, info_.hp_cls))
        return;
    pawn_ = pawn;
    hp_set_ = hp_cls_ = 0;
    if (pawn && take(u.health_component_set(pawn))) return;
    // запасной путь: набор, который принадлежит моему PlayerState или моей пешке
    for (const auto& s : table) {
        if (!s.obj || (s.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t owner = p.u64(s.obj + 0x20);
        if (owner != ps && owner != pawn) continue;
        const uint64_t c = u.obj_class(s.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || (!has(d->name, "AttributeSet") && !has(d->name, "HealthSet"))) continue;
        if (u.obj_name(s.obj).starts_with("Default__")) continue;
        if (take(s.obj)) return;
    }
}

// ---------------- свои вещи и своё оружие ----------------
void Trainer::my_stuff(ue::UE& u, const std::vector<ue::UE::SlotRaw>& table, uint64_t pc, uint64_t pawn, uint64_t ps,
                       std::vector<MyItem>& items, std::vector<MyItem>& weapons) {
    Process& p = u.proc();
    items.clear();
    weapons.clear();
    std::unordered_set<uint64_t> probed;   // один и тот же указатель не проверяем дважды
    size_t probes = 0;
    auto kind_of = [&](uint64_t o) -> int {   // 0 не то, 1 вещь, 2 снаряжение (ведёт к вещи)
        if (!vh(o) || (o & 7)) return 0;      // объекты выровнены — мусор отсекаем сразу
        // Сначала дешёвая проверка «это вообще живой UObject?» по таблице движка.
        // Без неё рефлексия лезла бы по случайным числам и засоряла кэш классов.
        if (!u.object_alive(o)) return 0;
        const uint64_t c = u.obj_class(o);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d) return 0;
        if (d->chain_sub("InventoryItemInstance")) return 1;
        if (d->chain_sub("EquipmentInstance") || d->chain_sub("WeaponInstance")) return 2;
        return 0;
    };
    auto push = [&](std::vector<MyItem>& to, uint64_t o) {
        for (const auto& m : to)
            if (m.obj == o) return;
        const uint64_t slot = u.slot_addr(o), c = u.obj_class(o);
        if (!vh(slot) || !vh(c)) return;
        to.push_back({o, slot, c});
    };
    auto add = [&](uint64_t o) {
        if (!vh(o) || (o & 7) || ++probes > MAX_PROBES) return;
        if (!probed.insert(o).second) return;
        const int k = kind_of(o);
        if (k == 1) {
            push(items, o);
            return;
        }
        if (k != 2) return;
        push(weapons, o);   // само снаряжение: ему правим разброс и патроны
        // у снаряжения в руках есть ссылка на саму вещь
        const uint64_t c = u.obj_class(o);
        u.props(c);
        if (ue::ClassData* d = u.cls(c))
            for (uint32_t off : d->obj_props) {
                const uint64_t v = p.u64(o + off);
                if (kind_of(v) == 1) push(items, v);
            }
    };
    // в объекте ищем массивы, в элементах которых лежат указатели на вещи
    auto hunt = [&](uint64_t obj) {
        if (!vh(obj)) return;
        std::vector<uint8_t> body(0x600);
        if (!p.read(obj, body.data(), body.size())) return;
        for (size_t off = 0; off + 16 <= body.size() && probes <= MAX_PROBES; off += 8) {
            uint64_t ptr;
            uint32_t num, max;
            if (!array_at(body, off, ptr, num, max)) continue;
            std::vector<uint8_t> arr(size_t(num) * 48);
            if (!p.read(ptr, arr.data(), arr.size())) continue;
            for (uint32_t stride : {8u, 16u, 24u, 32u, 40u, 48u})
                for (uint32_t k = 0; k < num; ++k)
                    for (uint32_t io = 0; io + 8 <= stride; io += 8) {
                        const size_t at = size_t(k) * stride + io;
                        if (at + 8 > arr.size()) continue;
                        uint64_t v;
                        memcpy(&v, arr.data() + at, 8);
                        add(v);
                    }
        }
    };
    for (uint64_t o : {pc, pawn, ps}) hunt(o);
    // компоненты инвентаря/снаряжения, принадлежащие именно мне
    for (const auto& sl : table) {
        if (!sl.obj || (sl.flags & ue::DEAD_FLAGS)) continue;
        const uint64_t owner = p.u64(sl.obj + 0x20);
        if (owner != pc && owner != pawn && owner != ps) continue;
        const uint64_t c = u.obj_class(sl.obj);
        ue::ClassData* d = c ? u.cls(c) : nullptr;
        if (!d || !d->chain_has("ActorComponent")) continue;
        const std::string& n = d->name;
        if (!has(n, "Inventory") && !has(n, "Equipment") && !has(n, "QuickBar") && !has(n, "Slot")) continue;
        hunt(sl.obj);
    }
}

// Сколько прочности у вещи «из коробки»: фрагмент InventoryFragment_SetStats в её
// определении задаёт начальные счётчики тегов — там и лежит настоящий максимум.
int Trainer::def_durability(ue::UE& u, uint64_t item) {
    Process& p = u.proc();
    auto io = u.prop(u.obj_class(item), "ItemDef");
    if (!io) return 0;
    const uint64_t dcls = p.u64(item + *io);
    if (!vh(dcls)) return 0;
    if (auto it = def_max_.find(dcls); it != def_max_.end()) return it->second;
    int best = 0;
    const uint64_t cdo = p.u64(dcls + ue::CDO_OFF);
    if (vh(cdo))
        if (auto fo = u.prop(u.obj_class(cdo), "Fragments")) {
            const uint64_t data = p.u64(cdo + *fo);
            const uint32_t num = std::min<uint32_t>(p.u32(cdo + *fo + 8), 24);
            for (uint32_t k = 0; vh(data) && k < num; ++k) {
                const uint64_t f = p.u64(data + uint64_t(k) * 8);
                if (!vh(f) || u.class_name(f) != "InventoryFragment_SetStats") continue;
                auto so = u.prop(u.obj_class(f), "InitialItemStats");
                if (!so) continue;
                const uint64_t ptr = p.u64(f + *so);
                const uint32_t n = p.u32(f + *so + 8);
                if (!vh(ptr) || !n || n > 64) continue;
                for (uint32_t e = 0; e < n; ++e) {   // карта тег->число: элемент 20 байт
                    const uint64_t a = ptr + uint64_t(e) * 20;
                    const int32_t v = int32_t(p.u32(a + 8));
                    if (v > 0 && v < 100000 && u.fname(p.u32(a)) == TAG_DUR) best = std::max(best, v);
                }
            }
        }
    def_max_[dcls] = best;
    return best;
}

// ---------------- своё оружие: разброс и патроны ----------------
// Трогаем только настройки самого экземпляра оружия В СВОИХ РУКАХ — это копия, созданная
// для меня; у чужих стволов свои экземпляры, их это не касается.
void Trainer::fpatch(Process& p, const char* cat, uint64_t addr, const MyItem& owner, double mult, double set,
                     bool dbl, bool gas) {
    auto& m = fp_[cat];
    const double cur = dbl ? p.f64(addr) : p.f32(addr);
    if (!std::isfinite(cur)) return;
    auto it = m.find(addr);
    if (it == m.end())
        it = m.emplace(addr, FPatch{cur, cur, owner, dbl, gas}).first;
    else if (it->second.owner.obj != owner.obj || it->second.owner.slot != owner.slot)
        it->second = FPatch{cur, cur, owner, dbl, gas};   // на этом адресе уже другой объект — своя база
    else if (!it->second.gas && std::fabs(cur - it->second.lastw) > 1e-3)
        it->second.base = cur;   // игра поменяла значение сама (бег/присед, апгрейд) — новая база
    const double want = set >= 0 ? set : it->second.base * mult;
    if (std::fabs(cur - want) > 1e-3 && !dry_) {
        if (!obj_still_alive(p, owner.obj, owner.slot, owner.cls)) return;
        if (dbl)
            p.wr<double>(addr, want);
        else
            p.wr<float>(addr, float(want));
        if (writes_logged_ < 16) {
            ++writes_logged_;
            say(std::format("{}: {:.2f} -> {:.2f}", cat, cur, want));
        }
    }
    it->second.lastw = want;
}

void Trainer::funpatch(Process& p, const char* cat) {
    auto f = fp_.find(cat);
    if (f == fp_.end()) return;
    bool keys = false;   // вернули атрибут — в файле состояния он больше не «наш»
    for (auto& [addr, fp] : f->second)
        if (!fp.key.empty() && !dry_) {
            state_load();
            keys |= state_.erase(fp.key) > 0;
        }
    if (keys) state_save();
    for (auto& [addr, fp] : f->second) {
        if (!obj_still_alive(p, fp.owner.obj, fp.owner.slot, fp.owner.cls)) continue;
        // ничего не меняли поверх нас — вернуть как было
        const double cur = fp.dbl ? p.f64(addr) : p.f32(addr);
        if ((fp.gas || std::fabs(cur - fp.lastw) < 1e-3) && !dry_) {
            if (fp.dbl)
                p.wr<double>(addr, fp.base);
            else
                p.wr<float>(addr, float(fp.base));
        }
    }
    fp_.erase(f);
}

void Trainer::undo_first_shot(Process& p) {
    for (const auto& [obj, v] : first_shot_)
        if (obj_still_alive(p, v.second.obj, v.second.slot, v.second.cls) && !dry_) set_flag(p, v.first, false);
    first_shot_.clear();
}

void Trainer::undo_jam(Process& p) {
    for (const auto& [obj, v] : jam_)
        if (obj_still_alive(p, v.second.obj, v.second.slot, v.second.cls) && !dry_) set_flag(p, v.first, true);
    jam_.clear();
}

// Прочность «как правило»: Blueprint игры (стрельба, удары, инструменты) снимает её штатной
// RemoveStatTagStack — прослойка на её UFunction::Func не даёт снять Durability с моих вещей.
// Подтягивание в keep_whole остаётся запасным путём (нативный износ, если такой где-то есть).
void Trainer::apply_wear(ue::UE& u, const std::vector<ue::UE::SlotRaw>& table, bool on) {
    if (!wear::supported()) return;
    if (!on || dry_ || !dur_idx_) {
        wear::enable(false);
        return;
    }
    if (!wear::installed() && !wear_tried_) {
        wear_tried_ = true;
        const uint64_t ic = u.find_uclass(table, "LyraInventoryItemInstance");
        const uint64_t fn = ic ? u.find_ufunction(ic, "RemoveStatTagStack") : 0;
        const uint64_t cdo = ic ? u.proc().u64(ic + ue::CDO_OFF) : 0;   // шаблон класса: счётчиков у него нет
        say(wear::install(fn, cdo, dur_idx_) ? "прочность: прослойка на RemoveStatTagStack поставлена"
                                              : "прочность: прослойку поставить не удалось — остаётся подтягивание");
    }
    if (!wear::installed()) return;
    std::vector<uint64_t> own;   // свои вещи: из списка и вещи, из которых сделано оружие в руках
    for (const auto& it : items_) own.push_back(it.obj);
    for (const auto& w : weapons_)
        if (auto io = u.prop(w.cls, "Instigator")) {
            const uint64_t item = u.proc().u64(w.obj + *io);
            if (vh(item)) own.push_back(item);
        }
    wear::set_items(own);
    wear::enable(true);
    const uint64_t b = wear::blocked();
    if (b && (wear_logged_ == 0 || b >= wear_logged_ + 200) && wear_logged_ < 2000) {
        wear_logged_ = b;
        say(std::format("прочность: не дали снять {} раз", b));
    }
}

void Trainer::restore_all(Process& p) {
    wear::remove();   // первым: вернуть игре её Func, пока DLL на месте
    undo_first_shot(p);
    undo_jam(p);
    undo_novfx(p);
    std::vector<std::string> cats;
    for (const auto& [c, m] : fp_) cats.push_back(c);
    for (const auto& c : cats) funpatch(p, c.c_str());
}

// Бег, прыжок, без замедлений. Движение героя (RoCharacterMovementComponent) читает скорость из атрибута
// MoveSpeed своего набора существа, силу прыжка — из множителя JumpStrength; замедления (огнемёт, слизь,
// холод, эффекты) — это эффекты GAS, снижающие текущее значение атрибута, а LocalTimeDilation замедляет само
// время. Поля компонента движения (MaxWalkSpeed, JumpZVelocity) игра не слушает — проверено: MaxWalkSpeed 600
// при MoveSpeed 435, и персонаж идёт на 435. Здесь — только адреса; держит их кадр хозяина (move_top_up).
void Trainer::apply_move(ue::UE& u, uint64_t pawn, const TrainerOpt& opt) {
    info_.cr_speed = info_.cr_jump = info_.cr_time = info_.cr_brake = info_.td_addr = 0;
    info_.speed = opt.speed;
    info_.jump = opt.jump;
    info_.noslow = opt.noslow;
    info_.brake = opt.ice ? ICE : 1.f;
    info_.self_time = opt.self_time;
    if (vh(creature_) && u.object_alive(creature_)) {
        const uint64_t c = u.obj_class(creature_);
        auto at = [&](const char* n) -> uint64_t {
            auto o = u.prop(c, n);
            return o ? creature_ + *o : 0;
        };
        info_.cr_obj = creature_, info_.cr_slot = u.slot_addr(creature_), info_.cr_cls = c;
        info_.cr_speed = at("MoveSpeed");
        info_.cr_jump = at("JumpStrength");
        info_.cr_time = at("LocalTimeDilation");
        info_.cr_brake = at("MoveBrakingFriction");
    }
    if ((opt.noslow || opt.self_time != 1.f) && vh(pawn))
        if (auto t = u.prop(u.obj_class(pawn), "CustomTimeDilation")) {
            info_.td_obj = pawn, info_.td_slot = u.slot_addr(pawn), info_.td_cls = u.obj_class(pawn);
            info_.td_addr = pawn + *t;
        }
    const bool want = opt.speed != 1.f || opt.jump != 1.f || opt.noslow;
    if (want && !move_logged_) {
        move_logged_ = true;
        say(info_.cr_speed ? std::format("движение: набор существа @ {:#x}, бег ×{:g}, прыжок ×{:g}{}", creature_, opt.speed,
                                         opt.jump, opt.noslow ? ", без замедлений" : "")
                           : std::string("движение: свой набор существа не найден"));
    }
    if (!want) move_logged_ = false;
}

// Веселье: размер, гравитация, потолочник, каток, скорость анимаций, вампир/ёж/пинок/взрыв, пьяная камера,
// телепорт по взгляду. Только своё: свой набор существа (атрибуты), своя пешка (размер), её движение
// и скелетные меши, свой контроллер. Всё возвращается при выключении (fpatch / обратный вызов).
void Trainer::release_noclip(ue::UE& u) {
    apply_noclip(u, 0, TrainerOpt{});
    apply_car_clip(u, 0, TrainerOpt{});
    releasing_ = true;   // размер, гравитация, третье лицо — вернуть сразу, без пауз между попытками
    apply_fun(u, {}, 0, 0, 0, TrainerOpt{}, now_s());
    releasing_ = false;
}

void Trainer::state_load() {
    if (state_loaded_) return;
    state_loaded_ = true;
    if (!Settings::read_json(exe_dir() + L"\\esp_trainer_state.json", state_) || !state_.is_object())
        state_ = nlohmann::json::object();
}

void Trainer::state_save() { write_utf8_file(exe_dir() + L"\\esp_trainer_state.json", state_.dump(1)); }

void Trainer::apply_fun(ue::UE& u, const std::vector<ue::UE::SlotRaw>& table, uint64_t pc, uint64_t pawn, uint64_t ps,
                        const TrainerOpt& opt, double now) {
    Process& p = u.proc();
    info_.chaos_fx = opt.chaos_fx;
    auto off = [&](bool on, const char* cat) {
        if (!on) funpatch(p, cat);
        return on;
    };
    auto call = [&](uint64_t obj, uint64_t fn, std::vector<uint8_t> parms) {
        if (vh(obj) && fn && !dry_) calls_.push_back({obj, u.obj_class(obj), fn, std::move(parms)});
    };
    auto buf = [&](uint64_t fn) { return std::vector<uint8_t>(size_t(p.u32(fn + 0xB6) & 0xFFFF) + 32, 0); };   // ParmsSize
    auto put3 = [](std::vector<uint8_t>& b, uint32_t o, double x, double y, double z) {
        const double v[3] = {x, y, z};
        if (o + sizeof v <= b.size()) memcpy(b.data() + o, v, sizeof v);
    };
    // --- драка: атрибуты своего набора существа (база и текущее; вернутся при выключении) ---
    if (off(opt.vampire, "вампир")) attr(u, "вампир", creature_, "HealthDrain", 1, VAMPIRE);
    if (off(opt.hedgehog, "ёж")) attr(u, "ёж", creature_, "DamageReflection", 1, 1.f);
    if (off(opt.kick, "пинок")) attr(u, "пинок", creature_, "AttackKnockbackStrength", KICK);
    if (off(opt.boom, "взрыв")) attr(u, "взрыв", creature_, "OutgoingDamageArea", BOOM);
    // --- движение своей пешки ---
    uint64_t cm = 0;
    if (vh(pawn))
        if (auto co = u.prop(u.obj_class(pawn), "CharacterMovement")) cm = p.u64(pawn + *co);
    if (!vh(cm) || !u.object_alive(cm)) cm = 0;
    const MyItem cmo{cm, cm ? u.slot_addr(cm) : 0, cm ? u.obj_class(cm) : 0};
    auto cfloat = [&](const char* n) -> uint64_t {
        if (!cm) return 0;
        const auto& pm = u.props(cmo.cls);
        auto it = pm.find(n);
        return it != pm.end() && u.fname(it->second.type) == "FloatProperty" ? cm + it->second.off : 0;
    };
    // потолочник: гравитация вверх (SetGravityDirection движка); нет такой функции — отрицательная гравитация
    auto grav_dir = [&](uint64_t c, double z) {
        const uint64_t fn = u.find_ufunction(u.obj_class(c), "SetGravityDirection");
        auto g = fn ? u.func_param(fn, "GravityDir") : std::nullopt;
        if (!g) return false;
        auto b = buf(fn);
        put3(b, *g, 0, 0, z);
        call(c, fn, std::move(b));
        return true;
    };
    if (ceil_cm_ && (!opt.ceiling || !opt.engine || ceil_cm_ != cm)) {
        if (u.object_alive(ceil_cm_)) grav_dir(ceil_cm_, -1);
        ceil_cm_ = 0;
        say("потолок: гравитация снова вниз");
    }
    bool ceil_neg = false;
    if (opt.ceiling && opt.engine && cm && !ceil_cm_) {
        if (grav_dir(cm, 1)) {
            ceil_cm_ = cm;
            say("потолок: гравитация вверх");
        } else {
            ceil_neg = true;
        }
    }
    if (off(cm && (ceil_neg || (opt.gravity != 1.f && !ceil_cm_)), "гравитация"))
        if (const uint64_t a = cfloat("GravityScale")) fpatch(p, "гравитация", a, cmo, 1, ceil_neg ? -1.0 : double(opt.gravity));
    if (off(cm && opt.ice, "лёд"))   // каток: ноги почти не держат (атрибут трения держит кадр, move_top_up)
        for (const char* n : {"GroundFriction", "BrakingDecelerationWalking", "BrakingFriction"})
            if (const uint64_t a = cfloat(n)) fpatch(p, "лёд", a, cmo, ICE);
    // скорость своих анимаций: все свои скелетные меши (тело, руки)
    if (off(opt.anim != 1.f && vh(pawn), "анимации"))
        for (uint64_t m : u.actor_mesh_components(pawn)) {
            const uint64_t mc = u.obj_class(m);
            ue::ClassData* d = mc ? u.cls(mc) : nullptr;
            if (!d || !d->chain_sub("SkeletalMeshComponent")) continue;
            if (auto o = u.prop(mc, "GlobalAnimRateScale")) fpatch(p, "анимации", m + *o, {m, u.slot_addr(m), mc}, opt.anim);
        }
    // --- размер: SetActorScale3D своей пешки; выключили или пешка сменилась — прежний размер ---
    auto set_scale = [&](uint64_t pw, double s) {
        const uint64_t fn = u.find_ufunction(u.obj_class(pw), "SetActorScale3D");
        auto o = fn ? u.func_param(fn, "NewScale3D") : std::nullopt;
        if (!o) return;
        auto b = buf(fn);
        put3(b, *o, s, s, s);
        call(pw, fn, std::move(b));
    };
    if (scale_pawn_ && (opt.scale == 1.f || !opt.engine || scale_pawn_ != pawn)) {
        if (u.object_alive(scale_pawn_)) set_scale(scale_pawn_, scale_base_);
        scale_pawn_ = 0;
        say("размер: как был");
    }
    if (opt.scale != 1.f && opt.engine && vh(pawn)) {
        auto [rc, rel] = u.root_recipe(pawn);
        auto so = vh(rc) ? u.prop(u.obj_class(rc), "RelativeScale3D") : std::nullopt;
        const double cur = so ? p.f64(rc + *so + 16) : 0;   // Z: у персонажа масштаб равномерный
        if (std::isfinite(cur) && cur > 0.01 && cur < 100) {
            if (scale_base_pawn_ != pawn) {   // свой размер пешки — запоминаем один раз, до нас
                scale_base_pawn_ = pawn;
                scale_base_ = cur;
            }
            if (!scale_pawn_) say(std::format("размер: ×{:g}", opt.scale));
            scale_pawn_ = pawn;
            const double want = scale_base_ * opt.scale;
            if (std::fabs(cur - want) > 0.01) set_scale(pawn, want);
        }
    }
    // --- пьяная камера: адрес взгляда своего контроллера (качает кадр хозяина) ---
    info_.dr_rot = 0;
    if (opt.drunk && vh(pc))
        if (auto ro = u.prop(u.obj_class(pc), "ControlRotation")) {
            info_.dr_obj = pc, info_.dr_slot = u.slot_addr(pc), info_.dr_cls = u.obj_class(pc);
            info_.dr_rot = pc + *ro;
        }
    // --- двойной прыжок: свой GA_Hero_Jump и скорость своей пешки (подбрасывает кадр хозяина) ---
    info_.dj_flag = {};
    info_.dj_mult = opt.jump;
    if (opt.jump != 1.f && cm && vh(jump_) && u.object_alive(jump_))
        if (auto vo = u.prop(cmo.cls, "Velocity"); vo)
            if (const BoolRecipe f = u.bool_recipe(jump_, "PerformingDoubleJump"); f) {
                info_.dj_obj = jump_, info_.dj_slot = u.slot_addr(jump_), info_.dj_cls = u.obj_class(jump_);
                info_.dj_cm = cm, info_.dj_cm_slot = cmo.slot, info_.dj_cm_cls = cmo.cls;
                info_.dj_vel = cm + *vo;
                info_.dj_flag = f;
            }
    // --- поле зрения: свои режимы камеры (первое и третье лицо) ---
    if (off(opt.fov > 0, "обзор"))
        for (uint64_t m : cam_modes_) {
            if (!u.object_alive(m)) continue;
            const MyItem mo{m, u.slot_addr(m), u.obj_class(m)};
            if (auto fo = u.prop(mo.cls, "FieldOfView")) fpatch(p, "обзор", m + *fo, mo, 1, opt.fov);
        }
    // --- третье лицо: штатная способность игры (FirstPersonLyra) переключает режим и видимость тела.
    //     Режим сейчас — её поле CameraMode (0 первое лицо, 1 третье). Возвращаем только то, что включили сами.
    if (vh(ps))
        if (auto ao = u.prop(u.obj_class(ps), "AbilitySystemComponent")) asc_ = p.u64(ps + *ao);
    if (vh(camsw_) && u.object_alive(camsw_) && vh(asc_) && u.object_alive(asc_) && (opt.engine || releasing_)) {
        auto mo = u.prop(u.obj_class(camsw_), "CameraMode");
        const int cur = mo ? p.u8(camsw_ + *mo) : -1;
        const int want = opt.third ? 1 : 0;
        if (cur == 1 && opt.third) cam_switched_ = true;
        if (cur == 0) cam_switched_ = false;
        const bool need = cur >= 0 && cur != want && (opt.third || cam_switched_);
        if (!need) cam_tries_ = 0;
        if (need && cam_tries_ < 4 && (releasing_ || now - cam_try_t_ > 1.5)) {
            cam_try_t_ = now;
            ++cam_tries_;
            if (cam_tries_ <= 2) {   // как игра: активировать способность по классу
                const uint64_t fn = u.find_ufunction(u.obj_class(asc_), "TryActivateAbilityByClass");
                auto ca = fn ? u.func_param(fn, "InAbilityToActivate") : std::nullopt;
                auto ra = fn ? u.func_param(fn, "bAllowRemoteActivation") : std::nullopt;
                if (ca) {
                    auto b = buf(fn);
                    const uint64_t sc = u.obj_class(camsw_);
                    memcpy(b.data() + *ca, &sc, 8);
                    if (ra) b[*ra] = 1;
                    call(asc_, fn, std::move(b));
                }
            } else {   // способность не запустилась — её же смена режима напрямую
                const uint64_t fn = u.find_ufunction(u.obj_class(camsw_), "PerformModeSwitch");
                if (fn) call(camsw_, fn, buf(fn));
            }
            say(std::format("камера: {} лицо (попытка {})", want ? "третье" : "первое", cam_tries_));
        }
    }
    // --- телепорт по взгляду: функции и раскладки параметров — один раз; пешка — каждый тик ---
    info_.lk = {};
    if (!opt.engine || !vh(pawn) || table.empty()) return;
    if (!lk_tried_) {
        lk_tried_ = true;
        const uint64_t ksl = u.find_uclass(table, "KismetSystemLibrary");
        const uint64_t fn = ksl ? u.find_ufunction(ksl, "LineTraceSingle") : 0;
        constexpr uint32_t NONE = UINT32_MAX;
        auto prm = [&](const char* n) {
            auto o = fn ? u.func_param(fn, n) : std::nullopt;
            return o ? *o : NONE;
        };
        // поля FHitResult — по рефлексии структуры параметра OutHit
        auto field = [&](uint64_t st, const char* n) {
            for (uint64_t node = p.u64(st + 0x50), k = 0; vh(node) && k < 96; node = p.u64(node + 0x18), ++k)
                if (u.fname(p.u32(node + 0x20)) == n) return p.u32(node + 0x44);
            return NONE;
        };
        uint64_t hs = 0;
        for (uint64_t node = fn ? p.u64(fn + 0x50) : 0, k = 0; vh(node) && k < 32 && !hs; node = p.u64(node + 0x18), ++k)
            if (u.fname(p.u32(node + 0x20)) == "OutHit")
                for (uint32_t so : {0x70u, 0x78u, 0x80u}) {   // FStructProperty::Struct
                    const uint64_t c = p.u64(node + so);
                    if (vh(c) && u.class_name(c) == "ScriptStruct") {
                        hs = c;
                        break;
                    }
                }
        TrainerInfo::LookTp k;
        k.cdo = ksl ? p.u64(ksl + ue::CDO_OFF) : 0;
        k.cdo_cls = vh(k.cdo) ? u.obj_class(k.cdo) : 0;
        k.trace = fn;
        k.t_size = fn ? (p.u32(fn + 0xB6) & 0xFFFF) : 0;
        k.t_world = prm("WorldContextObject"), k.t_start = prm("Start"), k.t_end = prm("End");
        k.t_chan = prm("TraceChannel"), k.t_self = prm("bIgnoreSelf"), k.t_hit = prm("OutHit"), k.t_ret = prm("ReturnValue");
        k.h_point = hs ? field(hs, "ImpactPoint") : NONE;
        k.h_normal = hs ? field(hs, "ImpactNormal") : NONE;
        const bool ok = k.cdo && k.cdo_cls && fn && k.t_size &&
                        std::max({k.t_world, k.t_start, k.t_end, k.t_chan, k.t_self, k.t_hit, k.t_ret, k.h_point, k.h_normal}) != NONE;
        if (ok) lk_ = k;
        say(ok ? std::format("телепорт по взгляду: LineTraceSingle готов (параметры {} байт)", k.t_size)
               : "телепорт по взгляду: LineTraceSingle или FHitResult не найдены");
    }
    if (!lk_.trace) return;
    const uint64_t pcls = u.obj_class(pawn);
    if (lk_tp_cls_ != pcls) {   // K2_TeleportTo — по классу своей пешки
        lk_tp_cls_ = pcls;
        lk_.tp = u.find_ufunction(pcls, "K2_TeleportTo");
        auto lo = lk_.tp ? u.func_param(lk_.tp, "DestLocation") : std::nullopt;
        auto ro = lk_.tp ? u.func_param(lk_.tp, "DestRotation") : std::nullopt;
        if (!lo || !ro) lk_.tp = 0;
        lk_.tp_loc = lo.value_or(0), lk_.tp_rot = ro.value_or(0);
        lk_.tp_size = lk_.tp ? (p.u32(lk_.tp + 0xB6) & 0xFFFF) : 0;
    }
    if (!lk_.tp) return;
    info_.lk = lk_;
    info_.lk.pawn = pawn;
    info_.lk.pawn_cls = pcls;
}

// Без визуальных эффектов. Экранные эффекты игра делает двумя путями:
//  1) модификаторы камеры (CamModifier_Cue_* — заморозка, безумие, самосбор, взрыв…; виньетка здоровья,
//     тряска) в ModifierList своего PlayerCameraManager — им ставим bDisabled (ровно то, что делает штатная
//     DisableModifier(true)), и движок их пропускает. bDisabled — защищённое битовое поле без рефлексии,
//     сразу за видимыми bDebug (бит 0) и bExclusive (бит 1); раскладка не та — модификаторы не трогаем;
//  2) материалы, подмешанные к камере героя (опьянение — MID_MI_Vodka_PP, по копии на каждую бутылку) —
//     их вес в WeightedBlendables держим нулевым (кадр хозяина, vfx_top_up).
// Не трогаем: обводку (тоже материал на камере), модификаторы, двигающие камеру по делу (присед, смена
// тела, салон «Жигулей», анимации камеры), и пост-процесс уровня (стиль игры). Выключили — всё вернётся.
void Trainer::undo_novfx(Process& p) {
    // Вернуть включёнными только постоянные (виньетка, тряска). Модификаторы эффектов игра сама включает при
    // срабатывании и выключает после — включи мы их обратно, закончившийся эффект «залип» бы на экране.
    for (const auto& [m, v] : fx_mods_)
        if (v.second.cls && fx_keep_on_.contains(m) && obj_still_alive(p, v.second.obj, v.second.slot, v.second.cls) && !dry_)
            set_flag(p, v.first, false);
    fx_mods_.clear();
    fx_keep_on_.clear();
    if (fx_bl_ && !fx_weights_.empty() && obj_still_alive(p, fx_cam_, fx_slot_, fx_cls_)) {
        const uint64_t data = p.u64(fx_cam_ + fx_bl_);
        const int32_t num = int32_t(p.u32(fx_cam_ + fx_bl_ + 8));
        for (int32_t k = 0; vh(data) && k < num && k < 64; ++k) {
            const uint64_t e = data + uint64_t(k) * 16;
            // Ноль на месте веса — это наш же след (прошлый сеанс выгрузили, не вернув): игра добавляет
            // эти материалы с весом 1, его и возвращаем
            if (auto it = fx_weights_.find(p.u64(e + 8)); it != fx_weights_.end() && !dry_)
                p.wr<float>(e, it->second > 0 ? it->second : 1.f);
        }
    }
    fx_weights_.clear();
    info_.fx_kill.clear();
}

void Trainer::apply_novfx(ue::UE& u, uint64_t pc, uint64_t pawn, bool on) {
    Process& p = u.proc();
    info_.fx_kill.clear();
    if (!on) {
        if (!fx_mods_.empty() || !fx_weights_.empty()) undo_novfx(p);
        return;
    }
    // Эффекты пересоздаются (безумие — новый модификатор и материал каждые несколько секунд): отжившее
    // из памяти «что вернуть» выбрасываем, иначе она бы только росла
    std::erase_if(fx_mods_, [&](const auto& kv) {
        const bool dead = !obj_still_alive(p, kv.second.second.obj, kv.second.second.slot, kv.second.second.cls);
        if (dead) fx_keep_on_.erase(kv.first);
        return dead;
    });
    // 1) модификаторы камеры
    if (vh(pc))
        if (auto mo = u.prop(u.obj_class(pc), "PlayerCameraManager")) {
            const uint64_t cm = p.u64(pc + *mo);
            auto lo = vh(cm) ? u.prop(u.obj_class(cm), "ModifierList") : std::nullopt;
            if (lo) {
                const uint64_t data = p.u64(cm + *lo);
                const int32_t num = int32_t(p.u32(cm + *lo + 8));
                for (int32_t k = 0; vh(data) && k < num && k < 64; ++k) {
                    const uint64_t m = p.u64(data + uint64_t(k) * 8);
                    if (!vh(m) || !u.object_alive(m)) continue;
                    const std::string n = u.class_name(m);
                    if (has(n, "Crouch") || has(n, "SwitchPawn") || has(n, "Jiguli") || has(n, "CameraAnimation")) continue;
                    // bDisabled: следующий бит после bExclusive в том же байте (bDebug — бит 0, bExclusive — бит 1)
                    const BoolRecipe bd = u.bool_recipe(m, "bDebug"), bx = u.bool_recipe(m, "bExclusive");
                    if (!bd || !bx || bd.addr != bx.addr || bd.mask != 0x01 || bx.mask != 0x02) continue;
                    const BoolRecipe br{bx.addr, 0x04};
                    if (read_flag(p, br) || dry_) continue;   // уже выключен
                    set_flag(p, br, true);
                    const bool first = !fx_mods_.contains(m);
                    fx_mods_.emplace(m, std::make_pair(br, MyItem{m, u.slot_addr(m), u.obj_class(m)}));
                    // постоянные (виньетка здоровья, тряска) вернём при выключении; эффекты — нет (см. undo_novfx)
                    if (first && !has(n, "_Cue_")) fx_keep_on_.insert(m);
                    if (first && fx_logged_ < 20) {
                        ++fx_logged_;
                        say("без эффектов: модификатор камеры " + n + " выключен");
                    }
                }
            }
        }
    // 2) материалы на камере героя
    if (!vh(pawn)) return;
    auto co = u.prop(u.obj_class(pawn), "CameraComponent");
    const uint64_t cam = co ? p.u64(pawn + *co) : 0;
    if (!vh(cam) || !u.object_alive(cam)) return;
    auto ps = u.prop(u.obj_class(cam), "PostProcessSettings");
    if (!ps) return;
    if (cam != fx_cam_) fx_weights_.clear();   // камера другая (возрождение) — старые веса не её
    fx_cam_ = cam;
    fx_slot_ = u.slot_addr(cam), fx_cls_ = u.obj_class(cam);
    fx_bl_ = *ps + 0x758;   // FPostProcessSettings::WeightedBlendables (TArray<{float Weight; UObject* Object}>)
    info_.fx_cam = cam, info_.fx_slot = u.slot_addr(cam), info_.fx_cls = u.obj_class(cam);
    const uint64_t data = p.u64(cam + fx_bl_);
    const int32_t num = int32_t(p.u32(cam + fx_bl_ + 8));
    std::unordered_set<uint64_t> seen;   // материалы, что сейчас на камере: остальные веса помнить незачем
    for (int32_t k = 0; vh(data) && k < num && k < 64; ++k) {
        const uint64_t e = data + uint64_t(k) * 16, mat = p.u64(e + 8);
        if (!vh(mat)) continue;
        seen.insert(mat);
        const std::string n = u.obj_name(mat);
        if (has(lower(n), "outline")) continue;   // это наша же обводка
        const float w = p.f32(e);
        if (!fx_weights_.contains(mat) && std::isfinite(w)) {
            fx_weights_[mat] = w;
            if (fx_logged_ < 20) {
                ++fx_logged_;
                say(std::format("без эффектов: материал {} на камере — вес {:g} -> 0", n, w));
            }
        }
        info_.fx_kill.emplace_back(e, mat);
    }
    std::erase_if(fx_weights_, [&](const auto& kv) { return !seen.contains(kv.first); });
    if (!dry_) vfx_top_up(p, info_);
}

// Без урона от падения. Урон считает Blueprint героя (B_Character_Base_C) при приземлении: высота =
// FallingWorldApexZ (вершина полёта) − текущая высота актёра; больше порога — эффект GE_Damage_Falling.
// Кадр хозяина держит вершину на текущей высоте — при приземлении высота около нуля, урона нет.
void Trainer::apply_nofall(ue::UE& u, uint64_t pawn, bool on) {
    info_.fl_apex = info_.fl_z = 0;
    if (!on || !vh(pawn)) return;
    const uint64_t pc = u.obj_class(pawn);
    auto ao = u.prop(pc, "FallingWorldApexZ");
    if (!ao) return;
    auto [rc, rel] = u.root_recipe(pawn);
    if (!vh(rc)) return;
    info_.fl_obj = pawn, info_.fl_slot = u.slot_addr(pawn), info_.fl_cls = pc;
    info_.fl_apex = pawn + *ao;
    info_.fl_z = rc + rel + 16;   // RelativeLocation.Z (double) корневого компонента = высота актёра
    if (!dry_) fall_top_up(u.proc(), info_);
}

// Noclip: штатный режим полёта (SetMovementMode(MOVE_Flying)) и выключенные столкновения актёра
// (SetActorEnableCollision(false)) — функции движка на игровом потоке. WASD ведёт сама игра, вертикаль —
// кадр хозяина (noclip_top_up). Выключили — столкновения назад и режим «падение» (игра сама встанет на пол).
void Trainer::apply_noclip(ue::UE& u, uint64_t pawn, const TrainerOpt& opt) {
    const bool on = opt.noclip;
    Process& p = u.proc();
    info_.nc_vel = 0;
    auto call = [&](uint64_t obj, uint64_t fn, std::vector<uint8_t> parms) {
        if (vh(obj) && fn && !dry_) calls_.push_back({obj, u.obj_class(obj), fn, std::move(parms)});
    };
    auto set_mode = [&](uint64_t cm, uint8_t mode) {
        const uint64_t fn = u.find_ufunction(u.obj_class(cm), "SetMovementMode");
        auto m = u.func_param(fn, "NewMovementMode"), c = u.func_param(fn, "NewCustomMode");
        if (!fn || !m) return;
        std::vector<uint8_t> parms(16, 0);
        parms[*m] = mode;
        if (c && *c < parms.size()) parms[*c] = 0;
        call(cm, fn, std::move(parms));
    };
    auto set_collision = [&](uint64_t actor, bool en) {
        const uint64_t fn = u.find_ufunction(u.obj_class(actor), "SetActorEnableCollision");
        auto b = u.func_param(fn, "bNewActorEnableCollision");
        if (!fn || !b) return;
        std::vector<uint8_t> parms(16, 0);
        parms[*b] = en ? 1 : 0;
        call(actor, fn, std::move(parms));
    };
    auto movement = [&](uint64_t pw) -> uint64_t {
        auto co = vh(pw) ? u.prop(u.obj_class(pw), "CharacterMovement") : std::nullopt;
        const uint64_t cm = co ? p.u64(pw + *co) : 0;
        return vh(cm) && u.object_alive(cm) ? cm : 0;
    };
    // выключили или пешка сменилась (возрождение) — вернуть прежней пешке столкновения и ходьбу
    if (clip_pawn_ && (!on || clip_pawn_ != pawn)) {
        if (u.object_alive(clip_pawn_)) {
            set_collision(clip_pawn_, true);
            if (const uint64_t cm = movement(clip_pawn_)) {
                set_mode(cm, 3);   // MOVE_Falling
                if (auto fo = u.prop(u.obj_class(cm), "MaxFlySpeed"); fo && clip_fly_orig_ > 0 && !dry_)
                    p.wr<float>(cm + *fo, clip_fly_orig_);   // скорость полёта игры — как была
            }
        }
        funpatch(p, "полёт");
        clip_pawn_ = 0;
        clip_fly_orig_ = 0;
    }
    if (!on || !vh(pawn)) return;
    const uint64_t cm = movement(pawn);
    if (!cm) return;
    const uint64_t cmc = u.obj_class(cm);
    auto mo = u.prop(cmc, "MovementMode"), vo = u.prop(cmc, "Velocity"), fo = u.prop(cmc, "MaxFlySpeed");
    if (!mo || !vo) return;
    if (p.u8(cm + *mo) != 5) set_mode(cm, 5);   // MOVE_Flying
    if (auto ce = u.bool_recipe(pawn, "bActorEnableCollision"); ce && read_flag(p, ce)) set_collision(pawn, false);
    if (!clip_pawn_) {
        say("noclip: полёт и столкновения выключены");
        if (fo) clip_fly_orig_ = p.f32(cm + *fo);   // скорость полёта игры до нас
    }
    clip_pawn_ = pawn;
    info_.nc_obj = cm, info_.nc_slot = u.slot_addr(cm), info_.nc_cls = cmc;
    info_.nc_mode = cm + *mo;
    info_.nc_vel = cm + *vo;   // Velocity (3 × double)
    info_.nc_fly = fo ? cm + *fo : 0;
    info_.nc_speed = opt.clip_speed;
    info_.nc_boost = opt.clip_boost;
    info_.nc_look = opt.clip_look;
}

// Машина сквозь стены. У «Жигулей» колёсная физика: столкновения просто так не выключить — она
// провалилась бы сквозь землю. Поэтому за рулём выключаем ей физику (SetSimulatePhysics(false)) и
// столкновения актёра, а двигает её кадр хозяина: каждый кадр новое место и поворот
// K2_SetActorLocationAndRotation с телепортом (car_top_up). Выключили — физика и столкновения назад,
// машина опускается на землю сама.
void Trainer::apply_car_clip(ue::UE& u, uint64_t car, const TrainerOpt& opt) {
    Process& p = u.proc();
    info_.cc_fn = 0;
    auto call = [&](uint64_t obj, uint64_t fn, std::vector<uint8_t> parms) {
        if (vh(obj) && fn && !dry_) calls_.push_back({obj, u.obj_class(obj), fn, std::move(parms)});
    };
    auto set_bool_fn = [&](uint64_t obj, const char* fname, const char* pname, bool v) {
        const uint64_t fn = u.find_ufunction(u.obj_class(obj), fname);
        auto o = u.func_param(fn, pname);
        if (!fn || !o) return;
        std::vector<uint8_t> parms(16, 0);
        parms[*o] = v ? 1 : 0;
        call(obj, fn, std::move(parms));
    };
    if (car_clip_ && (!opt.car_clip || car_clip_ != car)) {   // выключили / вышли из машины — вернуть
        if (u.object_alive(car_clip_)) {
            set_bool_fn(car_clip_, "SetActorEnableCollision", "bNewActorEnableCollision", true);
            if (u.object_alive(car_clip_root_)) set_bool_fn(car_clip_root_, "SetSimulatePhysics", "bSimulate", true);
        }
        say("машина: физика и столкновения возвращены");
        car_clip_ = car_clip_root_ = 0;
    }
    if (!opt.car_clip || !vh(car)) return;
    auto [rc, rel] = u.root_recipe(car);
    if (!vh(rc)) return;
    const uint64_t rcc = u.obj_class(rc), cc = u.obj_class(car);
    auto ro = u.prop(rcc, "RelativeRotation");
    const uint64_t fn = u.find_ufunction(cc, "K2_SetActorLocationAndRotation");
    auto pl = u.func_param(fn, "NewLocation"), pr = u.func_param(fn, "NewRotation"), pt = u.func_param(fn, "bTeleport");
    if (!ro || !fn || !pl || !pr) return;
    if (car_clip_ != car) {
        set_bool_fn(car, "SetActorEnableCollision", "bNewActorEnableCollision", false);
        set_bool_fn(rc, "SetSimulatePhysics", "bSimulate", false);
        car_clip_ = car, car_clip_root_ = rc;
        say("машина: noclip — физика и столкновения выключены");
    }
    info_.cc_obj = car, info_.cc_slot = u.slot_addr(car), info_.cc_cls = cc;
    info_.cc_loc = rc + rel;
    info_.cc_rot = rc + *ro;
    info_.cc_fn = fn;
    info_.cc_size = std::max<uint32_t>(p.u16(fn + 0xB6), 0x100);   // UFunction::ParmsSize (с запасом)
    info_.cc_p_loc = *pl, info_.cc_p_rot = *pr, info_.cc_p_tp = pt ? *pt : 0;
    info_.nc_speed = opt.clip_speed, info_.nc_boost = opt.clip_boost, info_.nc_look = opt.clip_look;
}

// Без отдачи: сила отдачи — множитель в модификаторе «взгляда» настроек ввода. Ввод у каждого
// игрока свой (на его компьютере), так что это касается только моего прицела.
void Trainer::apply_recoil(ue::UE& u, bool on) {
    Process& p = u.proc();
    if (!on) {
        funpatch(p, "отдача");
        return;
    }
    for (uint64_t m : recoil_) {
        const MyItem owner{m, u.slot_addr(m), u.obj_class(m)};
        auto so = u.prop(owner.cls, "Settings");
        if (!so) continue;
        const uint64_t a = m + *so + 4;   // PlayerRecoilSettings: bForGamepad +0, IntensityScale +4
        const float v = p.f32(a);
        if (!std::isfinite(v) || v < 0 || v > 100) continue;   // не похоже на множитель — не трогаем
        fpatch(p, "отдача", a, owner, 1, 0.f);
    }
}

constexpr double ONE_HIT_DAMAGE = 10000.0;   // урон «с одного удара»: заведомо больше любого запаса HP
constexpr float ATTACK_RATE = 3.0f;   // во сколько раз ускоряем анимацию своего замаха

// Удары без паузы: у СВОИХ способностей атаки обнуляем «лёгкую» перезарядку. Это поле самой
// способности (GAA_Melee_Hands_C и наследники GA_Attack_Base_C), висящей на моём PlayerState,
// поэтому чужих бойцов это не касается. Выключили — вернём исходные 0.30.
void Trainer::apply_attack(ue::UE& u, bool on, bool onehit, float dmg) {
    Process& p = u.proc();
    // Урон считает расчёт эффекта по атрибуту BaseDamage МОЕГО набора боя (LyraCombatSet):
    // поле BaseDamage у оружия на урон не влияет. Здесь и «Один удар», и ползунок «Урон».
    one_hit_ok_ = false;
    if (!onehit && dmg == 1.f) {
        funpatch(p, "урон бойца");
    } else {
        for (uint64_t cs : combat_) {
            const bool ok = onehit ? attr(u, "урон бойца", cs, "BaseDamage", 1, float(ONE_HIT_DAMAGE))
                                   : attr(u, "урон бойца", cs, "BaseDamage", dmg);
            if (ok) one_hit_ok_ = true;
        }
    }
    if (!onehit) funpatch(p, "урон удара");
    if (!on) {   // удары без паузы выключены — вернуть перезарядку, темп и анимацию
        funpatch(p, "перезарядка");
        funpatch(p, "замах");
        funpatch(p, "темп");
        if (!onehit) return;
    }
    for (uint64_t a : attacks_) {
        const MyItem owner{a, u.slot_addr(a), u.obj_class(a)};
        if (onehit)   // урон удара — Double у самой способности
            if (auto bo = u.prop(owner.cls, "BaseDamage"))
                fpatch(p, "урон удара", a + *bo, owner, 1, ONE_HIT_DAMAGE, true);
        if (!on) continue;
        // темп «тикающей» способности: один замах за TickTime секунд
        if (auto to = u.prop(owner.cls, "TickTime")) {
            const uint64_t addr = a + *to;
            const double t = p.f64(addr);
            if (std::isfinite(t) && t > 0.01 && t < 10) fpatch(p, "темп", addr, owner, 1.0 / ATTACK_RATE, -1, true);
        }
        if (auto co = u.prop(owner.cls, "LightweightCooldownDuration")) {
            const uint64_t addr = a + *co;
            const float v = p.f32(addr);
            if (std::isfinite(v) && v >= 0 && v <= 100)   // похоже на длительность
                fpatch(p, "перезарядка", addr, owner, 1, 0.f);
        }
        // Темп задаёт не только перезарядка: способность доигрывает анимацию замаха и до её
        // конца не запускается снова. Ускоряем сами монтажи этой способности (RateScale).
        auto mo = u.prop(owner.cls, "Montages");
        if (!mo) continue;
        const uint64_t data = p.u64(a + *mo);
        const int n = int32_t(p.u32(a + *mo + 8));
        for (int k = 0; vh(data) && k < n && k < 8; ++k) {
            const uint64_t m = p.u64(data + uint64_t(k) * 8);
            if (!u.object_alive(m)) continue;
            const MyItem mon{m, u.slot_addr(m), u.obj_class(m)};
            auto ro = u.prop(mon.cls, "RateScale");
            if (!ro) continue;
            const float rs = p.f32(m + *ro);
            if (std::isfinite(rs) && rs > 0.01f && rs < 50.f) fpatch(p, "замах", m + *ro, mon, ATTACK_RATE);
        }
    }
}

bool Trainer::attr(ue::UE& u, const char* cat, uint64_t set, const char* name, float mult, float to) {
    Process& p = u.proc();
    if (!vh(set)) return false;
    const MyItem owner{set, u.slot_addr(set), u.obj_class(set)};
    auto o = u.prop(owner.cls, name);
    if (!o) return false;
    const uint64_t ba = set + *o + 8;   // BaseValue
    const std::string key = u.class_name(set) + "." + name;
    if (!dry_ && !fp_[cat].contains(ba)) {   // первый раз за сеанс: не наше ли это значение с прошлого раза?
        state_load();
        auto it = state_.find(key);
        if (it != state_.end() && it->is_object() && it->contains("orig") && it->contains("applied")) {
            const double orig = (*it)["orig"].get<double>(), applied = (*it)["applied"].get<double>();
            const float cur = p.f32(ba);
            if (std::isfinite(cur) && std::fabs(cur - applied) <= std::max(1e-3, std::fabs(applied) * 0.005) &&
                std::fabs(orig - applied) > 1e-3 && obj_still_alive(p, owner.obj, owner.slot, owner.cls)) {
                p.wr<float>(ba, float(orig));
                p.wr<float>(ba + 4, float(orig));
                say(std::format("{}: {:g} остался с прошлого раза (игру закрыли с тренером) — вернул {:g}", key, cur, orig));
            }
        }
    }
    bool any = false;
    for (uint32_t k : {8u, 0xCu}) {   // FGameplayAttributeData: база и текущее значение
        const uint64_t a = set + *o + k;
        const float v = p.f32(a);
        if (!std::isfinite(v) || std::fabs(v) > 1e7f) continue;
        fpatch(p, cat, a, owner, mult, to, false, true);
        any = true;
    }
    if (auto f = fp_[cat].find(ba); f != fp_[cat].end() && !dry_) {   // запомнить, что поставили поверх чего
        f->second.key = key;
        state_load();
        auto& s = state_[key];
        if (!s.is_object() || s.value("orig", -1e300) != f->second.base || s.value("applied", -1e300) != f->second.lastw) {
            s = {{"orig", f->second.base}, {"applied", f->second.lastw}};
            state_save();
        }
    }
    return any;
}

// Остальные удобства: все — обычные атрибуты GAS или числа у своих способностей.
// Трогаем только СВОЙ набор героя, СВОЮ способность взаимодействия и клеть/машину своей игры.
void Trainer::apply_extras(ue::UE& u, const TrainerOpt& opt) {
    Process& p = u.proc();
    auto off = [&](bool on, const char* cat) {
        if (!on) funpatch(p, cat);
        return on;
    };
    // --- свой набор героя ---
    if (off(opt.weight != 1.f, "груз")) attr(u, "груз", hero_, "MaxWeight", opt.weight);
    if (off(opt.luck != 1.f, "удача")) attr(u, "удача", hero_, "Luck", opt.luck);
    if (off(opt.defuse != 1.f, "обезвреж")) attr(u, "обезвреж", hero_, "DefuseRate", opt.defuse);
    if (off(opt.nobreak, "износ")) attr(u, "износ", hero_, "ItemDurabilityLoss", 1, 0.f);   // множитель износа героя
    // --- дальность взаимодействия (своя способность) ---
    if (off(opt.reach > 0, "дальность"))
        for (uint64_t a : interact_) {
            const MyItem owner{a, u.slot_addr(a), u.obj_class(a)};
            if (auto o = u.prop(owner.cls, "InteractionScanRange")) {
                const float v = p.f32(a + *o);
                if (std::isfinite(v) && v > 0 && v < 1e6f) fpatch(p, "дальность", a + *o, owner, 1, float(opt.reach));
            }
        }
    // --- клеть ---
    if (off(opt.cage_fuel, "топливо")) attr(u, "топливо", cage_, "FuelConsumptionRate", 1, 0.f);
    if (off(opt.cage_speed != 1.f, "ход клети")) attr(u, "ход клети", cage_, "MoveSpeed", opt.cage_speed);
    if (off(opt.cage_scan != 1.f, "сканер"))
        for (const char* n : {"ScannerDistance", "ScannerAccuracy", "ScannerDuration"})
            attr(u, "сканер", cage_, n, opt.cage_scan);
    // Техсостояние не «замораживаем», а подтягиваем к максимуму: его чинят и ломают по ходу игры.
    if (opt.cage_fix && vh(cage_)) {
        const uint64_t cc = u.obj_class(cage_);
        auto t = u.prop(cc, "TechnicalState"), m = u.prop(cc, "MaxTechnicalState");
        if (t && m && obj_still_alive(p, cage_, u.slot_addr(cage_), cc)) {
            const float mx = p.f32(cage_ + *m + 0xC), cur = p.f32(cage_ + *t + 0xC);
            if (std::isfinite(mx) && mx > 0 && std::isfinite(cur) && cur < mx - 0.01f && !dry_) {
                p.wr<float>(cage_ + *t + 0xC, mx);
                p.wr<float>(cage_ + *t + 8, mx);
            }
        }
    }
    // --- машина ---
    if (off(opt.veh != 1.f, "машина"))
        for (const char* n : {"DriveTorque", "Controllability"}) attr(u, "машина", veh_, n, opt.veh);
}

// Патроны без расхода: выстрел списывает патрон «стоимостью» способности стрельбы —
// LyraAbilityCost_ItemTagStack снимает Quantity со счётчика Tag (Weapon.MagazineAmmo) вещи в руках.
// У СВОИХ способностей (экземпляры на моём PlayerState; у каждого свои объекты стоимости) ставим
// Quantity = 0: игра проверяет «патронов >= 0» и снимает ноль, т. е. магазин просто не убывает.
// Шаблон класса не трогаем — иначе это задело бы и чужое оружие. Выключили — Quantity вернётся.
bool Trainer::apply_ammo_cost(ue::UE& u, bool on) {
    Process& p = u.proc();
    if (!on) {
        funpatch(p, "расход патронов");
        return false;
    }
    bool any = false;
    for (uint64_t ab : fire_) {
        const uint64_t ac = u.obj_class(ab);
        auto co = u.prop(ac, "AdditionalCosts");
        if (!co) continue;
        const uint64_t data = p.u64(ab + *co);
        const int32_t num = int32_t(p.u32(ab + *co + 8));
        for (int32_t k = 0; vh(data) && k < num && k < 8; ++k) {
            const uint64_t cost = p.u64(data + uint64_t(k) * 8);
            if (!vh(cost)) continue;
            const uint64_t cc = u.obj_class(cost);
            ue::ClassData* d = cc ? u.cls(cc) : nullptr;
            if (!d || !d->chain_has("LyraAbilityCost_ItemTagStack")) continue;
            auto qo = u.prop(cc, "Quantity"), to = u.prop(cc, "Tag");
            if (!qo || !to || !has(lower(u.fname(p.u32(cost + *to))), "ammo")) continue;   // только патроны
            const MyItem owner{cost, u.slot_addr(cost), cc};
            const float was = p.f32(cost + *qo);
            fpatch(p, "расход патронов", cost + *qo, owner, 1, 0.0);   // FScalableFloat::Value
            if (was != 0.f && cost_logged_ < 20) {   // новая способность (взяли ствол) — в журнал
                ++cost_logged_;
                say(std::format("расход патронов: {} — {:g} -> 0 за выстрел", u.class_name(ab), was));
            }
            any = true;
        }
    }
    return any;
}

// Фонарик: заряд в своём наборе героя держим полным (BaseValue и CurrentValue).
bool Trainer::keep_flashlight(ue::UE& u) {
    Process& p = u.proc();
    if (!vh(hero_)) return false;
    const MyItem owner{hero_, u.slot_addr(hero_), u.obj_class(hero_)};
    if (!obj_still_alive(p, owner.obj, owner.slot, owner.cls)) return false;
    const auto& pm = u.props(owner.cls);
    auto c = pm.find("FlashlightCharge"), m = pm.find("MaxFlashlightCharge");
    if (c == pm.end() || m == pm.end()) return false;
    const float mx = p.f32(hero_ + m->second.off + 0xC);
    if (!std::isfinite(mx) || mx <= 0 || mx > 100000) return false;
    for (uint32_t k : {8u, 0xCu}) {
        const uint64_t a = hero_ + c->second.off + k;
        const float v = p.f32(a);
        if (std::isfinite(v) && v < mx - 0.01f && !dry_) p.wr<float>(a, mx);
    }
    return true;
}

// ---------------- своё оружие: разброс, урон и патроны ----------------
// Трогаем только настройки самого экземпляра оружия В СВОИХ РУКАХ — это копия, созданная
// для меня; у чужих стволов свои экземпляры, их это не касается.
void Trainer::apply_weapon(ue::UE& u, const MyItem& w, const TrainerOpt& opt) {
    Process& p = u.proc();
    if (!obj_still_alive(p, w.obj, w.slot, w.cls)) return;
    const auto& pm = u.props(w.cls);
    auto fprop = [&](const char* n) -> uint64_t {
        auto it = pm.find(n);
        return it != pm.end() && u.fname(it->second.type) == "FloatProperty" ? w.obj + it->second.off : 0;
    };
    if (opt.nospread) {
        // Итоговый разброс = угол из кривой нагрева × общий множитель. Множители —
        // обычные float-свойства: обнуляем их, и ствол бьёт точно в прицел.
        for (const char* n : {"SpreadAngleMultiplier_Aiming", "SpreadAngleMultiplier_StandingStill",
                              "SpreadAngleMultiplier_Crouching", "SpreadAngleMultiplier_JumpingOrFalling"})
            if (const uint64_t a = fprop(n)) fpatch(p, "разброс", a, w, 1, 0.f);
        if (auto br = u.bool_recipe(w.obj, "bAllowFirstShotAccuracy"))   // первый выстрел — точно в точку
            if (!read_flag(p, br) && !dry_) {
                set_flag(p, br, true);
                first_shot_.emplace(w.obj, std::make_pair(br, w));   // было выключено — вернём
            }
    }
    if (opt.onehit) {
        if (const uint64_t a = fprop("BaseDamage")) fpatch(p, "урон", a, w, 1, ONE_HIT_DAMAGE);
    } else if (opt.dmg != 1.f) {
        if (const uint64_t a = fprop("BaseDamage")) fpatch(p, "урон", a, w, opt.dmg);
    }
    if (opt.noheat) {
        // Перегрев: у оружия игры (B_ElevatorWeaponInstance_Range_C) на максимуме нагрева ствол клинит
        // на JammedCooldownDurationSeconds (у болтомёта 7 с) — выстрел не идёт, как будто кончились
        // патроны. У СВОЕГО экземпляра флаг «клинить» выключаем, а нагрев ствола в руках держим на нуле.
        if (auto br = u.bool_recipe(w.obj, "bApplyJammedWhenReachedMaxHeat"))
            if (read_flag(p, br) && !dry_) {
                set_flag(p, br, false);
                jam_.emplace(w.obj, std::make_pair(br, w));
                say(std::format("без перегрева: {} не клинит", cls::pretty_item_name(u.class_name(w.obj))));
            }
        for (uint64_t e : equip_) {
            const uint64_t ec = u.obj_class(e);
            auto wi = u.prop(ec, "WeaponInstance"), ch = u.prop(ec, "CurrentHeat");
            if (!wi || !ch || p.u64(e + *wi) != w.obj) continue;   // этот ствол не от моего оружия
            const float h = p.f32(e + *ch);
            if (std::isfinite(h) && h > 0 && !dry_ && obj_still_alive(p, e, u.slot_addr(e), ec)) p.wr<float>(e + *ch, 0.f);
        }
    }
    const bool infammo = opt.infammo;
    if (!infammo) return;
    // Патроны: находим целые свойства со словом «ammo». «Максимум/размер» задаёт потолок,
    // остальные — счётчики, которые и держим на нём (или на самом большом, что видели).
    auto is_int = [&](const ue::Prop& pr) {
        const std::string t = u.fname(pr.type);
        return t == "IntProperty" || t == "Int16Property" || t == "ByteProperty";
    };
    auto rd_int = [&](const ue::Prop& pr) {
        return u.fname(pr.type) == "ByteProperty" ? int(p.u8(w.obj + pr.off)) : int(int32_t(p.u32(w.obj + pr.off)));
    };
    auto core = [](std::string l) {   // имя без ролевых слов: MagazineAmmo и MagazineSize -> «magazine»
        for (const char* k : {"current", "maximum", "max", "weapon", "total", "size", "capacity", "ammo", "reserve", "_"})
            for (size_t q = l.find(k); q != std::string::npos; q = l.find(k)) l.erase(q, strlen(k));
        return l;
    };
    std::vector<std::pair<std::string, int>> caps;   // потолок — ЛЮБОЕ целое свойство со «max/size/capacity»
    for (const auto& [nm, pr] : pm) {
        if (!is_int(pr)) continue;
        const std::string l = lower(nm);
        if (has(l, "max") || has(l, "size") || has(l, "capacity")) {
            const int v = rd_int(pr);
            if (v > 0 && v < 100000) caps.emplace_back(core(l), v);
        }
    }
    for (const auto& [nm, pr] : pm) {
        const std::string l = lower(nm);
        if (!has(l, "ammo") || !is_int(pr)) continue;
        if (has(l, "max") || has(l, "size") || has(l, "capacity")) continue;
        // AmmoType/AmmoMode/AmmoIndex — не счётчики: «держать максимум» насильно переключал бы их
        if (has(l, "type") || has(l, "mode") || has(l, "kind") || has(l, "index") || has(l, "class")) continue;
        const int cur = rd_int(pr);
        if (cur < 0 || cur >= 100000) continue;
        int target = 0;
        for (const auto& [cn, cv] : caps)
            if (cn == core(l)) target = std::max(target, cv);
        int& high = high_tag_[{w.obj, nm}];   // максимума нет — держим самое большое, что видели
        high = std::max(high, cur);
        target = std::max(target, high);
        if (target <= 0 || cur >= target) continue;
        if (writes_logged_ < 10) {
            ++writes_logged_;
            say(std::format("{}: {} {} -> {}", u.class_name(w.obj), nm, cur, target));
        }
        if (u.fname(pr.type) == "ByteProperty")
            p.wr<uint8_t>(w.obj + pr.off, uint8_t(std::min(target, 255)));
        else
            p.wr<int32_t>(w.obj + pr.off, target);
    }
}

// ---------------- счётчики вещи: прочность и патроны ----------------
// В FGameplayTagStackContainer два хранилища: массив Stacks (для сети) и карта тег->счётчик,
// по которой игра и считает. Карта — главная, в массиве бывают дубликаты; пишем в оба.
// Возвращает 1, если у вещи есть прочность.
int Trainer::keep_whole(ue::UE& u, const MyItem& it, bool dura, bool ammo) {
    Process& p = u.proc();
    if (!obj_still_alive(p, it.obj, it.slot, it.cls)) return 0;   // вещь уже выбросили/израсходовали
    auto so = u.prop(it.cls, "StatTags");
    if (!so) return 0;
    const uint64_t base = it.obj + *so;
    std::vector<uint8_t> body(CONTAINER_SPAN);
    if (!p.read(base, body.data(), body.size())) return 0;

    struct Slot {
        std::string tag;
        uint64_t addr;
        int val;
        bool in_map;
    };
    std::vector<Slot> slots;
    std::string all_tags;   // для разведки (--god-test): что вообще за счётчики у вещи
    for (size_t off = 0; off + 16 <= body.size(); off += 8) {
        uint64_t ptr;
        uint32_t num, max;
        if (!array_at(body, off, ptr, num, max, TAG_ARRAY_LIMIT)) continue;
        // Что это за массив — Stacks или карта — решаем по содержимому: у верной раскладки
        // почти в каждом элементе на месте имени лежит тег вида «A.B.C». Иначе можно
        // записать счётчик в чужое поле и испортить данные.
        const TagLayout* best = nullptr;
        uint32_t best_score = 0;
        std::vector<uint8_t> arr;
        for (const TagLayout& L : LAYOUTS) {
            arr.assign(size_t(num) * L.stride, 0);
            if (!p.read(ptr, arr.data(), arr.size())) continue;
            uint32_t score = 0;
            for (uint32_t k = 0; k < num; ++k) {
                uint32_t idx;
                memcpy(&idx, arr.data() + size_t(k) * L.stride + L.name_off, 4);
                const std::string& nm = u.fname(idx);
                if (nm.size() > 8 && has(nm, ".")) ++score;
            }
            if (score > best_score) best_score = score, best = &L;
        }
        if (!best || !best_score || best_score * 2 < num) continue;   // не похоже на контейнер тегов
        const bool is_map = best->stride == 20;
        arr.assign(size_t(num) * best->stride, 0);
        if (!p.read(ptr, arr.data(), arr.size())) continue;
        for (uint32_t k = 0; k < num; ++k) {
            uint32_t idx;
            int32_t cnt;
            memcpy(&idx, arr.data() + size_t(k) * best->stride + best->name_off, 4);
            memcpy(&cnt, arr.data() + size_t(k) * best->stride + best->count_off, 4);
            if (cnt < 0 || cnt >= 100000) continue;   // ноль нужен: пустой магазин тоже добиваем
            const std::string& nm = u.fname(idx);
            if (nm.size() < 4 || !has(nm, ".")) continue;
            if (!dur_idx_ && nm == TAG_DUR) dur_idx_ = idx;   // для прослойки износа
            if (dry_ && is_map) all_tags += std::format("{}={} ", nm, cnt);
            slots.push_back({nm, ptr + uint64_t(k) * best->stride + best->count_off, cnt, is_map});
        }
    }
    if (dry_ && !all_tags.empty()) say("  " + item_name(u, it.obj) + ": " + all_tags);
    if (slots.empty()) return 0;

    // Текущее значение по тегу. Выстрел и износ игра считает от ПЕРВОЙ записи массива Stacks
    // (ищет её по порядку, вычитает и копирует в карту), поэтому она главная; карта — запасной путь.
    auto map_val = [&](const std::string& tag) {
        for (const auto& s : slots)
            if (!s.in_map && s.tag == tag) return s.val;
        for (const auto& s : slots)
            if (s.in_map && s.tag == tag) return s.val;
        return 0;
    };
    // поднять все места с этим тегом до target
    auto raise = [&](const std::string& tag, int target) {
        if (target <= 0) return;
        if (!obj_still_alive(p, it.obj, it.slot, it.cls)) return;   // последняя сверка перед записью
        for (const auto& s : slots) {
            if (s.tag != tag) continue;
            const int32_t was = int32_t(p.u32(s.addr));
            if (was >= target) continue;
            const bool is_ammo = has(lower(tag), "ammo");
            if (is_ammo ? ammo_logged_ < 12 : writes_logged_ < 10) {
                ++(is_ammo ? ammo_logged_ : writes_logged_);
                say(std::format("{}: {} {} -> {} ({:#x})", item_name(u, it.obj), tag, was, target, s.addr));
            }
            p.wr<int32_t>(s.addr, target);
        }
    };

    // ---- прочность ----
    int have_dur = 0;
    for (const auto& s : slots)
        if (s.tag == TAG_DUR) have_dur = 1;
    if (have_dur) {
        const int cur = map_val(TAG_DUR);
        int& high = high_[it.obj];
        if (cur > 0) high = std::max(high, cur);
        int seen = 0;   // самое большое среди всех копий (старые копии в массиве хранят прежнюю прочность)
        for (const auto& s : slots)
            if (s.tag == TAG_DUR) seen = std::max(seen, s.val);
        const int target = std::max({map_val(TAG_MAX), high, def_durability(u, it.obj), seen});
        if (dry_)
            say(std::format("  {} — прочность {} -> {}", item_name(u, it.obj), cur, target));
        if (!dry_ && dura) raise(TAG_DUR, target);
        if (info_.list.size() < 8)
            info_.list.push_back({item_name(u, it.obj), dura && !dry_ ? std::max(cur, target) : cur, std::max(target, cur)});
    }

    // ---- патроны ----
    // Тег с «max/size» в имени задаёт потолок, остальные «ammo» — счётчики.
    if (ammo && !dry_) {
        auto core = [](std::string l) {   // имя без ролевых слов: MagazineAmmo и MagazineSize -> «magazine»
            for (const char* k : {"maximum", "max", "size", "capacity", "current", "total", "ammo", "reserve", "weapon", "_", "."})
                for (size_t q = l.find(k); q != std::string::npos; q = l.find(k)) l.erase(q, strlen(k));
            return l;
        };
        std::vector<std::pair<std::string, int>> caps;   // потолок — ЛЮБОЙ тег со «max/size/capacity»
        for (const auto& s : slots) {
            if (!s.in_map) continue;
            const std::string l = lower(s.tag);
            if (has(l, "max") || has(l, "size") || has(l, "capacity")) caps.emplace_back(core(l), s.val);
        }
        std::unordered_set<std::string> done;
        for (const auto& s : slots) {
            const std::string l = lower(s.tag);
            if (!has(l, "ammo") || has(l, "max") || has(l, "size") || has(l, "capacity")) continue;
            if (!done.insert(s.tag).second) continue;
            int target = 0;
            for (const auto& [cn, cv] : caps)
                if (cn == core(l)) target = std::max(target, cv);
            int& high = high_tag_[{it.obj, s.tag}];
            high = std::max(high, map_val(s.tag));
            raise(s.tag, std::max(target, high));
        }
    }
    return have_dur;
}

void Trainer::tick(ue::UE& u, const std::vector<ue::UE::SlotRaw>& table, uint64_t pc, uint64_t pawn, uint64_t ps,
                   const TrainerOpt& opt, double now) {
    info_.god = opt.god;
    info_.nobreak = opt.nobreak;
    info_.nospread = opt.nospread;
    info_.infammo = opt.infammo;
    report_.clear();
    if (!opt.god && !opt.need_hp) {
        info_.hp_cur = info_.hp_max = info_.hp_obj = info_.hp_slot = info_.hp_cls = 0;
        hp_set_ = 0;
    } else if (!opt.god) {
        find_hp(u, table, pawn, ps);   // только знать своё HP (автолечение), ничего не пишем
    } else {
        find_hp(u, table, pawn, ps);
        if (dry_)
            say(info_.hp_cur ? std::format("своё HP: {:.0f} / {:.0f} (адрес {:#x})", u.proc().f32(info_.hp_cur),
                                           u.proc().f32(info_.hp_max), info_.hp_cur)
                             : std::string("свой набор здоровья не найден"));
        else
            god_top_up(u.proc(), info_);
    }
    apply_move(u, pawn, opt);
    apply_novfx(u, pc, pawn, opt.novfx);
    apply_nofall(u, pawn, opt.nofall);
    apply_noclip(u, pawn, opt);
    apply_car_clip(u, car_, opt);
    apply_fun(u, table, pc, pawn, ps, opt, now);
    apply_recoil(u, opt.norecoil);
    apply_attack(u, opt.fastattack, opt.onehit, opt.dmg);
    const bool cost_ok = apply_ammo_cost(u, opt.infammo);
    apply_extras(u, opt);
    const bool light_ok = opt.flashlight && keep_flashlight(u);
    if (!opt.nospread) {
        funpatch(u.proc(), "разброс");
        undo_first_shot(u.proc());
    }
    if (!opt.noheat) undo_jam(u.proc());
    if (opt.dmg == 1.f && !opt.onehit) funpatch(u.proc(), "урон");
    const bool need_stuff = opt.nobreak || opt.nospread || opt.infammo || opt.noheat || opt.dmg != 1.f || opt.onehit || dry_;
    apply_wear(u, table, opt.nobreak);
    auto make_note = [&] {
        std::string note;
        auto add = [&](const std::string& s) { note += (note.empty() ? "" : " · ") + s; };
        if (opt.god) add(info_.hp_cur ? "бессмертие" : "бессмертие: свой персонаж не найден");
        if (opt.nobreak) add(std::format("прочность: {}{}", info_.items, wear::installed() ? " (не тратится)" : ""));
        if (opt.nospread) add("без разброса");
        if (opt.norecoil) add(recoil_.empty() ? "отдача: не найдена" : "без отдачи");
        if (opt.infammo) add(cost_ok ? "патроны не тратятся" : "патроны");
        if (opt.noheat) add("без перегрева");
        if (opt.dmg != 1.f) add(std::format("урон ×{:g}", opt.dmg));
        if (opt.speed != 1.f) add(std::format("бег ×{:g}", opt.speed));
        if (opt.jump != 1.f) add(std::format("прыжок ×{:g}", opt.jump));
        if (opt.noslow) add(info_.cr_speed ? "без замедлений" : "без замедлений: набор существа не найден");
        if (opt.novfx) add("без эффектов");
        if (opt.nofall) add(info_.fl_apex ? "без урона от падения" : "без урона от падения: не найдено");
        if (opt.noclip) add(clip_pawn_ ? "полёт" : "полёт: пешка не найдена");
        if (opt.car_clip && car_) add(car_clip_ ? "машина сквозь стены" : "машина: не получилось");
        if (opt.flashlight) add(light_ok ? "фонарик" : "фонарик: не найден");
        if (opt.chaos_fx >= 0) add(std::string("хаос: ") + CHAOS_NAMES[opt.chaos_fx]);
        if (opt.scale != 1.f) add(scale_pawn_ ? std::format("размер ×{:g}", opt.scale) : "размер: недоступен");
        if (opt.ceiling) add(ceil_cm_ ? "потолок" : "потолок: отрицательная гравитация");
        if (opt.ice) add("каток");
        if (opt.gravity != 1.f && !opt.ceiling) add(std::format("гравитация ×{:g}", opt.gravity));
        if (opt.anim != 1.f) add(std::format("анимации ×{:g}", opt.anim));
        if (opt.vampire || opt.hedgehog || opt.kick || opt.boom) add(creature_ ? "драка" : "драка: набор существа не найден");
        if (opt.third) add(camsw_ ? "третье лицо" : "третье лицо: способность не найдена");
        if (opt.fov > 0) add(cam_modes_.empty() ? "обзор: режимы камеры не найдены" : std::format("обзор {:g}°", opt.fov));
        if (opt.fastattack) add(attacks_.empty() ? "удары: способность не найдена" : "быстрые удары");
        if (opt.onehit) add(one_hit_ok_ ? "один удар" : "один удар: набор боя не найден");
        else if (opt.dmg != 1.f && !one_hit_ok_) add("урон: набор боя не найден");
        if ((opt.nospread || opt.infammo || opt.noheat) && weapons_.empty()) note += " (оружия в руках нет)";
        return note;
    };
    if (!need_stuff) {
        items_.clear();
        weapons_.clear();
        high_.clear();
        high_tag_.clear();
        info_.items = info_.weapons = 0;
        info_.list.clear();
        info_.weapon.clear();
        info_.note = make_note();
        return;
    }
    const bool want_gun = opt.infammo || opt.noheat || opt.nospread;
    if (now - t_items_ > (want_gun && weapons_.empty() ? 0.45 : 2.0)) {   // список своих вещей меняется редко — раз в 2 с
        t_items_ = now;
        const size_t was = items_.size(), was_w = weapons_.size();
        my_stuff(u, table, pc, pawn, ps, items_, weapons_);
        std::unordered_map<uint64_t, int> keep;   // помним максимум только для живых вещей
        for (const auto& m : items_)
            if (auto it = high_.find(m.obj); it != high_.end()) keep.emplace(m.obj, it->second);
        high_.swap(keep);
        if (items_.size() != was || weapons_.size() != was_w)
            say(std::format("своих вещей: {}, своего оружия: {}", items_.size(), weapons_.size()));
    }
    int n = 0;
    info_.list.clear();
    for (const auto& it : items_) n += keep_whole(u, it, opt.nobreak, opt.infammo);
    info_.items = n;
    // Магазин — у вещи, из которой сделано оружие в руках (Instigator экземпляра снаряжения). Если её
    // нет в списке своих вещей (он обновляется раз в 2 с), добиваем патроны напрямую через неё.
    if (opt.infammo)
        for (const auto& w : weapons_) {
            if (!obj_still_alive(u.proc(), w.obj, w.slot, w.cls)) continue;
            auto io = u.prop(w.cls, "Instigator");
            const uint64_t item = io ? u.proc().u64(w.obj + *io) : 0;
            if (!vh(item) || std::any_of(items_.begin(), items_.end(), [&](const MyItem& m) { return m.obj == item; }))
                continue;
            keep_whole(u, MyItem{item, u.slot_addr(item), u.obj_class(item)}, false, true);
        }
    info_.weapon.clear();
    if (!weapons_.empty() && obj_still_alive(u.proc(), weapons_[0].obj, weapons_[0].slot, weapons_[0].cls))
        info_.weapon = cls::pretty_item_name(u.class_name(weapons_[0].obj));
    if (opt.nospread || opt.infammo || opt.noheat || opt.dmg != 1.f || opt.onehit)
        for (const auto& w : weapons_) apply_weapon(u, w, opt);
    info_.weapons = int(weapons_.size());

    info_.note = make_note();
}
