// Износ своих вещей «как правило», а не подтягиванием: Blueprint игры (стрельба, удары, инструменты)
// снимает прочность вызовом LyraInventoryItemInstance::RemoveStatTagStack(Durability, N). Нативные функции
// Blueprint зовёт через указатель UFunction::Func — его и подменяем своей прослойкой: если снимают
// Durability с МОЕЙ вещи, параметры отрабатываются как обычно, но снятие уходит в пустой шаблон класса.
// Код игры не меняется. Только внутренний режим (DLL); в оверлее снаружи — заглушка.
#pragma once
#include <cstdint>
#include <vector>

namespace wear {

bool supported();   // есть ли прослойка в этой сборке (только DLL)
// fn — UFunction RemoveStatTagStack, dummy — шаблон класса вещи (пустые счётчики), dur — FName тега прочности
bool install(uint64_t fn, uint64_t dummy, uint32_t dur);
bool installed();
void set_items(const std::vector<uint64_t>& own);   // свои вещи: только их прочность бережём
void enable(bool on);
uint64_t blocked();   // сколько списаний прочности не дали (с установки)
void remove();        // вернуть Func и дождаться, пока игра выйдет из прослойки

}  // namespace wear
