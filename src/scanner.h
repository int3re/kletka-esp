// Сканер: свой поток. Раз в ~0.5 с читает таблицу объектов движка ПАЧКАМИ
// (весь GUObjectArray — несколько чтений по чанку), классифицирует только
// ИЗМЕНИВШИЕСЯ слоты, держит кэш по объектам и публикует «снимок» для отрисовки.
// Здесь же обводка (Frida), учёт подобранного, журнал забегов и F9-дамп.
#pragma once
#include "settings.h"
#include "snapshot.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

class Scanner {
public:
    struct Options {
        bool outline_allowed = true;   // false — никакой инъекции (тест сканера)
        double tick_s = 0.5;
        bool internal = false;         // мы внутри процесса игры (внедрённый DLL)
    };
    Scanner(SharedSettings& cfg, Options opt);
    ~Scanner();

    void start();
    void stop();   // снимает обводку и ждёт поток
    std::shared_ptr<const Snapshot> snapshot() const;
    void request_dump() { ++dump_req_; }
    // телепорт своей пешки (внутренний режим: вызов K2_TeleportTo на игровом потоке)
    void request_teleport(const V3& to) {
        std::lock_guard lk(tp_m_);
        tp_to_ = to;
        tp_req_ = true;
    }
    // магнит: перенести лежащую вещь (внутренний режим, свой хост: K2_SetActorLocation на игровом потоке)
    void request_move(uint64_t obj, const V3& to) {
        std::lock_guard lk(tp_m_);
        if (moves_.size() < 8) moves_.push_back({obj, to});
    }
    // автоподбор: собрать вещь ШТАТНОЙ функцией игры (AddPickupToInventory), ничего не двигая
    void request_pick(uint64_t obj) {
        std::lock_guard lk(tp_m_);
        for (uint64_t o : picks_)
            if (o == obj) return;
        if (picks_.size() < 8) picks_.push_back(obj);
    }

    // статистика последнего тика (для теста сканера)
    struct TickInfo {
        double ms = 0;
        double p1 = 0, p2 = 0, hl = 0, snap = 0;   // таблица / объекты / обводка / снимок
        size_t objects = 0, changed = 0, classes = 0;
        double resolve_ms = 0;      // поиск таблиц движка при подключении
        bool resolve_fast = false;  // GNames найден быстрым путём
    };
    TickInfo last_tick() const;

private:
    void run();
    void publish(std::shared_ptr<Snapshot> s);

    SharedSettings& shared_;
    Options opt_;
    std::thread th_;
    std::atomic<bool> stop_{false};
    std::atomic<int> dump_req_{0};
    std::mutex tp_m_;
    V3 tp_to_;
    bool tp_req_ = false;
    std::vector<std::pair<uint64_t, V3>> moves_;
    std::vector<uint64_t> picks_;
    uint64_t fn_setloc_ = 0, fn_tp_ = 0, actor_cls_ = 0;   // ищутся один раз (обход всей таблицы)
    // штатный подбор: статика PickupableExtendStatics + Actor::K2_DestroyActor
    uint64_t pick_cdo_ = 0, pick_cls_ = 0, fn_getpick_ = 0, fn_addpick_ = 0, fn_destroy_ = 0;
    bool pick_looked_ = false;
    uint64_t fn_invsize_ = 0;
    int inv_size_done_ = -1;   // какой размер уже применили
    struct PickWait {   // вещь ждёт двух ответов игры: её IPickupable и номер свободного слота
        uint32_t id_pick = 0, id_slot = 0;
        uint64_t obj = 0;
        double t = 0;
        bool got_pick = false, got_slot = false;
        std::vector<uint8_t> r_pick, r_slot;
    };
    std::vector<PickWait> pick_wait_;
    std::unordered_map<uint64_t, double> picked_;   // недавно подобранные: второй запрос не даст копию
    uint64_t inv_ = 0, fn_freeslot_ = 0;           // свой инвентарь (ищется раз в 5 с) и GetNextFreeSlot
    double inv_t_ = -1e9;
    std::string tp_note_;
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::shared_ptr<const Snapshot> snap_;
    TickInfo tick_;
};

// окно игры: клиентская область в экранных координатах
bool game_client_rect(DWORD pid, int& x, int& y, int& w, int& h);
// то же, но с запоминанием окна (перебор окон — только когда окно пропало)
bool game_rect_cached(HWND& hw, DWORD pid, int& x, int& y, int& w, int& h);
