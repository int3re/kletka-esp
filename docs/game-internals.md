# Находки по игре

[← к документации](README.md)

Справочник для тех, кто сам ковыряет KLETKA. Всё найдено разведкой по рефлексии на живой игре
(ноябрь 2026, Unreal Engine 5.7). Игра построена на **Lyra Starter Game** с Gameplay Ability System
и плагином `InventoryExtendedForLyra`. Смещения могут поменяться с обновлениями — KLETKA ESP берёт их
из рефлексии, а не из этой таблицы.

## Процесс

| | |
|---|---|
| Процесс | `KLETKA-Win64-Shipping.exe` |
| Графика | D3D12 (Agility SDK, шейдеры SM6). `Present` у DXGI общий для D3D11 и D3D12 |
| Сеть | Listen-сервер, Steam Sockets (`SteamSocketsNetConnection`) |
| Сохранения | `%LOCALAPPDATA%\KLETKA\Saved\SaveGames\`, формат GVAS (UE 5.4+), Steam Cloud включён |

## Раскладка объектов UE 5.7

| Что | Смещение |
|---|---|
| `UObject::ClassPrivate` | `+0x10` |
| `UObject::NamePrivate` | `+0x18` |
| `UObject::OuterPrivate` | `+0x20` |
| `UStruct::SuperStruct` | `+0x40` |
| `UStruct::Children` (функции, `UField*`) | `+0x48`, следующий — `UField::Next +0x28` |
| `UStruct::ChildProperties` (`FProperty*`) | `+0x50` |
| `FProperty`: следующее / имя / смещение | `+0x18` / `+0x20` / `+0x44` |
| `FStructProperty::Struct` | `+0x70`…`+0x80` в зависимости от сборки — проверять по типу |
| `UFunction`: флаги / размер параметров / `Func` | `+0xB0` / `+0xB6` (u16) / `+0xD8` |
| `UStruct::Script` (байткод Blueprint) | `+0x60` |
| `UClass::ClassDefaultObject` | `+0x110` |
| Атрибут GAS: `BaseValue` / `CurrentValue` | `+0x8` / `+0xC` от начала атрибута |

> [!TIP]
> Параметры `UFunction` берите прямо из её `ChildProperties`: первый параметр лежит по смещению 0,
> и обобщённый обход свойств класса, который пропускает нулевое смещение (там у объектов vtable),
> его теряет. На этом спотыкались и телепорт, и перенос предметов.

## Свой игрок

- Контроллер — `B_ElevatorPlayerController_C`. `Role` = 3 в одиночке и у хоста, 2 у клиента.
- У хоста в памяти есть и **серверные контроллеры друзей**: у них тоже `Role` = 3, а поле `Player`
  не пустое — там `SteamSocketsNetConnection`. Свой контроллер — тот, у кого `Player` является
  `LocalPlayer`. `bIsLocalPlayerController` для этого не годится.
- `PlayerState` — `B_ElevatorPlayerState_C`, на нём `AbilitySystemComponent` и экземпляры способностей.
- Пешка героя — `B_Hero_Elevator_C`; после смерти — призрак `B_Spectator_C` с другим набором
  способностей (`AbilitySet_ElevatorSpectator`: только наблюдение).

## Атрибуты

| Набор | Атрибут | Заметки |
|---|---|---|
| `RoCreatureAttributeSet` | `MoveSpeed` (+0x50) | База 600. Движение героя берёт скорость отсюда, а не из `MaxWalkSpeed` |
| | `JumpStrength` (+0x70) | Множитель, база 1. `JumpZVelocity` движение тоже игнорирует |
| | `LocalTimeDilation` (+0x30), `MoveBrakingFriction` (+0x60) | |
| | `HealthDrain`, `DamageReflection`, `AttackKnockbackStrength`, `OutgoingDamageArea` | Вампир, ёж, пинок, взрывные кулаки |
| `RoHeroAttributeSet` | `Weight` / `MaxWeight`, `Luck`, `DefuseRate`, `ItemDurabilityLoss`, `FlashlightCharge` / `Max…` | `Discount` всегда 0 — множитель цен ничего не даёт. Выносливости и голода в игре нет |
| `LyraHealthSet` | `Health` / `MaxHealth` | |
| `LyraCombatSet` | `BaseDamage` | Отсюда берёт урон расчёт эффекта удара. `BaseDamage` у оружия и способности ни на что не влияет |
| `LeCageAttributeSet` (лифт) | `Fuel` / `MaxFuel`, `TechnicalState` / `Max…`, `Weight` / `MaxWeight`, `FuelConsumptionRate`, `MoveSpeed`, `Scanner…` | Общий для всей группы |
| `RoVehicleAttributeSet` (машина) | `DriveTorque`, `Controllability` | |

## Оружие и предметы

- Патроны и прочность — стеки тегов на `LyraInventoryItemInstance`: `Lyra.ShooterGame.Weapon.MagazineAmmo`
  / `…MagazineSize`, `Lyra.Inventory.Item.Durability` / `…MaxDurability`. Главный — **массив** стеков,
  а не карта: Lyra уменьшает первую запись массива и копирует её в карту. Массив бывает длинным: каждый
  клин добавляет тег `…UsageCooldown.Jammed`.
- Стоимость выстрела — `AdditionalCosts` у способности стрельбы: `LyraAbilityCost_ItemTagStack.Quantity`.
- Износ — Blueprint (стрельба, удары, инструменты) вызывает `LyraInventoryItemInstance::RemoveStatTagStack`.
  Такие места находит режим разведки `--callers`: он ищет указатель на `UFunction` в байткоде всех функций.
- Ближний бой — `GAA_Melee_Hands_C`: темп задаёт `TickTime` (double, 0.5), откат —
  `LightweightCooldownDuration` (0.3), анимация — `RateScale` монтажа. Быстрым удар становится, только
  когда меняются все три.
- Перегрев — `bApplyJammedWhenReachedMaxHeat` у экземпляра оружия и `CurrentHeat` у актёра оружия.
- Подбор — способности `GA_Interaction_Collect_*` на `PlayerState`. Их запускает игровое событие с тегом
  `Ability.Interaction.Activate`; отправить его можно через
  `AbilitySystemBlueprintLibrary::SendGameplayEventToActor`. Так работает автоподбор без наведения.
- Дальность взаимодействия — `InteractionScanRange` (500) у своей `GA_Interact_Elevator_C`.

## Мир

- Лифт — `LeCage` с `LeCageAttributeSet`. На дорожных этажах лифт — машина игроков `B_DC_Jiguli_C`.
- `BVOM_Sands_C` — не враждебная машина, а пески и грязь, в которых вязнет машина игроков.
- Шкафы: флаг `Opened` — это анимация дверцы, а не «обчищен». Запертость — `LockableComponent.bLocked`.
  Лут внутри появляется в момент открытия, поэтому у закрытого шкафа клиент видит 0 предметов.
- Задания этажа — `B_GlobalQuestManager_C.ActiveQuests` → `RoQuestBase`.
- Номер этажа у клиента не реплицируется (−1).

## Камера и эффекты

- Эффекты экрана — модификаторы камеры в `PlayerCameraManager.ModifierList` (`CamModifier_Cue_*`,
  `CamModif_HealthVignette_C`, `CameraModifier_CameraShake`). Флаг `bDisabled` — бит 2 байта `+0x28`.
- Опьянение — `GC_Drunk_Vodka_C` добавляет материал `MID_MI_Vodka_PP` в блендаблы камеры героя.
  На той же камере висит и обводка (`MID_PPI_OutlineExtendedInstance`), поэтому обнулять весь
  пост-процесс камеры нельзя.
- Обводка — штатный материал `PP_OutlineExtended`: группы по значению стенсила (`Group N`), объекту
  достаточно `SetRenderCustomDepth(true)` и `SetCustomDepthStencilValue(N)`. Игра сама гасит стенсил
  предмета, когда с него уходит фокус подбора, поэтому обводку нужно перепроверять.
- Урон от падения — Blueprint `B_Character_Base_C` при приземлении: высота = `FallingWorldApexZ` минус
  текущая Z → `GE_Damage_Falling`.

## Сохранения

GVAS с тегами UE 5.4+: имя (FString), тип (FString), число вложенных типов (int32), размер (int32),
флаги (uint8), значение. Сохранение забега — `SessionSaveGameSlot_N.sav` (`LeSessionSaveGameNew`):
`SavedFloors.LastFloorData.{FloorID, DisplayFloorID}` (на экране — Display, `FloorID` = Display + 2),
очередь заранее сгенерированных этажей `GeneratedFloors[]`, `SavedCage.WorldDepth` = 3 × FloorID,
топливо и техсостояние лифта.

## Как искать самому

Все режимы разведки только читают память — см. [проверки и разведка](testing.md#разведка).
Хорошая последовательность: `--find Слово` (что вообще есть) → `--class Имя_C` (все поля живого
экземпляра) → `--funcs Класс` (функции и раскладка параметров) → `--callers Функция` (кто её зовёт
из Blueprint).
