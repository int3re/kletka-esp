// Оверлей снаружи процесса игры: подменять Func нечем — прослойки нет.
#include "wear.h"

namespace wear {
bool supported() { return false; }
bool install(uint64_t, uint64_t, uint32_t) { return false; }
bool installed() { return false; }
void set_items(const std::vector<uint64_t>&) {}
void enable(bool) {}
uint64_t blocked() { return 0; }
void remove() {}
}  // namespace wear
