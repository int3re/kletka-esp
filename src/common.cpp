#include "common.h"

#include <chrono>
#include <cstdio>
#include <ctime>

std::string lower(std::string_view s) {
    std::string r(s);
    for (auto& c : r)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return r;
}

std::string replace_all(std::string s, std::string_view from, std::string_view to) {
    if (from.empty()) return s;
    size_t p = 0;
    while ((p = s.find(from, p)) != std::string::npos) {
        s.replace(p, from.size(), to);
        p += to.size();
    }
    return s;
}

std::string strip(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
    return std::string(s.substr(a, b - a));
}

std::vector<std::string> split(std::string_view s, char sep) {
    std::vector<std::string> out;
    size_t a = 0;
    for (size_t i = 0; i <= s.size(); ++i)
        if (i == s.size() || s[i] == sep) {
            if (i > a) out.emplace_back(s.substr(a, i - a));
            a = i + 1;
        }
    return out;
}

std::string to_utf8(const wchar_t* s, size_t n) {
    if (!n) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, s, int(n), nullptr, 0, nullptr, nullptr);
    std::string r(size_t(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, int(n), r.data(), len, nullptr, nullptr);
    return r;
}

std::wstring to_wide(std::string_view s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring r(size_t(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), r.data(), len);
    return r;
}

std::string upper(std::string_view utf8) {
    std::wstring w = to_wide(utf8);
    if (!w.empty()) CharUpperBuffW(w.data(), DWORD(w.size()));
    return to_utf8(w.data(), w.size());
}

static std::wstring g_base;   // пусто — берём папку exe

void set_base_dir(const std::wstring& dir) { g_base = dir; }

std::wstring exe_dir() {
    if (!g_base.empty()) return g_base;
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, DWORD(std::size(buf)));
    std::wstring p(buf, n);
    size_t k = p.find_last_of(L"\\/");
    return k == std::wstring::npos ? L"." : p.substr(0, k);
}

std::string exe_dir_u8() {
    std::wstring d = exe_dir();
    return to_utf8(d.data(), d.size());
}

double now_s() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

std::string local_time(const char* fmt) {
    std::time_t t = std::time(nullptr);
    std::tm tmv{};
    localtime_s(&tmv, &t);
    char buf[128];
    std::strftime(buf, sizeof buf, fmt, &tmv);
    return buf;
}

void append_utf8_file(const std::wstring& path, const std::string& line) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"ab") || !f) return;
    fwrite(line.data(), 1, line.size(), f);
    fputc('\n', f);
    fclose(f);
}

void write_utf8_file(const std::wstring& path, const std::string& text) {
    std::wstring tmp = path + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") || !f) return;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
    MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}
