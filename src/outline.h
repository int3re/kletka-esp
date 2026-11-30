// Обводка силуэтов ШТАТНЫМ пост-процессом игры (PP_OutlineExtended): через
// frida-core внедряется маленький агент, который на ИГРОВОМ ПОТОКЕ вызывает
// SetCustomDepthStencilValue/SetRenderCustomDepth через UObject::ProcessEvent.
// Только своя PvE-сессия (Redpoint EOS AntiCheat в онлайне с чужим хостом!).
#pragma once
#include <functional>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct OutlineInit {
    uint32_t pid = 0;
    uint64_t process_event = 0, fn_depth = 0, fn_stencil = 0, guobj = 0;
};

class Outliner {
public:
    Outliner();
    ~Outliner();
    Outliner(const Outliner&) = delete;
    Outliner& operator=(const Outliner&) = delete;

    bool start(const OutlineInit& init, std::string& err);
    bool ok() const { return ok_; }
    std::string status() const;

    using Comp = std::pair<uint64_t, uint64_t>;   // (компонент, его класс)
    // ловушки: обвести новые, снять с выпавших (тип скрыт в меню / заготовка спрятана)
    int sync_traps(const std::vector<Comp>& live, int stencil = 3);
    // предметы/контейнеры: меш -> (класс, группа обводки)
    int sync_items(const std::map<uint64_t, std::pair<uint64_t, int>>& live);
    // оружие в руках занял адрес, который мы когда-то обводили, — снять нашу обводку
    int scrub(const std::vector<Comp>& meshes);
    void clear();                  // снять всё, что обводили
    // вызвать UFunction у объекта на игровом потоке (только внутренний режим; снаружи — false)
    // guard — объект из параметров, который тоже должен быть жив в момент вызова (0 — нет)
    bool call(uint64_t obj, uint64_t cls, uint64_t fn, const std::vector<uint8_t>& parms, uint64_t guard = 0,
              uint64_t guard_cls = 0);
    // то же, но с номером задания: потом можно забрать буфер параметров вместе с результатом.
    // Пустой результат — вызова не было (объект исчез).
    uint32_t call_id(uint64_t obj, uint64_t cls, uint64_t fn, const std::vector<uint8_t>& parms, uint64_t guard = 0,
                     uint64_t guard_cls = 0);
    bool take_result(uint32_t id, std::vector<uint8_t>& out);
    void stop(bool restore = true);
    bool touched(uint64_t m) const { return touched_.contains(m); }
    // уже обведён нами (по нашей памяти) — и забыть: следующая синхронизация включит обводку заново
    bool applied(uint64_t c) const { return items_.contains(c) || applied_.contains(c); }
    void forget(uint64_t c) {
        items_.erase(c);
        applied_.erase(c);
    }
    size_t pending() const;   // заданий ещё не выполнено (пока очередь не пуста — живое состояние не сверяем)

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
    bool ok_ = false;
    std::unordered_map<uint64_t, uint64_t> applied_;                    // ловушки: comp -> class
    std::unordered_map<uint64_t, std::pair<uint64_t, int>> items_;      // mesh -> (class, stencil)
    std::unordered_map<uint64_t, uint64_t> touched_;                    // всё, что когда-либо обводили
    int trap_stencil_ = -1;                                             // номер обводки ловушек
};

// Внутренний режим (outline_native.cpp): сколько заданий хук выполнил на игровом потоке и самая
// долгая порция — для журнала нагрузки DLL. reset — обнулить после чтения.
struct HookStats {
    uint64_t jobs = 0;
    double max_slice_ms = 0;
    size_t pending = 0;
};
HookStats hook_stats(bool reset);

// Вызвать функцию движка на игровом потоке из любого потока (кадр хозяина): то же задание, что
// Outliner::call, но без объекта Outliner. Только внутренний режим и только пока хук ProcessEvent жив.
bool pe_post(uint64_t obj, uint64_t cls, uint64_t fn, const std::vector<uint8_t>& parms);
// То же, но прямо перед вызовом на игровом потоке проверить ещё и объект из параметров (guard) — жив ли он.
bool pe_post_guard(uint64_t obj, uint64_t cls, uint64_t fn, const std::vector<uint8_t>& parms, uint64_t guard, uint64_t guard_cls);
// То же, но сразу после вызова, на игровом потоке, выполнить after(parms) — в parms уже результат.
// Из after можно сразу звать функции движка через pe_now (только оттуда: это игровой поток).
bool pe_post_then(uint64_t obj, uint64_t cls, uint64_t fn, std::vector<uint8_t> parms,
                  std::function<void(std::vector<uint8_t>&)> after);
void pe_now(uint64_t obj, uint64_t cls, uint64_t fn, void* parms);
