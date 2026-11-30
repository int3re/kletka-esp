// KLETKA ESP (C++) — общие утилиты
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

struct V3 {
    double x = 0, y = 0, z = 0;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline double dist3(const V3& a, const V3& b) {
    const double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}
inline double hdist(const V3& a, const V3& b) { return std::hypot(a.x - b.x, a.y - b.y); }
inline bool sane(const V3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::fabs(v.x) < 1e7 &&
           std::fabs(v.y) < 1e7 && std::fabs(v.z) < 1e7;
}

// «похоже на указатель пользовательского пространства»
inline bool vh(uint64_t p) { return p > 0x10000ull && p < 0x7FFFFFFFFFFFull; }

inline bool has(std::string_view s, std::string_view sub) { return s.find(sub) != std::string_view::npos; }
std::string lower(std::string_view s);
std::string replace_all(std::string s, std::string_view from, std::string_view to);
std::string strip(std::string_view s);
std::vector<std::string> split(std::string_view s, char sep);

std::string to_utf8(const wchar_t* s, size_t n);
std::wstring to_wide(std::string_view s);
std::string upper(std::string_view utf8);  // в т.ч. кириллица

std::wstring exe_dir();           // папка программы (или заданная set_base_dir)
void set_base_dir(const std::wstring& dir);   // для DLL: настройки и логи рядом с ней
std::string exe_dir_u8();
double now_s();                              // монотонные секунды
std::string local_time(const char* fmt);     // strftime по местному времени
void append_utf8_file(const std::wstring& path, const std::string& line);
void write_utf8_file(const std::wstring& path, const std::string& text);
