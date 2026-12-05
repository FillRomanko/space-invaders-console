# FOR AGENTS — Quick Start Guide for Space Invaders Console

> **Read this first.** This file distills the essential knowledge to work effectively with this codebase without reading every file.

---

## One-Paragraph Project Summary

A **Windows console Space Invaders clone** written in **C++ (Win32 API only, no STL, no dynamic allocation)**. Hard memory limit **< 2 MB**. Runs at **60 FPS fixed timestep** with **in-memory double buffering** (`WriteConsoleOutputA` once per frame). Input via **async `PeekConsoleInput`/`ReadConsoleInput`** (keyboard held/pressed + mouse). Two game modes: **Normal** (survival) and **Defense** (protect base). Features: dynamic difficulty, powerups (shield, triple shot), autosave (1/sec), encrypted saves/leaderboard (XOR + checksum), sprite font atlas (6×6 chars).

---

## Critical Files to Know (Read These First)

| File | Why It Matters |
|------|----------------|
| `Include/core/types.h` | **Single source of truth** — all structs, constants, enums, colors, magic numbers. Start here. |
| `src/main.cpp` | Entry point, subsystem init order, main loop (60 FPS fixed timestep), render pipeline. |
| `src/game/game.cpp` | **All gameplay logic**: `game_tick()` (the heart), movement, spawn, collisions, difficulty, autosave. |
| `src/render/renderer.cpp` | Draw primitives, back-buffer (`g_backBuffer`), sprite font, all `renderer_draw_*` functions. |
| `src/input/input.cpp` | Async input polling, `key_pressed` vs `key_held`, mouse coordinate translation. |
| `src/data/save_system.cpp` | Save/load, encryption (XOR + positional salt), checksum, autosave file naming. |

---

## Key Architectural Patterns (Don't Fight These)

### 1. **No STL, No `new`/`delete` (except `g_backBuffer`)**
- All arrays fixed-size in `types.h`: `MAX_ENEMIES=64`, `MAX_BULLETS=112` (split 48/32/32), `MAX_POWERUPS=32`
- Structs are **POD** — serialized via `memcpy`/`WriteFile`/`ReadFile`
- Pool allocation pattern: `get_free_bullet()` searches inactive slots first, then expands to `max_count`

### 2. **Single `AppState` Passed Everywhere**
- Defined in `types.h:302-349` — contains **everything**: console handles, game state, menu state, timing, audio, player name
- Subsystems take `AppState*` — no globals (except `g_rng_state`, `g_key_held`, `g_backBuffer`, `g_nameInput`)

### 3. **Fixed Timestep = Deterministic Physics**
- `main.cpp:136-152` — `QueryPerformanceCounter` + `Sleep` to hit 16.666ms/frame
- Speeds in **cells per frame** (integers or fixed-point via accumulators)
- No delta-time physics — `dt` passed to `game_tick` but unused

### 4. **In-Memory Double Buffering (Not Console Buffer Switching)**
- `renderer.cpp:56-58` — one `CHAR_INFO* g_backBuffer` = console buffer size
- Frame: `renderer_clear()` → draw calls → `renderer_present()` (`WriteConsoleOutputA` once)
- `hBuffer[1]` exists in `AppState` but **unused**

### 5. **Two Console Font Modes (Consolas)**
- **GAME** (5×8) — small, fits 300×150 play area. Used for: gameplay, pause
- **MENU** (10×20) — large. Used for: main menu, highscores, saves, change name, game over
- Switch via `renderer_set_font_mode(app, isLargeFont)` — recreates `g_backBuffer`

### 6. **Input: `key_pressed` (this frame) vs `key_held` (physical state)**
- `input.cpp:67` — `key_pressed` cleared every frame, set on key down (including auto-repeat)
- `key_held` persists across frames — used for continuous movement
- Mouse coords translated to **local game space** (`- offsetX/Y`)

### 7. **Sprite Font Atlas (6×6 per char, 96 chars)**
- `assets/sprites/font.bin` → `FontAtlas` in `GameState`
- `font_draw_char/str/int/menu` — fallback to 1×1 text if not loaded
- Menu rendering uses this; game rendering uses 1×1 `renderer_draw_str`

### 8. **Saves/Leaderboard: XOR Encryption + Custom Checksum**
- Key: `SAVE_KEY` / `LEADERBOARD_KEY` (in `save_system.cpp:41-42`)
- Algorithm: `byte[i] ^= key[i % keylen] ^ (i*7 + 13)` — symmetric
- Checksum: `sum = sum * 31 ^ byte`, seed `0x12345678`
- Validation on load: magic + checksum + player name match

---

## Gameplay Logic Cheat Sheet

### `game_tick()` Order (game.cpp:227-548)
1. Early return if paused/game_over/in_menu/show_save_preview
2. `game_time_ticks++`, autosave timer (60 ticks = 1 sec)
3. Buff timers decrement (triple_straight, triple_diagonal, shoot_cooldown)
4. **+1 score/sec** (every 60 ticks)
5. **Player input** (keyboard `input_is_held` + mouse, clamped to `PLAYER_SPEED`)
6. **Shooting** (Space/LMB + cooldown=0 → `game_player_shoot()`, cooldown=3)
7. **ESC** → pause
8. **Bullets update** (3 arrays: up, ur, ul — deactivate off-screen)
9. **Enemy spawn** (timer → `game_spawn_enemy()`)
10. **Enemy movement** (log speed via accumulator, step-by-step)
    - Player-enemy collision (AABB, shield logic)
    - Base damage (DEFENSE mode)
    - Off-screen cleanup
11. **Dead enemy removal** (array compaction)
12. **Bullet-enemy collisions** (3 loops, expanded hitbox ±2, +100 pts, 15% powerup)
13. **Powerup update** (fall via accumulator, player pickup, off-screen cleanup)
14. **Dead powerup removal** (array compaction)
15. `game_check_win_lose()` (base HP check for DEFENSE)

### Dynamic Difficulty (game.cpp:741-781)
```cpp
targetY = play_height * 2/3;  // Upper 2/3 = "good"
diff = killed_enemy_y - targetY;
if (diff < -5) interval -= 2;  // Too easy → faster spawn
else if (diff > 5) interval += 3;  // Too hard → slower spawn
Clamp: [0, 120]
```

### Enemy Speed Formula (game.cpp:351)
```cpp
speedMult = 1.0f + logf(1.0f + game_time_ticks / 1000.0f) * 4.3f;
enemySpeedNum = ENEMY_BASE_SPEED_NUM * speedMult * 100;
enemySpeedDen = ENEMY_BASE_SPEED_DEN * 100;
// Accumulator: accumulator += num; moveSteps = accumulator / den;
```

### Powerup Types (types.h:99-104, game.cpp:709-735)
| Type | Effect | Duration/Stacking |
|------|--------|-------------------|
| `SHIELD` | Absorbs 1 hit, hitbox +2 | No stack, consumed on hit |
| `TRIPLE_STRAIGHT` | +2 vertical bullets (x±3) | 8s, extend +10s on re-pickup |
| `TRIPLE_DIAGONAL` | +2 diagonal bullets (x±2) | 8s, extend +10s on re-pickup |
| Both TRIPLE | +2 extra diagonals (x±4, y-1) | — |

---

## Common Tasks & Where to Look

| Task | File(s) |
|------|---------|
| Add new enemy type | `types.h` (Enemy struct), `game.cpp` (spawn, movement, collision), `sprites.cpp`, `renderer.cpp` |
| Change player speed | `game.cpp:70` (`PLAYER_SPEED`) |
| Adjust difficulty curve | `game.cpp:351` (speedMult formula), `game.cpp:741-781` (spawn interval logic) |
| Add new powerup | `types.h:99-104` (enum), `game.cpp:672-735` (spawn/collect), `sprites.cpp`, `renderer.cpp:585-612` |
| Modify scoring | `game.cpp:66, 255-258, 391, 397, 452, 476, 497` |
| Change save format | `types.h:206-229` (SaveSlot), `save_system.cpp:149-216` (prepare_save_slot) |
| Add menu item | `types.h:117-127` (MenuState), `menu.cpp` (handler), `renderer.cpp` (draw), `main.cpp` (render switch) |
| Debug input | `input.cpp:51-224` — `input_poll` logs events, check `key_pressed` vs `key_held` |
| Profile rendering | `renderer.cpp:958-975` — `renderer_present` is the only syscall/frame |

---

## Gotchas / Non-Obvious Behaviors

1. **Player never respawns on hit** — stays in place, HP--. Only respawns on *death* (HP=0) in `game_player_death()` — but that sets `game_over=1` immediately. So: **one life per game** (3 HP = 3 hits).

2. **Bullet pools are separate arrays** — `bullets_up[48]`, `bullets_ur[32]`, `bullets_ul[32]`. Iterated separately. `get_free_bullet` manages each pool independently.

3. **Enemy movement is step-based** — `moveSteps` can be >1 per frame at high speed. Collision checked **each step** (game.cpp:367).

4. **Autosave filename changes every second** — `saves_autosave()` creates new file, deletes old `app->autosaveFilename`. On load, loaded file becomes new autosave file.

5. **Pause uses GAME font (small)** — `game_toggle_pause()` calls `renderer_set_font_mode(app, false)`. Only "true" menus (main, highscores, saves, change name, game over) use large font.

6. **Leaderboard: one entry per player** — `leaderboard_add_score` removes all existing entries for that name, keeps only best score.

7. **RNG is LCG, not `rand()`** — `game.cpp:87-98`. Deterministic given seed (`time ^ GetTickCount64`).

8. **No delta-time in physics** — `dt` passed to `game_tick` but ignored. Fixed 60 FPS assumed everywhere.

---

## Build/Run Notes

- **Compiler**: MSVC (Windows), C++17
- **Dependencies**: `winmm.lib` (for `PlaySound`), nothing else
- **Assets required at runtime** (relative to .exe):
  - `assets/sprites/font.bin` — sprite font (generated separately)
  - `assets/audio/menu1-3.wav`, `game1-3.wav` — music (copied post-build)
- **Run from project root** or copy assets to build output dir

---

## TL;DR for Fast Onboarding

1. Read `Include/core/types.h` — understand all data structures
2. Read `src/main.cpp` — see init order and main loop
3. Read `src/game/game.cpp` `game_tick()` — understand gameplay flow
4. Check `src/render/renderer.cpp` for draw primitives if modifying visuals
5. Everything else is subsystems called from the above

**Memory budget**: ~2 MB total. `GameState` ~1.2 MB, `AppState` ~0.3 MB, back-buffer ~0.5 MB (at 320×180).

---

*Generated for AI agents. Human developers: see `docs/ARCHITECTURE.md` and `docs/GAME_DESIGN.md` for full details.*