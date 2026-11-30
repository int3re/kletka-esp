// Память процесса игры. Два режима:
//   внешний   — ReadProcessMemory/WriteProcessMemory по HANDLE (оверлей и инструменты);
//   внутренний — мы САМИ внутри процесса игры (внедрённый DLL): прямой memcpy под защитой SEH.
// Поток-безопасно — один HANDLE на всех.
#pragma once
#include "common.h"

#include <atomic>
#include <utility>

class Process {
public:
    Process() = default;
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    ~Process() { detach(); }

    bool attach(const wchar_t* exe_name, bool write = false);
    bool attach_pid(DWORD pid, const wchar_t* module_name, bool write = false);
    // мы внутри самой игры: чтение/запись — прямыми указателями, без вызовов ядра
    bool attach_internal();
    bool internal() const { return internal_; }
    void detach();
    bool attached() const { return h_ != nullptr; }
    bool alive() const;  // процесс жив и память читается

    // Полное чтение n байт; при ошибке буфер обнуляется и возвращается false
    bool read(uint64_t addr, void* out, size_t n) const;

    template <class T>
    T rd(uint64_t a) const {
        T v{};
        read(a, &v, sizeof(T));
        return v;
    }
    uint64_t u64(uint64_t a) const { return rd<uint64_t>(a); }
    uint32_t u32(uint64_t a) const { return rd<uint32_t>(a); }
    uint16_t u16(uint64_t a) const { return rd<uint16_t>(a); }
    uint8_t u8(uint64_t a) const { return rd<uint8_t>(a); }
    float f32(uint64_t a) const { return rd<float>(a); }
    double f64(uint64_t a) const { return rd<double>(a); }

    // запись (только если подключались с write = true)
    bool write(uint64_t addr, const void* data, size_t n) const;
    template <class T>
    bool wr(uint64_t a, const T& v) const {
        return write(a, &v, sizeof(T));
    }

    // Регионы памяти, доступные на запись (RW / WRITECOPY), как в Python-версии
    // exec = true — ещё и EXECUTE_READWRITE / EXECUTE_WRITECOPY (поиск значения, как в Cheat Engine)
    std::vector<std::pair<uint64_t, size_t>> rw_regions(bool in_module, size_t maxsz = 256ull << 20,
                                                        bool exec = false) const;

    DWORD pid() const { return pid_; }
    HANDLE handle() const { return h_; }
    uint64_t base() const { return base_; }
    uint64_t size() const { return size_; }

    static DWORD find_pid(const wchar_t* exe_name);
    static inline thread_local uint64_t reads = 0;   // счётчик ReadProcessMemory своего потока (замеры)

private:
    HANDLE h_ = nullptr;
    bool internal_ = false;
    DWORD pid_ = 0;
    uint64_t base_ = 0, size_ = 0;
};
