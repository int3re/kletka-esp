#include "memory.h"

#include <psapi.h>
#include <tlhelp32.h>

DWORD Process::find_pid(const wchar_t* exe_name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{sizeof(pe)};
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exe_name) == 0) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

bool Process::attach(const wchar_t* exe_name, bool write) {
    const DWORD pid = find_pid(exe_name);
    return pid && attach_pid(pid, exe_name, write);
}

bool Process::attach_pid(DWORD pid, const wchar_t* module_name, bool write) {
    detach();
    DWORD access = PROCESS_VM_READ | PROCESS_QUERY_INFORMATION;
    if (write) access |= PROCESS_VM_WRITE | PROCESS_VM_OPERATION;
    HANDLE h = OpenProcess(access, FALSE, pid);
    if (!h) return false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    uint64_t base = 0, size = 0;
    if (snap != INVALID_HANDLE_VALUE) {
        MODULEENTRY32W me{sizeof(me)};
        if (Module32FirstW(snap, &me)) {
            do {
                if (_wcsicmp(me.szModule, module_name) == 0) {
                    base = uint64_t(me.modBaseAddr);
                    size = me.modBaseSize;
                    break;
                }
            } while (Module32NextW(snap, &me));
        }
        CloseHandle(snap);
    }
    if (!base) {
        CloseHandle(h);
        return false;
    }
    h_ = h;
    pid_ = pid;
    base_ = base;
    size_ = size;
    return true;
}

bool Process::attach_internal() {
    detach();
    const HMODULE m = GetModuleHandleW(nullptr);   // сам процесс игры
    MODULEINFO mi{};
    if (!m || !GetModuleInformation(GetCurrentProcess(), m, &mi, sizeof mi)) return false;
    h_ = GetCurrentProcess();   // псевдо-HANDLE: закрывать не нужно
    internal_ = true;
    pid_ = GetCurrentProcessId();
    base_ = uint64_t(mi.lpBaseOfDll);
    size_ = mi.SizeOfImage;
    return true;
}

void Process::detach() {
    if (h_ && !internal_) CloseHandle(h_);
    h_ = nullptr;
    internal_ = false;
    pid_ = 0;
    base_ = size_ = 0;
}

bool Process::alive() const {
    if (internal_) return true;
    if (!h_) return false;
    DWORD code = 0;
    if (!GetExitCodeProcess(h_, &code) || code != STILL_ACTIVE) return false;
    uint8_t b;
    return read(base_, &b, 1);
}

// Копирование под защитой SEH: битый указатель игры не уронит нас, а вернёт false.
// Отдельная функция без объектов с деструкторами — требование __try/__except.
static bool safe_copy(void* dst, const void* src, size_t n) {
    __try {
        memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Чтение: при сбое обнуляем БУФЕР (он наш, он точно доступен).
static bool safe_read(void* dst, const void* src, size_t n) {
    if (safe_copy(dst, src, n)) return true;
    memset(dst, 0, n);
    return false;
}

bool Process::read(uint64_t addr, void* out, size_t n) const {
    if (!h_ || !addr) {
        memset(out, 0, n);
        return false;
    }
    ++reads;
    if (internal_) return safe_read(out, reinterpret_cast<const void*>(addr), n);
    SIZE_T got = 0;
    if (!ReadProcessMemory(h_, reinterpret_cast<LPCVOID>(addr), out, n, &got) || got != n) {
        memset(out, 0, n);
        return false;
    }
    return true;
}

bool Process::write(uint64_t addr, const void* data, size_t n) const {
    if (!h_ || !addr) return false;
    if (internal_) return safe_copy(reinterpret_cast<void*>(addr), data, n);
    SIZE_T done = 0;
    return WriteProcessMemory(h_, reinterpret_cast<LPVOID>(addr), data, n, &done) && done == n;
}

std::vector<std::pair<uint64_t, size_t>> Process::rw_regions(bool in_module, size_t maxsz, bool exec) const {
    std::vector<std::pair<uint64_t, size_t>> out;
    uint64_t addr = in_module ? base_ : 0;
    const uint64_t end = in_module ? base_ + size_ : 0x7FFFFFFFFFFFull;
    MEMORY_BASIC_INFORMATION mbi{};
    while (addr < end) {
        if (!VirtualQueryEx(h_, reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi))) break;
        const uint64_t b = uint64_t(mbi.BaseAddress);
        const size_t s = mbi.RegionSize;
        if (!s) break;
        const DWORD pr = mbi.Protect & 0xFF;
        const bool rw = pr == PAGE_READWRITE || pr == PAGE_WRITECOPY ||
                        (exec && (pr == PAGE_EXECUTE_READWRITE || pr == PAGE_EXECUTE_WRITECOPY));
        // поиск значения: пропускаем видеопамять (WRITECOMBINE/NOCACHE — чтение в разы медленнее)
        // и отображённые файлы — значений игры там не бывает (как по умолчанию в Cheat Engine)
        const bool slow = exec && ((mbi.Protect & (PAGE_NOCACHE | PAGE_WRITECOMBINE)) || mbi.Type == MEM_MAPPED);
        if (mbi.State == MEM_COMMIT && rw && !slow && (exec || mbi.Protect == pr) &&
            !(mbi.Protect & PAGE_GUARD) && s <= maxsz)
            out.emplace_back(b, size_t(std::min<uint64_t>(s, end - b)));
        addr = b + s;
    }
    return out;
}
