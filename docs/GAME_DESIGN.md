**Русский** | <a href="#Eng">[English]</a>
<div id="Rus"></div>

# Геймдизайн Space Invaders (Console Edition)

## Режимы игры

### MODE_NORMAL (Классический)
- **Цель**: Выжить как можно дольше, набирая очки
- **Враги**: Спавнятся у верха, летят вниз. Улетающие за экран просто удаляются
- **Поражение**: HP игрока = 0
- **Победа**: Нет (бесконечная игра до смерти)

### MODE_DEFENSE (Защита базы)
- **Цель**: Защитить базу (HP=10) от врагов, долетающих до низа
- **Враги**: При достижении `y >= play_height - 2` наносят 1 урон базе и удаляются
- **Поражение**: HP игрока = 0 ИЛИ HP базы = 0
- **Победа**: Нет (выживание до поражения базы или смерти игрока)

## Игровые константы (game.cpp:70-85)

| Параметр | Значение | Описание |
|----------|----------|----------|
| `PLAYER_SPEED` | 4 клетки/кадр | Скорость игрока по осям X/Y |
| `BULLET_SPEED` | 8 клеток/кадр | Скорость пуль (в 2× быстрее игрока) |
| `ENEMY_BASE_SPEED_NUM/DEN` | 1/4 | Базовая скорость врага: 0.25 клеток/кадр |
| `ENEMY_SPAWN_BASE_INTERVAL` | 90 кадров | Базовый интервал спавна (1.5 сек при 60 FPS) |
| `ENEMY_SPAWN_MIN_INTERVAL` | 0 | Минимум интервала (макс. сложность) |
| `ENEMY_SPAWN_MAX_INTERVAL` | 120 | Максимум интервала (мин. сложность, 2 сек) |
| `POWERUP_SPAWN_CHANCE` | 15% | Шанс выпадения усиления при убийстве врага |
| `POWERUP_SPEED_NUM/DEN` | 3/2 | Скорость падения усилений: 1.5 клеток/кадр (90 клеток/сек) |
| `TRIPLE_DURATION` | 480 кадров | Длительность трипл-баффов: 8 секунд |
| `TRIPLE_EXTEND` | 600 кадров | Продление при повторном подборе: 10 секунд |

## Движение и физика

### Игрок (game.cpp:260-293)
- Мгновенное перемещение на `PLAYER_SPEED` (4) за кадр
- Клавиатура: WASD / стрелки (через `input_is_held` — непрерывное удержание)
- Мышь: смещение к курсору, ограничено `PLAYER_SPEED` по каждой оси
- Границы: рамка 1..play_width-2 с учётом хитбокса спрайта (31×15) + щит (+2 по краям)

### Пули (game.cpp:309-340, 578-647)
- **Вертикальные (UP)**: `dy = -BULLET_SPEED` (-8), `dx = 0`. Символ `█` (0xDB)
- **Диагональные UR**: `dy = -8`, `dx = +4` (BULLET_SPEED/2). Символ `/`
- **Диагональные UL**: `dy = -8`, `dx = -4`. Символ `\`
- Пулы фиксированного размера: 48 UP, 32 UR, 32 UL (`get_free_bullet` в game.cpp:563-576)
- Респавн при переполнении пула — пуля просто не создаётся

### Враги (game.cpp:342-424)
- Спавн: случайная X в `[SPRITE_ENEMY_W/2+2, play_width-SPRITE_ENEMY_W/2-2]`, Y = -1
- **Скорость**: логарифмический рост во времени
  ```
  speedMult = 1 + log(1 + game_time_ticks/1000) * 4.3   (game.cpp:351)
  enemySpeedNum = ENEMY_BASE_SPEED_NUM * speedMult * 100
  enemySpeedDen = ENEMY_BASE_SPEED_DEN * 100
  ```
- Дробная скорость через аккумулятор (`enemyAccumulator`): каждый кадр `accumulator += num`, `moveSteps = accumulator / den`
- За один шаг: `enemy.y += 1`

### Усиления (game.cpp:507-544, 672-735)
- Спавн: 15% шанс при убийстве врага (`game_spawn_powerup` в game.cpp:672-690)
- Типы (равновероятно 1..3):
  1. **SHIELD** — щит: +1 поглощение урона, увеличивает хитбокс на 2 (`shield_hitbox_extra=2`)
  2. **TRIPLE_STRAIGHT** — 3 вертикальные пули (центр, x-3, x+3)
  3. **TRIPLE_DIAGONAL** — центр + 2 диагональные (x±2)
- При подборе обоих TRIPLE: +2 дополнительные диагональные (x±4, y на 1 ниже)
- Падение: фиксированная скорость 1.5 клеток/кадр через `powerupAccumulator`
- Длительность TRIPLE: 8 сек (480 тиков), продление: 10 сек (600 тиков)

## Коллизии (AABB)

### Игрок — Враг (game.cpp:374-406)
- Центр хитбокса игрока: `(player.x, player.y - SPRITE_PLAYER_H/2 - 4)` — поднят на 4 выше центра спрайта
- Половинки: `W/2 + shield_extra` по X, `H/2 + 4 + shield_extra` по Y
- **С щитом**: щит гасится, враг умирает, +50 очков, `game_update_difficulty`
- **Без щита**: HP--, враг умирает, +10 очков. Если HP<=0 → Game Over
- Игрок **НЕ респавнится** — остаётся на месте (как при щите)

### Пуля — Враг (game.cpp:438-505)
- Хитбокс врага расширен: `±W/2+2`, `±H/2+2` (SPRITE_ENEMY_W=36, H=17)
- Все 3 типа пуль проверяются одинаково
- Попадание: пуля и враг деактивируются, +100 очков, `game_update_difficulty`, 15% шанс powerup

### Игрок — Усиление (game.cpp:517-528)
- Тот же хитбокс, что игрок-враг (без +4 по Y)

### База (MODE_DEFENSE) (game.cpp:410-416, 783-792)
- Проверка: `enemy.y >= play_height - 2`
- Урон: `base_hp--` (1 за врага). При `base_hp <= 0` → Game Over

## Система очков (game.cpp:66, 255-258, 397, 391, 452, 476, 497)

| Действие | Очки |
|----------|------|
| Выживание | +1 каждую секунду (каждые 60 тиков) |
| Столкновение с врагом (без щита, выжил) | +10 |
| Убийство врага щитом | +50 |
| Убийство врага пулей | +100 |

## Динамическая сложность (game.cpp:741-781)

**Принцип**: Интервал спавна адаптируется под то, на какой высоте игрок убивает врагов.

```
targetY = play_height * 2/3    // Верхние 2/3 экрана — "зона комфорта"
diff = killed_enemy_y - targetY

diff < -5  (враг умер далеко ВЫШЕ цели) → игрок успевает → УСКОРЯЕМ спавн (interval -= 2)
diff > 5   (враг умер НИЖЕ цели)        → игрок не успевает → ЗАМЕДЛЯЕМ спавн (interval += 1)
```

Ограничения: `ENEMY_SPAWN_MIN_INTERVAL (0)` .. `ENEMY_SPAWN_MAX_INTERVAL (120)`

## Уровни и прогрессия

- **Нет явных уровней** — сложность растёт бесконечно через:
  1. Логарифмическое ускорение врагов (`speedMult` в game.cpp:351)
  2. Адаптивный интервал спавна (`game_update_difficulty`)
- Игра бесконечна до смерти игрока/базы

## Автосохранение и меню

- **Автосейв**: каждые 60 тиков (1 сек) → `saves_autosave()` (game.cpp:235-239)
- **Пауза (ESC)**: `game_toggle_pause()` → сохраняет, в меню паузы (MENU_PAUSE) крупный шрифт не нужен (играющий шрифт)
- **Выход в меню**: `game_exit_to_menu()` → автосейв, стоп музыка, крупный шрифт, MENU_MAIN
- **Game Over**: автосейв удаляется (`saves_delete_autosave`), крупный шрифт, MENU_GAME_OVER
- **Загрузка сохранения**: `show_save_preview=1` → превью сцены, ждёт нажатия клавиши

## Таблица рекордов

- Два файла: `leaderboard_normal.dat`, `leaderboard_defense.dat` (leaderboard.cpp:39-40)
- **Политика**: 1 запись на игрока — хранится ЛУЧШИЙ скор
- Сортировка: по убыванию score, при равенстве — старые выше (по timestamp)
- Ранг игрока показывается в меню HIGHSCORES

## Музыка

- 3 трека меню (`menu1-3.wav`), 3 трека игры (`game1-3.wav`) (audio.cpp:33-41)
- Случайный выбор внутри категории при запуске (`audio_play_music`)
- `PlaySound` с `SND_ASYNC | SND_LOOP | SND_FILENAME`
- Меню: `MUS_MENU_1`, Игра: `MUS_GAME_1`

## Визуал

- **Спрайты** (sprites.cpp):
  - Игрок: 31×15, многострочный ASCII-арт
  - Враг: 17×36, два слоя (красный основной + зелёные части)
  - Пули: `█` (верт.), `/` `\` (диаг.)
  - Усиления: 3×3 компактные (`@` щит, `|||` тройной прямой, `/|\` диагональный)
- **Рамка**: `+`, `-`, `|` по периметру игровой области
- **HUD** (renderer.cpp:618-669): SCORE (жёлтый), LIVES (красный), BASE HP (defense), активные баффы с таймерами в секундах
- **Шрифты**: спрайтовый 6×6 для меню (font.bin), обычный 1×1 для игры

---

<a href="#Rus">[Русский]</a> | **English**
<div id="Eng"></div>

# Game Design of Space Invaders (Console Edition)

## Game Modes

### MODE_NORMAL (Classic)
- **Goal**: Survive as long as possible, scoring points
- **Enemies**: Spawn at top, fly down. Off-screen enemies simply removed
- **Loss**: Player HP = 0
- **Win**: None (endless until death)

### MODE_DEFENSE (Base Defense)
- **Goal**: Protect base (HP=10) from enemies reaching bottom
- **Enemies**: On reaching `y >= play_height - 2` deal 1 base damage and disappear
- **Loss**: Player HP = 0 OR Base HP = 0
- **Win**: None (survive until base or player dies)

## Game Constants (game.cpp:70-85)

| Parameter | Value | Description |
|-----------|-------|-------------|
| `PLAYER_SPEED` | 4 cells/frame | Player movement speed on X/Y axes |
| `BULLET_SPEED` | 8 cells/frame | Bullet speed (2× player speed) |
| `ENEMY_BASE_SPEED_NUM/DEN` | 1/4 | Base enemy speed: 0.25 cells/frame |
| `ENEMY_SPAWN_BASE_INTERVAL` | 90 frames | Base spawn interval (1.5 sec at 60 FPS) |
| `ENEMY_SPAWN_MIN_INTERVAL` | 0 | Min interval (max difficulty) |
| `ENEMY_SPAWN_MAX_INTERVAL` | 120 | Max interval (min difficulty, 2 sec) |
| `POWERUP_SPAWN_CHANCE` | 15% | Chance to drop powerup on enemy kill |
| `POWERUP_SPEED_NUM/DEN` | 3/2 | Powerup fall speed: 1.5 cells/frame (90 cells/sec) |
| `TRIPLE_DURATION` | 480 frames | Triple-shot buff duration: 8 seconds |
| `TRIPLE_EXTEND` | 600 frames | Extension on re-pickup: 10 seconds |

## Movement & Physics

### Player (game.cpp:260-293)
- Instant movement by `PLAYER_SPEED` (4) per frame
- Keyboard: WASD / arrows (via `input_is_held` — continuous hold)
- Mouse: offset toward cursor, clamped to `PLAYER_SPEED` per axis
- Bounds: border 1..play_width-2 accounting for sprite hitbox (31×15) + shield (+2 edges)

### Bullets (game.cpp:309-340, 578-647)
- **Vertical (UP)**: `dy = -BULLET_SPEED` (-8), `dx = 0`. Char `█` (0xDB)
- **Diagonal UR**: `dy = -8`, `dx = +4` (BULLET_SPEED/2). Char `/`
- **Diagonal UL**: `dy = -8`, `dx = -4`. Char `\`
- Fixed-size pools: 48 UP, 32 UR, 32 UL (`get_free_bullet` in game.cpp:563-576)
- Pool overflow → bullet simply not created

### Enemies (game.cpp:342-424)
- Spawn: random X in `[SPRITE_ENEMY_W/2+2, play_width-SPRITE_ENEMY_W/2-2]`, Y = -1
- **Speed**: logarithmic growth over time
  ```
  speedMult = 1 + log(1 + game_time_ticks/1000) * 4.3   (game.cpp:351)
  enemySpeedNum = ENEMY_BASE_SPEED_NUM * speedMult * 100
  enemySpeedDen = ENEMY_BASE_SPEED_DEN * 100
  ```
- Fractional speed via accumulator (`enemyAccumulator`): each frame `accumulator += num`, `moveSteps = accumulator / den`
- Per step: `enemy.y += 1`

### Powerups (game.cpp:507-544, 672-735)
- Spawn: 15% chance on enemy kill (`game_spawn_powerup` in game.cpp:672-690)
- Types (equal 1..3):
  1. **SHIELD** — shield: absorbs 1 hit, expands hitbox by 2 (`shield_hitbox_extra=2`)
  2. **TRIPLE_STRAIGHT** — 3 vertical bullets (center, x-3, x+3)
  3. **TRIPLE_DIAGONAL** — center + 2 diagonals (x±2)
- Both TRIPLE active: +2 extra diagonals (x±4, y 1 lower)
- Fall: fixed 1.5 cells/frame via `powerupAccumulator`
- TRIPLE duration: 8 sec (480 ticks), extension: 10 sec (600 ticks)

## Collisions (AABB)

### Player — Enemy (game.cpp:374-406)
- Player hitbox center: `(player.x, player.y - SPRITE_PLAYER_H/2 - 4)` — raised 4 above sprite center
- Half-sizes: `W/2 + shield_extra` (X), `H/2 + 4 + shield_extra` (Y)
- **With shield**: shield consumed, enemy dies, +50 pts, `game_update_difficulty`
- **Without shield**: HP--, enemy dies, +10 pts. If HP<=0 → Game Over
- Player **does NOT respawn** — stays in place (like with shield)

### Bullet — Enemy (game.cpp:438-505)
- Enemy hitbox expanded: `±W/2+2`, `±H/2+2` (SPRITE_ENEMY_W=36, H=17)
- All 3 bullet types checked identically
- Hit: bullet + enemy deactivated, +100 pts, `game_update_difficulty`, 15% powerup chance

### Player — Powerup (game.cpp:517-528)
- Same hitbox as player-enemy (without +4 Y)

### Base (MODE_DEFENSE) (game.cpp:410-416, 783-792)
- Check: `enemy.y >= play_height - 2`
- Damage: `base_hp--` (1 per enemy). At `base_hp <= 0` → Game Over

## Scoring System (game.cpp:66, 255-258, 397, 391, 452, 476, 497)

| Action | Points |
|--------|--------|
| Survival | +1 per second (every 60 ticks) |
| Enemy collision (survived, no shield) | +10 |
| Kill with shield | +50 |
| Kill with bullets | +100 |

## Dynamic Difficulty (game.cpp:741-781)

**Principle**: Spawn interval adapts to the height at which player kills enemies.

```
targetY = play_height * 2/3    // Upper 2/3 = "comfort zone"
diff = killed_enemy_y - targetY

diff < -5  (enemy died far ABOVE target) → player keeping up → SPEED UP spawn (interval -= 2)
diff > 5   (enemy died BELOW target)     → player struggling → SLOW DOWN spawn (interval += 3)
```

Clamped: `ENEMY_SPAWN_MIN_INTERVAL (0)` .. `ENEMY_SPAWN_MAX_INTERVAL (120)`

## Levels & Progression

- **No explicit levels** — infinite difficulty scaling via:
  1. Logarithmic enemy acceleration (`speedMult` in game.cpp:351)
  2. Adaptive spawn interval (`game_update_difficulty`)
- Game endless until player/base death

## Autosave & Menus

- **Autosave**: every 60 ticks (1 sec) → `saves_autosave()` (game.cpp:235-239)
- **Pause (ESC)**: `game_toggle_pause()` → saves, pause menu (MENU_PAUSE), large font NOT needed (game font)
- **Exit to menu**: `game_exit_to_menu()` → autosave, stop music, large font, MENU_MAIN
- **Game Over**: autosave deleted (`saves_delete_autosave`), large font, MENU_GAME_OVER
- **Load save**: `show_save_preview=1` → scene preview, waits for key press

## Leaderboard

- Two files: `leaderboard_normal.dat`, `leaderboard_defense.dat` (leaderboard.cpp:39-40)
- **Policy**: 1 entry per player — stores BEST score only
- Sorting: descending score, ties → older first (by timestamp)
- Player rank shown in HIGHSCORES menu

## Music

- 3 menu tracks (`menu1-3.wav`), 3 game tracks (`game1-3.wav`) (audio.cpp:33-41)
- Random pick within category on start (`audio_play_music`)
- `PlaySound` with `SND_ASYNC | SND_LOOP | SND_FILENAME`
- Menu: `MUS_MENU_1`, Game: `MUS_GAME_1`

## Visuals

- **Sprites** (sprites.cpp):
  - Player: 31×15, multi-line ASCII with engines
  - Enemy: 17×36, two layers (red base + green details/eyes)
  - Bullets: `█` (vert.), `/` `\` (diag.)
  - Powerups: 3×3 compact (`@` shield, `|||` triple straight, `/|\` diagonal)
- **Border**: `+`, `-`, `|` around play area
- **HUD** (renderer.cpp:618-669): SCORE (yellow), LIVES (red), BASE HP (defense), active buffs with timers in seconds
- **Fonts**: sprite 6×6 for menus (font.bin), regular 1×1 for game