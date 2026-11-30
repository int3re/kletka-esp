// Загрузчик: внедряет kletka_esp.dll в процесс игры обычным LoadLibrary.
// Ничего не прячет и не обходит — просто загружает библиотеку.
// Только своя одиночка / свой хост: в онлайне на чужом хосте не использовать.
#include "common.h"

#include <shellapi.h>
#include <tlhelp32.h>

#include <cstdio>

namespace {

const wchar_t* const GAME = L"KLETKA-Win64-Shipping.exe";
const wchar_t* const DLL = L"kletka_esp.dll";

void say(const std::string& s) {
    const std::wstring w = to_wide(s + "\n");
    DWORD n = 0;
    WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), w.c_str(), DWORD(w.size()), &n, nullptr);
}

DWORD find_game() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{sizeof(pe)};
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe))
        do {
            if (_wcsicmp(pe.szExeFile, GAME) == 0) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    CloseHandle(snap);
    return pid;
}

bool already_loaded(DWORD pid) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32W me{sizeof(me)};
    bool found = false;
    if (Module32FirstW(snap, &me))
        do {
            if (_wcsicmp(me.szModule, DLL) == 0) {
                found = true;
                break;
            }
        } while (Module32NextW(snap, &me));
    CloseHandle(snap);
    return found;
}

}  // namespace

int wmain() {
    SetConsoleOutputCP(CP_UTF8);
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    DWORD want_pid = 0;   // --pid N: внедрить в указанный процесс (проверка на тестовом окне)
    for (int i = 1; i + 1 < argc; ++i)
        if (!wcscmp(argv[i], L"--pid")) want_pid = DWORD(_wtoi(argv[i + 1]));
    LocalFree(argv);
    SetConsoleTitleW(L"KLETKA — загрузка в игру");
    const std::wstring dll = exe_dir() + L"\\" + DLL;
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
        say("Нет файла " + to_utf8(dll.c_str(), dll.size()) + " — сначала собери проект (build.bat).");
        Sleep(4000);
        return 1;
    }
    const DWORD pid = want_pid ? want_pid : find_game();
    if (!pid) {
        say("Игра не запущена (KLETKA-Win64-Shipping.exe). Запусти игру и повтори.");
        Sleep(4000);
        return 1;
    }
    if (already_loaded(pid)) {
        say("Оверлей уже загружен в игру. Выход из него — клавиша END.");
        Sleep(4000);
        return 0;
    }
    HANDLE h = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ |
                               PROCESS_QUERY_INFORMATION,
                           FALSE, pid);
    if (!h) {
        say("Нет доступа к процессу игры — запусти этот файл от имени администратора.");
        Sleep(5000);
        return 1;
    }
    const SIZE_T bytes = (dll.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(h, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    int rc = 1;
    if (remote && WriteProcessMemory(h, remote, dll.c_str(), bytes, nullptr)) {
        auto fn = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
        if (HANDLE th = CreateRemoteThread(h, nullptr, 0, fn, remote, 0, nullptr)) {
            WaitForSingleObject(th, 15000);
            DWORD code = 0;
            GetExitCodeThread(th, &code);
            CloseHandle(th);
            if (code) {
                say(std::format("Готово: оверлей загружен в игру (PID {}).", pid));
                say("F10 — меню, END — выгрузить оверлей из игры.");
                rc = 0;
            } else {
                say("Игра не смогла загрузить DLL. Проверь, что рядом лежит папка fonts.");
            }
        } else {
            say("Не удалось запустить поток в игре.");
        }
    } else {
        say("Не удалось записать путь в память игры.");
    }
    if (remote) VirtualFreeEx(h, remote, 0, MEM_RELEASE);
    CloseHandle(h);
    Sleep(rc ? 6000 : 2500);
    return rc;
}
