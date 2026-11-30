// Обводка силуэтов ИЗНУТРИ игры: вместо агента Frida — свой хук UObject::ProcessEvent.
// Класс и его методы те же, что у внешней версии (outline.cpp), поэтому сканер не меняется:
// каждый exe/dll линкует только одну реализацию.
//
// Задания копятся в очереди, а выполняются ТОЛЬКО на игровом потоке — внутри нашего хука,
// как и у Frida-агента: тогда движок сам пометит рендер-состояние грязным.
#include "outline.h"

#include "common.h"

#include <MinHook.h>

#include <atomic>
#include <deque>
#include <functional>
#include <mutex>

namespace {

constexpr uint32_t DEAD_FLAGS = (1u << 21) | (1u << 28);   // Garbage | Unreachable
// Задания выполняются порциями не чаще раза в SLICE_MS: каждое включение обводки — это пересборка
// рендер-состояния меша в конце кадра игры. Этаж — это сотни мешей, и все разом дали бы рывок
// в одном кадре; порциями обводка появляется за доли секунды, а кадр не проседает.
constexpr size_t JOBS_PER_SLICE = 32;
constexpr double SLICE_MS = 4.0;

using PeFn = void(__fastcall*)(void*, void*, void*);
PeFn o_pe = nullptr;

struct Job {
    uint64_t obj, cls;
    int value;
    bool stencil;                 // true — номер группы, false — включить/выключить обводку
    uint64_t fn = 0;              // != 0 — вызвать эту функцию с parms (телепорт и т. п.)
    std::vector<uint8_t> parms;
    uint32_t id = 0;              // != 0 — сохранить parms после вызова: там и результат
    // Объект из ПАРАМЕТРОВ (не тот, у кого зовём): статические функции зовутся у шаблона класса,
    // а вещь передаётся параметром — её тоже надо проверить прямо перед вызовом на игровом потоке.
    uint64_t guard = 0, guard_cls = 0;
    std::function<void(std::vector<uint8_t>&)> after;   // продолжение на игровом потоке, с результатом в parms
};

// Чтение чужой памяти внутри процесса: битый указатель не должен нас уронить.
bool safe_read(const void* src, void* dst, size_t n) {
    __try {
        memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

template <class T>
T rd(uint64_t a) {
    T v{};
    if (!a) return v;
    safe_read(reinterpret_cast<const void*>(a), &v, sizeof(T));
    return v;
}

struct Agent {
    uint64_t pe = 0, fd = 0, fs = 0, guobj = 0;
    std::atomic<bool> live{false};
    std::atomic<uint32_t> pending{0};
    std::atomic<DWORD> game_tid{0};
    std::atomic<bool> busy{false};
    std::atomic<bool> rush{false};   // снимаем обводку перед выгрузкой — без пауз между порциями
    std::mutex m;
    std::deque<Job> q;
    std::mutex rm;   // ответы — под своим замком: сканер, кладущий задания, не задерживает игру
    std::unordered_map<uint32_t, std::vector<uint8_t>> results;   // номер задания -> parms после вызова
    std::atomic<uint32_t> next_id{1};
    int64_t last_slice = 0, slice_ticks = 0;   // QueryPerformanceCounter
    std::atomic<uint64_t> jobs_done{0};          // для журнала нагрузки (пишет только игровой поток)
    std::atomic<int64_t> max_slice{0};           // самая долгая порция, тики QPC
    // определение игрового потока по числу вызовов (запасной путь)
    std::mutex cm;
    std::vector<std::pair<DWORD, int>> counts;
    double detect_until = 0;

    bool alive(uint64_t obj, uint64_t cls) const {
        if (!obj || rd<uint64_t>(obj + 0x10) != cls) return false;   // класс не сменился
        const uint32_t idx = rd<uint32_t>(obj + 0xC);
        const uint64_t objects = rd<uint64_t>(guobj);
        const uint64_t chunk = objects ? rd<uint64_t>(objects + uint64_t(idx >> 16) * 8) : 0;
        if (!chunk) return false;
        const uint64_t item = chunk + uint64_t(idx & 0xFFFF) * 24;
        return rd<uint64_t>(item + 8) == obj && !(rd<uint32_t>(item + 4) & DEAD_FLAGS);   // слот всё ещё наш
    }

    // пора ли следующей порции (вызывается только когда задания есть)
    bool slice_due() {
        if (rush.load(std::memory_order_relaxed)) return true;
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        if (!slice_ticks) {
            LARGE_INTEGER f;
            QueryPerformanceFrequency(&f);
            slice_ticks = int64_t(double(f.QuadPart) * SLICE_MS / 1000.0);
        }
        if (t.QuadPart - last_slice < slice_ticks) return false;
        last_slice = t.QuadPart;
        return true;
    }

    void run_jobs() {
        std::vector<Job> batch;
        {
            // Игровой поток не ждёт сканер: замок занят — возьмём задания при следующем вызове
            std::unique_lock lk(m, std::try_to_lock);
            if (!lk.owns_lock()) return;
            size_t n = std::min(q.size(), rush.load(std::memory_order_relaxed) ? size_t(4096) : JOBS_PER_SLICE);
            while (n < q.size() && n && q[n].obj == q[n - 1].obj) ++n;   // пару «номер + включить» не разрываем
            batch.assign(std::make_move_iterator(q.begin()), std::make_move_iterator(q.begin() + n));
            q.erase(q.begin(), q.begin() + n);
            pending.store(uint32_t(q.size()), std::memory_order_relaxed);
        }
        LARGE_INTEGER ts;
        QueryPerformanceCounter(&ts);
        alignas(16) uint8_t parms[16];
        std::vector<std::pair<uint32_t, std::vector<uint8_t>>> done;   // ответы — одним заходом в конце
        for (Job& j : batch) {
            if (!alive(j.obj, j.cls) || (j.guard && !alive(j.guard, j.guard_cls))) {
                if (j.id) done.emplace_back(j.id, std::vector<uint8_t>{});   // вызова не было — пустой ответ
                continue;
            }
            if (j.fn) {   // произвольная функция движка — параметры подготовил сканер по рефлексии
                o_pe(reinterpret_cast<void*>(j.obj), reinterpret_cast<void*>(j.fn), j.parms.data());
                if (j.after) j.after(j.parms);
                if (j.id) done.emplace_back(j.id, std::move(j.parms));   // результат лежит в том же буфере
                continue;
            }
            memset(parms, 0, sizeof parms);
            if (j.stencil) {
                const int32_t v = j.value;
                memcpy(parms, &v, 4);
                o_pe(reinterpret_cast<void*>(j.obj), reinterpret_cast<void*>(fs), parms);
            } else {
                parms[0] = j.value ? 1 : 0;
                o_pe(reinterpret_cast<void*>(j.obj), reinterpret_cast<void*>(fd), parms);
            }
        }
        if (!done.empty()) {
            std::lock_guard lk(rm);
            if (results.size() + done.size() > 64) results.clear();   // забытые ответы не копим
            for (auto& [id, v] : done) results[id] = std::move(v);
        }
        LARGE_INTEGER te;
        QueryPerformanceCounter(&te);
        jobs_done.fetch_add(batch.size(), std::memory_order_relaxed);
        if (te.QuadPart - ts.QuadPart > max_slice.load(std::memory_order_relaxed))
            max_slice.store(te.QuadPart - ts.QuadPart, std::memory_order_relaxed);
    }

    void sample_thread() {   // кто чаще всех зовёт ProcessEvent — тот и игровой поток
        if (now_s() > detect_until) {
            std::lock_guard lk(cm);
            DWORD best = 0;
            int bc = -1;
            for (auto [t, c] : counts)
                if (c > bc) bc = c, best = t;
            if (best) game_tid.store(best, std::memory_order_relaxed);
            detect_until = now_s() + 1e9;   // больше не считаем
            return;
        }
        std::unique_lock lk(cm, std::try_to_lock);   // не тормозим игру
        if (!lk.owns_lock()) return;
        const DWORD t = GetCurrentThreadId();
        for (auto& [tt, c] : counts)
            if (tt == t) {
                ++c;
                return;
            }
        if (counts.size() < 32) counts.emplace_back(t, 1);
    }
};

Agent g_agent;

// Зовётся на КАЖДЫЙ вызов скриптов игры (десятки тысяч в секунду), поэтому обычный путь —
// пара атомарных чтений: заданий нет — сразу дальше, номер потока даже не спрашиваем.
void __fastcall hk_process_event(void* obj, void* fn, void* parms) {
    Agent& a = g_agent;
    if (a.live.load(std::memory_order_relaxed)) {
        const DWORD gt = a.game_tid.load(std::memory_order_relaxed);
        if (!gt) {
            a.sample_thread();
        } else if (a.pending.load(std::memory_order_relaxed) && GetCurrentThreadId() == gt &&
                   !a.busy.exchange(true, std::memory_order_acquire)) {
            if (a.slice_due()) a.run_jobs();
            a.busy.store(false, std::memory_order_release);
        }
    }
    o_pe(obj, fn, parms);
}

void push(std::vector<Job>&& jobs) {
    if (jobs.empty()) return;
    std::lock_guard lk(g_agent.m);
    g_agent.q.insert(g_agent.q.end(), std::make_move_iterator(jobs.begin()), std::make_move_iterator(jobs.end()));
    if (g_agent.q.size() > 200000) g_agent.q.erase(g_agent.q.begin(), g_agent.q.begin() + 100000);
    g_agent.pending.store(uint32_t(g_agent.q.size()), std::memory_order_relaxed);
}

std::vector<Job> make(const std::vector<Outliner::Comp>& items, int stencil, bool on) {
    std::vector<Job> out;
    out.reserve(items.size() * 2);
    for (auto [o, c] : items) {
        if (!o || !c) continue;
        if (on) out.push_back({o, c, stencil, true, 0, {}});
        out.push_back({o, c, on ? 1 : 0, false, 0, {}});
    }
    return out;
}

}  // namespace

struct Outliner::Impl {
    bool hooked = false;
};

Outliner::Outliner() : d_(std::make_unique<Impl>()) {}
Outliner::~Outliner() { stop(true); }

bool Outliner::start(const OutlineInit& in, std::string& err) {
    if (!in.process_event || !in.fn_depth || !in.fn_stencil || !in.guobj) {
        err = "не найдены функции движка";
        return false;
    }
    const MH_STATUS st = MH_Initialize();   // мог быть уже запущен хуком отрисовки
    if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) {
        err = "MinHook не запустился";
        return false;
    }
    g_agent.pe = in.process_event;
    g_agent.fd = in.fn_depth;
    g_agent.fs = in.fn_stencil;
    g_agent.guobj = in.guobj;
    g_agent.game_tid.store(0, std::memory_order_relaxed);
    g_agent.counts.clear();
    g_agent.detect_until = now_s() + 0.4;
    void* target = reinterpret_cast<void*>(in.process_event);
    if (MH_CreateHook(target, &hk_process_event, reinterpret_cast<void**>(&o_pe)) != MH_OK ||
        MH_EnableHook(target) != MH_OK) {
        err = "не удалось перехватить ProcessEvent";
        return false;
    }
    d_->hooked = true;
    g_agent.live.store(true, std::memory_order_relaxed);
    ok_ = true;
    return true;
}

size_t Outliner::pending() const { return g_agent.pending.load(std::memory_order_relaxed); }

std::string Outliner::status() const {
    if (!ok_) return "выкл";
    return g_agent.game_tid.load(std::memory_order_relaxed) ? "вкл (свой хук)" : "ищу игровой поток…";
}

int Outliner::sync_traps(const std::vector<Comp>& live, int stencil) {
    if (!ok_) return 0;
    std::unordered_map<uint64_t, uint64_t> want;
    for (auto [c, k] : live)
        if (k) want[c] = k;
    std::vector<Comp> gone, fresh;
    for (auto it = applied_.begin(); it != applied_.end();) {
        if (!want.contains(it->first)) {
            gone.emplace_back(it->first, it->second);
            it = applied_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto [c, k] : want)
        if (!applied_.contains(c)) fresh.emplace_back(c, k);
    if (stencil != trap_stencil_) {   // номер обводки сменили — переписать его и уже обведённым
        for (auto [c, k] : applied_) fresh.emplace_back(c, k);
        trap_stencil_ = stencil;
    }
    std::vector<Job> jobs = make(gone, 0, false), on = make(fresh, stencil, true);
    jobs.insert(jobs.end(), std::make_move_iterator(on.begin()), std::make_move_iterator(on.end()));
    push(std::move(jobs));
    for (auto [c, k] : fresh) applied_[c] = touched_[c] = k;
    return int(fresh.size());
}

int Outliner::sync_items(const std::map<uint64_t, std::pair<uint64_t, int>>& live) {
    if (!ok_) return 0;
    std::vector<Comp> removed;
    for (auto it = items_.begin(); it != items_.end();) {
        if (!live.contains(it->first)) {
            if (it->second.first) removed.emplace_back(it->first, it->second.first);
            it = items_.erase(it);
        } else {
            ++it;
        }
    }
    std::vector<Job> jobs = make(removed, 0, false);
    int n = 0;
    for (const auto& [m, v] : live) {
        auto it = items_.find(m);
        if (it != items_.end() && it->second == v) continue;
        if (v.first) {
            std::vector<Job> on = make({{m, v.first}}, v.second, true);
            jobs.insert(jobs.end(), std::make_move_iterator(on.begin()), std::make_move_iterator(on.end()));
        }
        items_[m] = v;
        touched_[m] = v.first;
        ++n;
    }
    push(std::move(jobs));
    return n;
}

int Outliner::scrub(const std::vector<Comp>& meshes) {
    if (!ok_) return 0;
    std::vector<Comp> bad;
    for (auto [m, k] : meshes)
        if (touched_.contains(m) && !applied_.contains(m) && !items_.contains(m)) {
            touched_.erase(m);
            if (k) bad.emplace_back(m, k);
        }
    push(make(bad, 0, false));
    return int(bad.size());
}

void Outliner::clear() {
    if (!ok_ || (applied_.empty() && items_.empty())) return;
    std::vector<Comp> all;
    for (auto [c, k] : applied_) all.emplace_back(c, k);
    for (const auto& [m, v] : items_)
        if (v.first) all.emplace_back(m, v.first);
    applied_.clear();
    items_.clear();
    push(make(all, 0, false));
    g_agent.rush.store(true, std::memory_order_relaxed);   // снять всё сразу, не порциями
    for (int k = 0; k < 40 && g_agent.pending.load(std::memory_order_relaxed); ++k) Sleep(25);   // дать игре выполнить
    g_agent.rush.store(false, std::memory_order_relaxed);
}

void Outliner::stop(bool restore) {
    if (!ok_) return;
    if (restore) clear();
    g_agent.live.store(false, std::memory_order_relaxed);
    {
        std::lock_guard lk(g_agent.m);
        g_agent.q.clear();
        g_agent.pending.store(0, std::memory_order_relaxed);
    }
    {
        std::lock_guard lk(g_agent.rm);
        g_agent.results.clear();
    }
    // Снимать хук можно только когда игровой поток вышел из run_jobs: иначе он останется
    // внутри нашего кода, а мы уже освободим переходник — игра падает при выгрузке.
    for (int k = 0; k < 200 && g_agent.busy.load(std::memory_order_acquire); ++k) Sleep(5);
    if (d_ && d_->hooked) {
        void* target = reinterpret_cast<void*>(g_agent.pe);
        MH_DisableHook(target);
        Sleep(150);   // дать игровому потоку выйти из переходника
        MH_RemoveHook(target);
        d_->hooked = false;
    }
    ok_ = false;
}

HookStats hook_stats(bool reset) {
    HookStats s;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    s.jobs = reset ? g_agent.jobs_done.exchange(0) : g_agent.jobs_done.load();
    const int64_t t = reset ? g_agent.max_slice.exchange(0) : g_agent.max_slice.load();
    s.max_slice_ms = double(t) * 1000.0 / double(f.QuadPart);
    s.pending = g_agent.pending.load(std::memory_order_relaxed);
    return s;
}

namespace {
void push_call(uint64_t obj, uint64_t cls, uint64_t fn, const std::vector<uint8_t>& parms, uint32_t id, uint64_t guard,
               uint64_t guard_cls) {
    std::vector<Job> j;
    j.push_back({obj, cls, 0, false, fn, parms, id, guard, guard_cls});
    j.back().parms.resize(std::max<size_t>(parms.size(), 16) + 16, 0);   // запас под выравнивание/возврат
    push(std::move(j));
}
}  // namespace

bool pe_post(uint64_t obj, uint64_t cls, uint64_t fn, const std::vector<uint8_t>& parms) {
    if (!g_agent.live.load(std::memory_order_relaxed) || !obj || !cls || !fn) return false;
    push_call(obj, cls, fn, parms, 0, 0, 0);
    return true;
}

bool pe_post_guard(uint64_t obj, uint64_t cls, uint64_t fn, const std::vector<uint8_t>& parms, uint64_t guard, uint64_t guard_cls) {
    if (!g_agent.live.load(std::memory_order_relaxed) || !obj || !cls || !fn) return false;
    push_call(obj, cls, fn, parms, 0, guard, guard_cls);
    return true;
}

bool pe_post_then(uint64_t obj, uint64_t cls, uint64_t fn, std::vector<uint8_t> parms,
                  std::function<void(std::vector<uint8_t>&)> after) {
    if (!g_agent.live.load(std::memory_order_relaxed) || !obj || !cls || !fn) return false;
    Job j{obj, cls, 0, false, fn, std::move(parms)};
    j.after = std::move(after);
    std::vector<Job> v;
    v.push_back(std::move(j));
    push(std::move(v));
    return true;
}

void pe_now(uint64_t obj, uint64_t cls, uint64_t fn, void* parms) {   // только с игрового потока (из after)
    if (fn && g_agent.alive(obj, cls)) o_pe(reinterpret_cast<void*>(obj), reinterpret_cast<void*>(fn), parms);
}

// Без ответа: результат никто не ждёт, поэтому и не храним (иначе хранилище забивается).
bool Outliner::call(uint64_t obj, uint64_t cls, uint64_t fn, const std::vector<uint8_t>& parms, uint64_t guard,
                    uint64_t guard_cls) {
    if (!ok_ || !obj || !cls || !fn) return false;
    push_call(obj, cls, fn, parms, 0, guard, guard_cls);
    return true;
}

uint32_t Outliner::call_id(uint64_t obj, uint64_t cls, uint64_t fn, const std::vector<uint8_t>& parms, uint64_t guard,
                           uint64_t guard_cls) {
    if (!ok_ || !obj || !cls || !fn) return 0;
    uint32_t id = g_agent.next_id.fetch_add(1, std::memory_order_relaxed);
    if (!id) id = g_agent.next_id.fetch_add(1, std::memory_order_relaxed);
    push_call(obj, cls, fn, parms, id, guard, guard_cls);
    return id;
}

bool Outliner::take_result(uint32_t id, std::vector<uint8_t>& out) {
    if (!id) return false;
    std::lock_guard lk(g_agent.rm);
    auto it = g_agent.results.find(id);
    if (it == g_agent.results.end()) return false;
    out = std::move(it->second);
    g_agent.results.erase(it);
    return true;
}
