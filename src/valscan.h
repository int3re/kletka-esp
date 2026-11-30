// Поиск значения в памяти игры (как в Cheat Engine): первый поиск по всем
// записываемым регионам, затем сужение (точно / выросло / упало / изменилось / нет).
// Многопоточно: регионы делятся между потоками, сужение читает память блоками.
#pragma once
#include "memory.h"

#include <atomic>

enum class VType : int { F32, I32, F64 };
enum class VMode : int { Exact, Increased, Decreased, Changed, Unchanged };

class ValueScanner {
public:
    explicit ValueScanner(const Process& p) : p_(p) {}

    void set_type(VType t) { type_ = t; }
    VType type() const { return type_; }
    int size() const { return type_ == VType::F64 ? 8 : 4; }

    size_t first_scan(double target, double eps);   // заменяет кандидатов
    size_t next_scan(VMode mode, double target, double eps);
    void refresh();                                  // перечитать значения кандидатов
    void reset();
    bool write(uint64_t addr, double v) const;

    bool active() const { return active_; }
    const std::vector<uint64_t>& addrs() const { return addrs_; }
    const std::vector<double>& vals() const { return vals_; }

    std::atomic<float> progress{0};   // 0..1 для полосы прогресса
    double last_ms = 0;               // время последнего поиска
    uint64_t last_bytes = 0;          // сколько памяти прочитано

private:
    // текущие значения по адресам (NaN — не прочиталось)
    std::vector<double> current(const std::vector<uint64_t>& addrs);
    double decode(const uint8_t* p) const;

    const Process& p_;
    VType type_ = VType::F32;
    std::vector<uint64_t> addrs_;
    std::vector<double> vals_;
    bool active_ = false;
};
