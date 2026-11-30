// HP через рефлексию UE (замена kletka_hp_auto.py): находим наборы здоровья по
// имени класса, показываем их HP, а писать разрешено ТОЛЬКО своему персонажу
// (набор локального игрока: его PlayerState или HealthComponent его пешки).
#pragma once
#include "ue.h"

struct HpSet {
    uint64_t obj = 0, cls = 0, owner = 0;
    uint64_t h = 0, m = 0;   // адреса CurrentValue (BaseValue = адрес - 4)
    std::string cls_name, owner_class, owner_name, player_name;
    bool human = false, own = false;
    int looks = 1;           // 0 NPC, 1 непонятно, 2 похож на игрока
};

struct HpScan {
    std::vector<HpSet> sets;
    int own = -1;            // индекс своего набора
    std::string own_name;
    double ms = 0;
};

HpScan scan_health_sets(ue::UE& u);

// набор всё ещё тот же живой объект (после смены этажа адрес мог освободиться)
bool hp_set_valid(const Process& p, uint64_t guobj, const HpSet& s);

// записать HP или MaxHP (и CurrentValue, и BaseValue)
bool hp_write(const Process& p, uint64_t cur_addr, float v);
