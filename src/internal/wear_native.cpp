// Прослойка на месте UFunction::Func у LyraInventoryItemInstance::RemoveStatTagStack (см. wear.h).
// Вызывается на игровом потоке при каждом вызове этой функции из Blueprint, поэтому обычный путь —
// пара атомарных чтений и сразу оригинал.
#include "wear.h"

#include "common.h"

#include <atomic>
#include <cstring>
#include <mutex>

namespace {

constexpr uint32_t FUNC_OFF = 0xD8;    // UFunction::Func (проверено в живой игре: указатель в код модуля)
constexpr uint32_t FRAME_NODE = 0x10;  // FFrame: FOutputDevice (0x10), Node, Object, Code, Locals…
constexpr uint32_t FRAME_CODE = 0x20;
constexpr uint32_t STRUCT_SCRIPT = 0x60;   // UStruct::Script (TArray<uint8>) — байткод Blueprint
constexpr uint8_t EX_NAMECONST = 0x21;
constexpr int MAX_ITEMS = 256;

using NativeFn = void(__fastcall*)(void* ctx, void* stack, void* result);

std::atomic<NativeFn> g_orig{nullptr};
uint64_t g_fn = 0;
std::atomic<uint64_t> g_dummy{0};
std::atomic<uint32_t> g_dur{0};
std::atomic<bool> g_on{false};
std::atomic<int> g_inside{0};
std::atomic<uint64_t> g_blocked{0};
// свои вещи: два буфера, читатель берёт текущий (меняет их поток сканера, читает игровой поток)
uint64_t g_items[2][MAX_ITEMS];
std::atomic<int> g_count[2]{0, 0};
std::atomic<int> g_cur{0};
std::mutex g_set_m;

bool safe_read(const void* src, void* dst, size_t n) {
    __try {
        memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool own(uint64_t o) {
    const int c = g_cur.load(std::memory_order_acquire);
    const int n = g_count[c].load(std::memory_order_acquire);
    for (int k = 0; k < n; ++k)
        if (g_items[c][k] == o) return true;
    return false;
}

// Первый параметр вызова — тег. В байткоде литерал тега — EX_StructConst … EX_NameConst <FName> …:
// ищем EX_NameConst с индексом тега прочности в начале параметров. Code проверяем по границам байткода
// вызывающей функции: раскладка не та — просто не трогаем вызов.
bool removes_durability(void* stack, uint32_t dur) {
    uint64_t node = 0, code = 0;
    if (!safe_read(static_cast<char*>(stack) + FRAME_NODE, &node, 8) ||
        !safe_read(static_cast<char*>(stack) + FRAME_CODE, &code, 8) || !node || !code)
        return false;
    uint64_t sdata = 0;
    int32_t snum = 0;
    if (!safe_read(reinterpret_cast<void*>(node + STRUCT_SCRIPT), &sdata, 8) ||
        !safe_read(reinterpret_cast<void*>(node + STRUCT_SCRIPT + 8), &snum, 4))
        return false;
    if (!sdata || snum <= 0 || code < sdata || code + 32 > sdata + uint64_t(snum)) return false;
    uint8_t b[32];
    if (!safe_read(reinterpret_cast<void*>(code), b, sizeof b)) return false;
    for (int i = 0; i + 5 <= int(sizeof b); ++i)
        if (b[i] == EX_NAMECONST && memcmp(b + i + 1, &dur, 4) == 0) return true;
    return false;
}

void __fastcall thunk(void* ctx, void* stack, void* result) {
    g_inside.fetch_add(1, std::memory_order_acq_rel);
    NativeFn orig = g_orig.load(std::memory_order_relaxed);
    void* use = ctx;
    if (g_on.load(std::memory_order_relaxed) && own(reinterpret_cast<uint64_t>(ctx))) {
        const uint32_t dur = g_dur.load(std::memory_order_relaxed);
        const uint64_t dummy = g_dummy.load(std::memory_order_relaxed);
        if (dur && dummy && removes_durability(stack, dur)) use = reinterpret_cast<void*>(dummy);
    }
    orig(use, stack, result);   // параметры отрабатывает сам оригинал — байткод идёт дальше как обычно
    if (use != ctx) g_blocked.fetch_add(1, std::memory_order_relaxed);
    g_inside.fetch_sub(1, std::memory_order_acq_rel);
}

bool write_ptr(uint64_t addr, uint64_t v) {
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(addr), 8, PAGE_READWRITE, &old)) return false;
    reinterpret_cast<std::atomic<uint64_t>*>(addr)->store(v, std::memory_order_release);
    DWORD tmp = 0;
    VirtualProtect(reinterpret_cast<void*>(addr), 8, old, &tmp);
    return true;
}

}  // namespace

namespace wear {

bool supported() { return true; }

bool install(uint64_t fn, uint64_t dummy, uint32_t dur) {
    if (g_fn) return true;
    if (!fn || !dummy || !dur) return false;
    uint64_t cur = 0;
    if (!safe_read(reinterpret_cast<void*>(fn + FUNC_OFF), &cur, 8) || !cur) return false;
    if (cur == reinterpret_cast<uint64_t>(&thunk)) return false;   // уже наша (не должно быть)
    g_orig.store(reinterpret_cast<NativeFn>(cur), std::memory_order_release);
    g_dummy.store(dummy, std::memory_order_relaxed);
    g_dur.store(dur, std::memory_order_relaxed);
    if (!write_ptr(fn + FUNC_OFF, reinterpret_cast<uint64_t>(&thunk))) return false;
    g_fn = fn;
    return true;
}

bool installed() { return g_fn != 0; }

void set_items(const std::vector<uint64_t>& own) {
    std::lock_guard lk(g_set_m);
    const int next = 1 - g_cur.load(std::memory_order_relaxed);
    const int n = int(std::min<size_t>(own.size(), MAX_ITEMS));
    for (int k = 0; k < n; ++k) g_items[next][k] = own[size_t(k)];
    g_count[next].store(n, std::memory_order_release);
    g_cur.store(next, std::memory_order_release);
}

void enable(bool on) { g_on.store(on, std::memory_order_relaxed); }

uint64_t blocked() { return g_blocked.load(std::memory_order_relaxed); }

void remove() {
    if (!g_fn) return;
    g_on.store(false, std::memory_order_relaxed);
    write_ptr(g_fn + FUNC_OFF, reinterpret_cast<uint64_t>(g_orig.load()));
    // игровой поток мог быть внутри прослойки — ждём, пока выйдет (код DLL скоро выгрузят)
    for (int k = 0; k < 200 && g_inside.load(std::memory_order_acquire); ++k) Sleep(5);
    Sleep(50);
    g_fn = 0;
}

}  // namespace wear
