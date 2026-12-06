# STR — эталон архитектуры STM (06.12.2026)

> **06.12.2026 — справочный документ.** Справочный архитектурный эталон исходного STR. Сведения о точках входа и upstream полезны, но прежние нормативные ограничения и порядок разработки заменены. Действующие требования — [архитектурное соглашение v1.0 по аспектам](architecture/README.md). При противоречии следовать новому соглашению, не возвращать отменённые механизмы. Исходная редакция: [34c8d4d](https://github.com/Mobelon6/skyrim.together/blob/34c8d4de5a261d7168897191f4c99e4c8e8edfed/docs/STR-ARCHITECTURE-RU.md).


**Назначение:** обязательная исходная точка для анализа и упрощения STM, в том числе в новом чате. Решение пользователя: вернуться к архитектуре Skyrim Together Reborn, сохранить наиболее полезные дополнения, аккуратно убрать мешающее. Это не разрешение на произвольное удаление согласованных возможностей, сохранений или плагинов. Конкретные кандидаты и порядок — [STM-SIMPLIFICATION-AUDIT-RU.md](STM-SIMPLIFICATION-AUDIT-RU.md). При конфликте исторических требований с новой целью выносить существенный компромисс на согласование.

## Проверенная база
- STR 1.8.4: [54b3a858](https://github.com/tiltedphoques/TiltedEvolution/tree/54b3a858e228dc8807ed65bc3f9ac3c3f81b610d). Непосредственный upstream сборки STM: [13ff0b5a](https://github.com/tiltedphoques/TiltedEvolution/tree/13ff0b5a934bf3016c8c898d9a019aa04e5c1fb0), на 23 коммита впереди тега 1.8.4, 151 изменённый файл по [Git compare](https://github.com/tiltedphoques/TiltedEvolution/compare/54b3a858e228dc8807ed65bc3f9ac3c3f81b610d...13ff0b5a934bf3016c8c898d9a019aa04e5c1fb0). Не приписывать STM исправления, уже входящие в этот upstream (ownership epoch, inventory, aim/look, summons, UI).
- STM: [ef05ba92](https://github.com/Mobelon6/skyrim.together/tree/ef05ba92fa04f00ff654cc436038719d9a84ce52), исходная ветка на момент аудита development/coop-dialogue-recovery. Чистовая линия stm ответвлена от d5abfe4; main — исторический snapshot. Для stm проверять собственный HEAD, не путать с ревизией аудита. CI [47583249984](https://github.com/Mobelon6/skyrim.together/actions/runs/47583249984) для ff899d07 успешен, следующий коммит меняет только документы. Не равнозначно парной игровой приёмке.
- Цель: Skyrim SE 1.6.1170, двое игроков, совместимые профили, отдельные штатные ESS, MO2 USVFS, готовый установочный архив. Сборка xmake 3.1.0; исходники src/ накладываются на upstream, отдельно TiltedConnect e6f5759364a64462e717db1153781a7eae26a13e и TiltedUI. Не применять прежнюю цепочку патчей.
- Источники оригинала: [Technical overview](https://wiki.tiltedphoques.com/tilted-online/technical-documentation/overview), [Build guide](https://wiki.tiltedphoques.com/tilted-online/technical-documentation/build-guide), [Features](https://wiki.tiltedphoques.com/tilted-online/general-information/features), [Server settings](https://wiki.tiltedphoques.com/tilted-online/guides/server-guide/server-configuration). Документация общая, при расхождении проверять закреплённый исходник, а не считать wiki точным описанием каждого релиза.

## Архитектурный образец
STR — клиент-серверная система с частично авторитетным сервером, а не серверный движок Skyrim. Каждый Skyrim самостоятельно исполняет Papyrus, AI, физику, квесты, диалоги, интерфейс, изменения ESS. Сервер хранит сетевые сущности и компоненты, проверяет и маршрутизирует события, координирует владение. Он не должен превращаться во вторую реализацию Skyrim.

```text
Skyrim A -> native event / hook -> STR service -> packet -> server ECS
                                                        |
Skyrim B <- native application <- STR service <- packet <+
    |                         |
  ESS B                optional reconciliation
    (ESS A независим; журнал STM — вспомогательная история)
```

LocalActor исполняется локальным Skyrim, RemoteActor получает обновления и имеет ограниченную собственную симуляцию. При загрузке актёра клиент запрашивает назначение, сервер связывает каноническую сущность с владельцем. OwnershipEpoch отсекает обновления старого владельца; переход локации и потеря 3D требуют штатного жизненного цикла реплики. Не путать хоста (авторитет согласованного мира STM), лидера партии, сетевого владельца симуляции, инициатора действия и владельца имущества. Хост не обязан симулировать каждого NPC, гостю должна быть доступна симуляция собеседника.

Идентичность: FormID может обозначать базу или ссылку; BaseID — тип/база, ReferenceID — экземпляр, Server ID — ECS-сущность. Для межпрофильного сопоставления нужны плагин и локальный ID (ModSystem учитывает загрузку), для динамических ссылок — сетевая идентичность конкретного экземпляра. Cell и WorldSpace определяют область, эпохи защищают от старых пакетов. Нельзя считать два предмета/актёра одной сущностью только по BaseID или координате.

## Карта оригинальных точек входа (относительно Code/)
| Модуль | Штатный механизм и граница |
|---|---|
| client/main.cpp, immersive_launcher, Games, VersionDb | запуск и версия игры, Address Library, нативные адреса/хуки; не переносить ABI на другой runtime без проверки |
| client/World, Systems, Services/Generic/TransportService, server/GameServer | ECS, dispatcher, транспорт, аутентификация, доставка пакетов, локальный и сетевой жизненный цикл |
| client/Services/Generic/DiscoveryService, CharacterService обеих сторон, OwnerComponent | обнаружение NPC, назначение, spawn/despawn, владение и передача, позиции/анимации/инвентарь актёра |
| client/Systems/InterpolationSystem, AnimationSystem, OwnershipSystem | применение движения и анимаций, определение владения; не дублировать периодическим симулятором |
| client/Games/Skyrim/Forms/TESQuest.cpp, QuestService обеих сторон | TESQuestStartStopEvent, TESQuestStageEvent, TESQuestStageItemDoneEvent, scene/topic events; ScriptSetStage использует нативный SetCurrentStageID, очереди сцен/стадий и защита от повторов; сервер Party.QuestStages дедуплицирует стадии |
| InventoryService обеих сторон, TESObjectREFR, encoding/Structs/Inventory | штатный InventoryChangeEvent, Request/NotifyInventoryChanges, owner/epoch, снимки, экипировка; AddOrRemoveItem и DropOrPickUpObject. Wiki описывает ограничение исходного дропа: подбор выброшенного другим игроком не синхронизирован полностью. Проверять фактическую ревизию. |
| ObjectService обеих сторон | назначение объектов по CELL, активация, замки, script animation, содержимое контейнеров; STM должен учитывать согласованное исключение индивидуальных физических барьеров |
| CalendarService, WeatherService | серверное время, погодное состояние партии; синхронизировать время и нативный сон, не заменять сценарии Skyrim |
| CharacterService, ActorValueService, CombatService, MagicService | здоровье, эффекты, боевое состояние, возрождение, XP; сохранить нативный нелетальный исход и индивидуальный XP |
| PartyService, PlayerService, OverlayService, MenuTopicManager | группа, путешествия, диалоги, CEF-интерфейс; лидер не равен владельцу всех актёров |
| Games/SaveLoad.cpp | исходные хуки буфера форм для сетевой сериализации; обычное сохранение и загрузка остаются Skyrim |
| encoding/Messages, Opcodes, Client/ServerMessageFactory | единая схема пакетов, согласованные версии сервера и обоих клиентов |
| TiltedConnect, TiltedUI, tp_process, skyrim_ui | транспорт, оверлей и Angular UI; не заменять рабочий стек без причины |

Прямые исходники: [QuestService клиента](https://github.com/tiltedphoques/TiltedEvolution/blob/13ff0b5a934bf3016c8c898d9a019aa04e5c1fb0/Code/client/Services/Generic/QuestService.cpp), [сервер](https://github.com/tiltedphoques/TiltedEvolution/blob/13ff0b5a934bf3016c8c898d9a019aa04e5c1fb0/Code/server/Services/QuestService.cpp), [NPC](https://github.com/tiltedphoques/TiltedEvolution/blob/13ff0b5a934bf3016c8c898d9a019aa04e5c1fb0/Code/server/Services/CharacterService.cpp), [Inventory](https://github.com/tiltedphoques/TiltedEvolution/blob/13ff0b5a934bf3016c8c898d9a019aa04e5c1fb0/Code/client/Services/Generic/InventoryService.cpp), [Object](https://github.com/tiltedphoques/TiltedEvolution/blob/13ff0b5a934bf3016c8c898d9a019aa04e5c1fb0/Code/client/Services/Generic/ObjectService.cpp).

## Нормативный принцип изменения
1. Сначала установить, что уже делает закреплённый STR; изучить нативное событие, серверный маршрут, получателя, lifecycle и возможную регрессию. Проблема в игре — основание, а не повод создавать универсальную инфраструктуру.
2. Исправлять минимальную границу исходного механизма: штатное действие -> фактическое событие -> живой пакет -> нативное исполнение/применение фактического результата -> сверка. Не пересоздавать игру по журналу. Не считать совпавшие stage/HP/форму доказательством всех последствий.
3. Общая стадия по возможности исполняется через существующий ScriptSetStage; не выполнять повторно фрагменты, не менять алиасы произвольно. Разные фактические цели — разные запуски; физический барьер каждый проходит локально; автоматические общие вступления следуют лидеру; явные действия разрешены любому. Точные прежние решения в Coop-Campaign-RU.md.
4. Обычный инвентарь, NPC, двери и квестовые события не ждут диска, реплики или очередного pull. Авторитет live-состояния в памяти сервера; восстановление на основании проверяемых данных отдельно. Не уничтожать историю при ошибке, не повторять неизвестные старые операции. Отсутствие Campaigns не препятствует совместимой паре ESS подключаться и продолжать игру (решение 06.12).
5. Уникальный оригинал, обмен, личное хранилище, общий строительный ресурс действительно требуют согласования; сохранять минимальные гарантии. Нельзя просто разрешить повтор старой непроверенной выдачи ради устранения отказов.
6. ESS, профили MO2, FormID плагинов и существующее имущество не трогать вслепую. Любые изменения ABI, протокола и плагинов проверять на обеих сторонах. Сохранять прежний доступный архив/ревизию. Проверка нового и существующего ESS, загрузки, переподключения, перезапуска, отсутствия журнала и повторного действия обязательна.
7. Отличать полезность функции от качества её реализации. Не переносить старые категории required/important/obsolete как доказательство нужности; сверять реальные вызовы и зависимости. Удаление тестов не ускоряет runtime, успешная CI не доказывает игру.
