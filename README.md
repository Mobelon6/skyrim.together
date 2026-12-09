# STM — Skyrim SE 1.6.1170

The active `stm` branch reconstructs the standalone replacement for STR against the pinned upstream baseline. The candidate packaging route is for isolated two-player acceptance only, not a final release or verified save migration. Check the actual revision and CI in [current status](docs/COOP-STATUS.md) before using any artifact. [Установка и диагностика](docs/INSTALL-COOP-RU.md) describes the current candidate; preserve existing profiles, ESS, SKSE co-saves and former Campaigns data. No old profile-specific PEX is bundled. See [AGENTS.md](AGENTS.md) and [architecture](docs/architecture/README.md). Historical donor: [34c8d4de](https://github.com/Mobelon6/skyrim.together/tree/34c8d4de5a261d7168897191f4c99e4c8e8edfed).


**Verified acceptance candidate:** [STM-SE-1170-acceptance-candidate.zip](https://github.com/Mobelon6/skyrim.together/actions/runs/48386017549/artifacts/16326577503) — build `2f254a2`, [CI 48386017549](https://github.com/Mobelon6/skyrim.together/actions/runs/48386017549) success. For isolated tests on copied profiles/saves only. Known functional gaps and runtime checks remain in [COOP-STATUS](docs/COOP-STATUS.md); this is not a finished release.

---

Historical donor description follows (not current STM installation instructions):

# STM — Skyrim Together для Skyrim SE 1.6.1170

**06.12.2026 — архитектурное согласование завершено.** [Действующее соглашение по аспектам](docs/architecture/README.md), [обязательные инструкции](AGENTS.md), [план функций](docs/architecture/12-PLAN.md), [текущий статус](docs/COOP-STATUS.md), [журнал](docs/WORKLOG.md). Чистовая реконструкция на основе закреплённого STR ещё не начата: нынешний код — донор. Campaigns исключён из целевой архитектуры, но ещё присутствует в исходниках. Старые описания ниже — справка о доноре. При неопределённом аварийном расхождении инвентаря сохранность важнее исключения дублей.


Исполняемый код STM находится в `src/`. Эти файлы заменяют одноимённые файлы закреплённой версии TiltedEvolution и двух её библиотек перед компиляцией. Правки игрового поведения вносите непосредственно в исходники. Обе сборки используют `src/`. Исторические патчи доступны в [дереве 517ba1a](https://github.com/Mobelon6/skyrim.together/tree/517ba1abbfbf16aacb5f2b98a62eb981354d408d).

Рабочая ветка: **`stm`** — чистовая версия на основе архитектуры оригинального STR. Цель — полноценное совместное прохождение двумя игроками без сетевых блокировок, потерь и дублирования, с минимально необходимыми расширениями. Исходная линия [development/coop-dialogue-recovery](https://github.com/Mobelon6/skyrim.together/tree/development/coop-dialogue-recovery) сохранена; точка ответвления [d5abfe4](https://github.com/Mobelon6/skyrim.together/commit/d5abfe49d5ebe1da358389aae9bb7c3988e11ef6). Код при создании ветки не изменён. `main` остаётся исторической версией.

Начало работы: [AGENTS.md](AGENTS.md). Актуальные задачи и следующий шаг: [COOP-STATUS.md](docs/COOP-STATUS.md). Журнал: [WORKLOG.md](docs/WORKLOG.md).

**Эталон архитектуры оригинального STR:** [STR-ARCHITECTURE-RU.md](docs/STR-ARCHITECTURE-RU.md). [Аудит упрощения STM](docs/STM-SIMPLIFICATION-AUDIT-RU.md) — кандидаты на удаление, упрощение и сохранение; не разрешение на удаление без проверки.

## Структура

| Каталог | Назначение |
|---|---|
| [required/](required/) | Нужное: утверждённая основа |
| [important/](important/) | Важное: утверждённый, незавершённый функционал |
| [reusable/](reusable/) | Лишнее сейчас: полезные наработки и модели |
| [obsolete/](obsolete/) | Лишнее: отменённые механизмы; часть ещё нужна как зависимость |
| [docs/](docs/) | Требования, состояние, журнал, аудит и история |
| [.github/workflows/](.github/workflows/) | Порядок применения патчей, сборка, проверки |

Проверки находятся в `tests/`, утилиты в `tools/` каждой категории. Полная [карта структуры](docs/REPOSITORY-STRUCTURE.md) содержит назначение и правила работы с зависимостями. Не считать перенос в obsolete отключением runtime.

[Методика и сборка](DEVELOPMENT.md) · [Спецификация кампании](docs/Coop-Campaign-RU.md) · [Недвижимость](docs/HOME-CONCEPT-RU.md) · [Диалоги](docs/Party-Dialogue-and-Recovery-RU.md) · [Аудит](docs/COOP-AUDIT-2026-11-25.md) · [Лицензии](LICENSING.md) · [Actions](https://github.com/Mobelon6/skyrim.together/actions)

Доступность установочного архива и результаты игры проверять по COOP-STATUS. История предыдущих версий сохранена в [COOP-HISTORY.md](docs/COOP-HISTORY.md) и [прежнем README](https://github.com/Mobelon6/skyrim.together/blob/ea01827d081e8c0e68dd7151a1a106622c34de22/README.md).
