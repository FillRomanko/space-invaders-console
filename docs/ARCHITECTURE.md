**Русский** | <a href="#Eng">[English]</a>
<div id="Rus"></div>

# Архитектура Space Invaders (Console Edition)

## Обзор

Проект построен по модульному принципу: каждая подсистема изолирована в своём `.cpp`/`.h` файле и общается через единую структуру `AppState` (определена в `Include/core/types.h`). Основной цикл в `main.cpp` управляет последовательностью: ввод → логика → рендер.

## Структура модулей

| Модуль | Файлы | Ответственность |
|--------|-------|-----------------|
| **Core/Types** | `Include/core/types.h` | Все POD-структуры, константы, enums, цветовые константы |
| **Main/Entry** | `src/main.cpp` | Инициализация консоли, подсистем, главный цикл (60 FPS fixed timestep) |
| **Console** | `src/render/console.cpp`, `Include/render/console.h` | Создание консоли, настройка шрифтов (Consolas 5x8 для игры, 10x20 для меню), двойная буферизация |
| **Renderer** | `src/render/renderer.cpp`, `Include/render/renderer.h` | Двойная буферизация в памяти (`g_backBuffer`), спрайты, UI, меню, презентация кадра |
| **Sprites** | `src/render/sprites.cpp`, `Include/render/sprites.h` | ASCII-арты: игрок (31×15), враг (17×36), пули, усиления (3×3) |
| **Input** | `src/input/input.cpp`, `Include/input/input.h` | Неблокирующий ввод: `PeekConsoleInput`/`ReadConsoleInput`, клавиатура (held/pressed), мышь, ресайз окна |
| **Game Logic** | `src/game/game.cpp`, `Include/game/game.h` | Игровой тик, физика, спавн, коллизии, динамическая сложность, пауза, автосохранение |
| **Menu** | `src/game/menu.cpp`, `Include/game/menu.h` | FSM меню: main, pause, game over, highscores, saves, change name |
| **Audio** | `src/audio/audio.cpp`, `Include/audio/audio.h` | Фоновая музыка через `PlaySound` (WinMM), 3 трека меню + 3 трека игры, случайный выбор |
| **Save System** | `src/data/save_system.cpp`, `Include/data/save_system.h` | Автосохранение (1 сек), ручное сохранение, загрузка, список, удаление. XOR-шифрование + чексумма |
| **Leaderboard** | `src/data/leaderboard.cpp`, `Include/data/leaderboard.h` | Таблица рекордов на 2 режима, 1 запись на игрока (лучший скор), XOR + чексумма |

## Ключевые архитектурные решения

### 1. Отсутствие STL и динамической памяти
- Все массивы фиксированного размера: `MAX_ENEMIES=64`, `MAX_BULLETS=112`, `MAX_POWERUPS=32` (`Include/core/types.h:15-21`)
- Память под игровое состояние < 2 МБ
- Структуры — POD, сериализуются в файл через `memcpy`/`WriteFile`

### 2. Двойная буферизация в памяти
- `renderer.cpp:56-58` — один `CHAR_INFO* g_backBuffer` размером с консольный буфер
- Каждый кадр: `renderer_clear` → draw calls → `renderer_present` (`WriteConsoleOutputA` один раз)
- Никакого переключения консольных буферов (`hBuffer[1]` не используется)

### 3. Fixed Timestep (60 FPS)
- `main.cpp:136-152` — `QueryPerformanceCounter` + `Sleep` для точного 1/60 сек
- Физика детерминистична: скорости в клетках/кадр, аккумуляторы для дробных скоростей

### 4. Спрайтовый шрифт (Font Atlas)
- `renderer.cpp:205-274`, `types.h:34-39` — 96 символов (ASCII 32..127), каждый 6×6
- Файл `assets/sprites/font.bin` загружается в `FontAtlas`
- Два режима консольного шрифта (`console.cpp`):
  - **FONT_MODE_GAME** (Consolas 5×8) — игра, пауза (мелкий, больше помещается)
  - **FONT_MODE_MENU** (Consolas 10×20) — меню, рекорды, сохранения (крупный)

### 5. Асинхронный ввод без блокировки
- `input.cpp:51-224` — `PeekConsoleInput` проверяет наличие событий, `ReadConsoleInput` читает их
- Разделение `key_pressed` (только этот кадр) и `key_held` (физическое удержание)
- Мышь: координаты переводит в локальные игровые (`offsetX/Y`)

### 6. Шифрование сохранений и рекордов
- `save_system.cpp:47-64` — XOR с ключом `SAVE_KEY` + позиционная соль `i*7+13`
- Чексумма: `sum = sum * 31 ^ byte`, seed = `0x12345678` (`saves_checksum`)
- Валидация при загрузке: magic + checksum + имя игрока

## Поток данных за кадр

```
main.cpp (loop)
  ├─ input_poll() → InputState (key_pressed, key_held, mouse_x/y, input_chars)
  ├─ if (in_menu)
  │     └─ menu_handle_input() → меняет menuState, запускает игру
  └─ else
        └─ game_tick() → обновляет GameState (player, enemies, bullets, powerups)
              ├─ Управление (клавиатура + мышь)
              ├─ Стрельба (пулы пуль: up/ur/ul)
              ├─ Спавн врагов (адаптивный интервал)
              ├─ Движение врагов (логарифмическая скорость)
              ├─ Коллизии (AABB: игрок-враг, пуля-враг, игрок-powerup)
              ├─ Динамическая сложность (game_update_difficulty)
              ├─ Автосохранение (каждые 60 тиков → saves_autosave)
              └─ Проверка win/lose
  ├─ renderer_clear() → g_backBuffer заполняется фоном
  ├─ renderer_draw_frame() → рамка
  ├─ if (in_menu) → renderer_draw_*menu()
  └─ else → renderer_draw_player/enemies/bullets/powerups/ui
  └─ renderer_present() → WriteConsoleOutputA (один системный вызов)
```

## RNG (LCG)
- `game.cpp:87-98` — Linear Congruential Generator: `state = state * 1664525 + 1013904223`
- Детерминистичен, быстр, без зависимостей. Инициализируется `time ^ GetTickCount64`

---

<a href="#Rus">[Русский]</a> | **English**
<div id="Eng"></div>

# Architecture of Space Invaders (Console Edition)

## Overview

The project follows a modular design: each subsystem lives in its own `.cpp`/`.h` pair and communicates via a single `AppState` structure (defined in `Include/core/types.h`). The main loop in `main.cpp` orchestrates: input → logic → render.

## Module Structure

| Module | Files | Responsibility |
|--------|-------|----------------|
| **Core/Types** | `Include/core/types.h` | All POD structs, constants, enums, color constants |
| **Main/Entry** | `src/main.cpp` | Console init, subsystems init, main loop (60 FPS fixed timestep) |
| **Console** | `src/render/console.cpp`, `Include/render/console.h` | Console creation, font setup (Consolas 5x8 game, 10x20 menu), double buffering |
| **Renderer** | `src/render/renderer.cpp`, `Include/render/renderer.h` | In-memory double buffering (`g_backBuffer`), sprites, UI, menus, frame presentation |
| **Sprites** | `src/render/sprites.cpp`, `Include/render/sprites.h` | ASCII art: player (31×15), enemy (17×36), bullets, powerups (3×3) |
| **Input** | `src/input/input.cpp`, `Include/input/input.h` | Non-blocking input: `PeekConsoleInput`/`ReadConsoleInput`, keyboard (held/pressed), mouse, window resize |
| **Game Logic** | `src/game/game.cpp`, `Include/game/game.h` | Game tick, physics, spawning, collisions, dynamic difficulty, pause, autosave |
| **Menu** | `src/game/menu.cpp`, `Include/game/menu.h` | Menu FSM: main, pause, game over, highscores, saves, change name |
| **Audio** | `src/audio/audio.cpp`, `Include/audio/audio.h` | Background music via `PlaySound` (WinMM), 3 menu tracks + 3 game tracks, random selection |
| **Save System** | `src/data/save_system.cpp`, `Include/data/save_system.h` | Autosave (1 sec), manual save, load, list, delete. XOR encryption + checksum |
| **Leaderboard** | `src/data/leaderboard.cpp`, `Include/data/leaderboard.h` | Highscore table per mode, 1 entry per player (best score), XOR + checksum |

## Key Architectural Decisions

### 1. No STL / No Dynamic Allocation
- All arrays fixed-size: `MAX_ENEMIES=64`, `MAX_BULLETS=112`, `MAX_POWERUPS=32` (`Include/core/types.h:15-21`)
- Game state memory < 2 MB (hard project constraint)
- Structs are POD, serialized to file via `memcpy`/`WriteFile`

### 2. In-Memory Double Buffering
- `renderer.cpp:56-58` — single `CHAR_INFO* g_backBuffer` sized to console buffer
- Each frame: `renderer_clear` → draw calls → `renderer_present` (`WriteConsoleOutputA` once)
- No console buffer switching (`hBuffer[1]` unused)

### 3. Fixed Timestep (60 FPS)
- `main.cpp:136-152` — `QueryPerformanceCounter` + `Sleep` for precise 1/60 sec
- Deterministic physics: speeds in cells/frame, accumulators for fractional speeds

### 4. Sprite Font Atlas
- `renderer.cpp:205-274`, `types.h:34-39` — 96 chars (ASCII 32..127), each 6×6
- File `assets/sprites/font.bin` loaded into `FontAtlas`
- Two console font modes (`console.cpp`):
  - **FONT_MODE_GAME** (Consolas 5×8) — game, pause (small, more fits)
  - **FONT_MODE_MENU** (Consolas 10×20) — menus, highscores, saves (large)

### 5. Non-Blocking Async Input
- `input.cpp:51-224` — `PeekConsoleInput` checks for events, `ReadConsoleInput` reads them
- Separation of `key_pressed` (this frame only) and `key_held` (physical hold state)
- Mouse: coordinates translated to local game coords (`offsetX/Y`)

### 6. Save/Leaderboard Encryption
- `save_system.cpp:47-64` — XOR with `SAVE_KEY` + positional salt `i*7+13`
- Checksum: `sum = sum * 31 ^ byte`, seed = `0x12345678` (`saves_checksum`)
- Validation on load: magic + checksum + player name match

## Per-Frame Data Flow

```
main.cpp (loop)
  ├─ input_poll() → InputState (key_pressed, key_held, mouse_x/y, input_chars)
  ├─ if (in_menu)
  │     └─ menu_handle_input() → changes menuState, starts game
  └─ else
        └─ game_tick() → updates GameState (player, enemies, bullets, powerups)
              ├─ Controls (keyboard + mouse)
              ├─ Shooting (bullet pools: up/ur/ul)
              ├─ Enemy spawn (adaptive interval)
              ├─ Enemy movement (logarithmic speed)
              ├─ Collisions (AABB: player-enemy, bullet-enemy, player-powerup)
              ├─ Dynamic difficulty (game_update_difficulty)
              ├─ Autosave (every 60 ticks → saves_autosave)
              └─ Win/lose check
  ├─ renderer_clear() → g_backBuffer filled with background
  ├─ renderer_draw_frame() → border
  ├─ if (in_menu) → renderer_draw_*menu()
  └─ else → renderer_draw_player/enemies/bullets/powerups/ui
  └─ renderer_present() → WriteConsoleOutputA (single syscall)
```

## RNG (LCG)
- `game.cpp:87-98` — Linear Congruential Generator: `state = state * 1664525 + 1013904223`
- Deterministic, fast, no dependencies. Seeded with `time ^ GetTickCount64`