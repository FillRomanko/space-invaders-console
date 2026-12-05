#include "../../Include/game/game.h"
#include "../../Include/game/menu.h"
#include "../../Include/core/types.h"
#include "../../Include/render/sprites.h"
#include "../../Include/audio/audio.h"
#include "../../Include/data/save_system.h"
#include "../../Include/data/leaderboard.h"
#include "../../Include/render/renderer.h"
#include <windows.h>
#include <cstdlib>
#include <ctime>
#include <cmath>

// ============================================================
// Игровая подсистема (Game Subsystem)
// ============================================================
// Основная игровая логика: инициализация, тик (60 FPS), физика, спавн, коллизии.
//
// Архитектура:
//   game_init_new()        -- новая игра (MODE_NORMAL/DEFENSE), полный сброс состояния
//   game_init_from_save()  -- доп. инициализация после загрузки сейва
//   game_tick()            -- ГЛАВНЫЙ ТИК: ввод, движение, пули, враги, усиления, коллизии, автосейв
//   game_player_shoot()    -- создание пуль (обычные + triple straight/diagonal)
//   game_spawn_enemy()     -- спавн врага в случайной X позиции у верха
//   game_spawn_powerup()   -- спавн усиления при убийстве врага (шанс 15%)
//   game_collect_powerup() -- применение эффекта усиления (shield, triple straight, triple diagonal)
//   game_update_difficulty() -- динамическая сложность: подстройка интервала спавна под уровень игры
//   game_damage_base()     -- урон базе (MODE_DEFENSE)
//   game_player_death()    -- обработка смерти игрока (HP, респавн, game over)
//   game_check_win_lose()  -- проверка условий победы/поражения (только база для DEFENSE)
//   game_toggle_pause()    -- пауза/резюме (меняет шрифт, меню, автосейв)
//   game_exit_to_menu()    -- выход в главное меню (стоп музыка, автосейв, крупный шрифт)
//   game_start()           -- запуск новой игры: мелкий шрифт -> init
//
// Константы:
//   PLAYER_SPEED = 4 клеток/кадр
//   BULLET_SPEED = 8 клеток/кадр
//   ENEMY_BASE_SPEED = 1/4 клетки/кадр (растёт логарифмически по времени)
//   ENEMY_SPAWN_INTERVAL = 90..120 кадров (1.5..2 сек), адаптируется под игру
//   POWERUP_SPEED = 3/2 = 1.5 клеток/кадр (90 клеток/сек при 60 FPS)
//   TRIPLE_DURATION = 8 сек, TRIPLE_EXTEND = 10 сек
//
// RNG: LCG (Linear Congruential Generator) — детерминистичный, быстрый, без зависимостей.
//   g_rng_state — глобальное состояние, инициализируется time ^ GetTickCount64.
//   rng_next() — следующий uint32.
//   rng_range(min, max) — равномерное распределение в диапазоне.
//
// Режимы игры (GameMode):
//   MODE_NORMAL -- классический: враги летят вниз, цель — выжить и набрать очки
//   MODE_DEFENSE -- защита базы: враги, дошедшие до низа, наносят урон базе (10 HP)
//
// Физика движения (fixed timestep 60 FPS):
//   Игрок: мгновенное движение на PLAYER_SPEED (4) за кадр по удерживаемым клавишам/мыши.
//   Пули: BULLET_SPEED (8) за кадр. Вертикальные + диагональные (UR/UL со скоростью X = BULLET_SPEED/2).
//   Враги: дробная скорость через аккумулятор (enemySpeedNum/enemySpeedDen).
//          speedMult = 1 + log(1 + time/1000) * 4.3 — логарифмический рост.
//   Усиления: фиксированная дробная скорость через аккумулятор (POWERUP_SPEED_NUM/DEN).
//
// Коллизии (AABB):
//   Игрок-Враг: хитбокс игрока = центр спрайта (x, y - H/2 - 4) ± W/2 (±щит) по X, ± H/2+4 (±щит) по Y.
//   Пуля-Враг: расширенный хитбокс врага ± W/2+2, ± H/2+2.
//   Игрок-Усиление: тот же хитбокс, что и игрок-враг.
//   База: проверка e->y >= play_height - 2.
//
// Автосейв: каждые 60 тиков (1 сек) -> saves_autosave().
// Очки: +1/сек выживания, +10 за выживание при столкновении, +50 за убийство щитом, +100 за убийство пулей.
// -----------------------------------------------------------------------------

// Константы игры
static constexpr int PLAYER_SPEED = 4;           // клеток за кадр
static constexpr int BULLET_SPEED = 8;           // клеток за кадр
static constexpr int ENEMY_BASE_SPEED_NUM = 1;   // базовая скорость врага (числитель)
static constexpr int ENEMY_BASE_SPEED_DEN = 4;   // знаменатель (1/4 клетки за кадр)
static constexpr int ENEMY_SPAWN_BASE_INTERVAL = 90;  // базовый интервал спавна (1.5 сек при 60 FPS)
static constexpr int ENEMY_SPAWN_MIN_INTERVAL = 0;   // минимум интервала спавна
static constexpr int ENEMY_SPAWN_MAX_INTERVAL = 120;  // максимум интервала спавна (не замедляем сильнее)
static constexpr int POWERUP_SPAWN_CHANCE = 15;       // % шанс выпадения усиления при убийстве врага

// Скорость усилений: фиксированная 90 клеток/сек = 1.5 клеток/кадр при 60 FPS
static constexpr int POWERUP_SPEED_NUM = 3;    // числитель
static constexpr int POWERUP_SPEED_DEN = 2;    // знаменатель (3/2 = 1.5 клетки/кадр)

static constexpr int TRIPLE_DURATION = 8 * 60;        // длительность triple баффов: 8 секунд
static constexpr int TRIPLE_EXTEND = 10 * 60;          // продление при повторном подборе: 10 секунд

// Генератор случайных чисел (LCG)
static uint32_t g_rng_state = 0;

// Следующее значение LCG: state = state * 1664525 + 1013904223
static uint32_t rng_next() {
    g_rng_state = g_rng_state * 1664525 + 1013904223;
    return g_rng_state;
}

// Случайное число в диапазоне [min, max] (включительно)
static int rng_range(int min, int max) {
    return static_cast<int>(min + (rng_next() % (max - min + 1)));
}

// -----------------------------------------------------------------------------
// Initialization
// -----------------------------------------------------------------------------

// Инициализация новой игры (MODE_NORMAL или MODE_DEFENSE).
// app  -- AppState (playWidth, playHeight, offsetX/Y, playerName)
// mode -- GameMode: MODE_NORMAL (классика) или MODE_DEFENSE (защита базы)
// Действия:
//   1. Обнуляет GameState (memset).
//   2. Копирует размеры игровой области и offset из AppState.
//   3. Игрок: центр по X, низ - 5; HP=3, score=0, cooldown=0, имя из app->playerName.
//   4. Враги: spawn_interval = базовый, timer=0, базовая скорость (1/4), time_ticks=0, count=0.
//   5. База (MODE_DEFENSE): base_hp = base_max_hp = 10.
//   6. Пули/усиления: счетчики = 0.
//   7. Флаги: paused=0, game_over=0, in_menu=0, show_save_preview=0.
//   8. Автосейв таймер = 60 (1 сек), сброс autosaveFilename.
//   9. Инициализация RNG: time(nullptr) ^ GetTickCount64().
//  10. Запуск игровой музыки (MUS_GAME_1 — случайный из 3 треков).
void game_init_new(AppState* app, GameMode mode) {
    GameState* gs = &app->game;
    memset(gs, 0, sizeof(GameState));

    gs->mode = mode;
    gs->play_width = app->playWidth;
    gs->play_height = app->playHeight;
    gs->offset_x = app->offsetX;
    gs->offset_y = app->offsetY;

    // Игрок в центре снизу
    gs->player.x = static_cast<int16_t>(gs->play_width / 2);
    gs->player.y = static_cast<int16_t>(gs->play_height - 5);
    gs->player.hp = 3;
    gs->player.max_hp = 3;
    gs->player.score = 0;
    gs->player.shoot_cooldown = 0;
    strncpy_s(gs->player_name, app->playerName, MAX_NAME_LEN);

    // Враги
    gs->enemy_spawn_interval = ENEMY_SPAWN_BASE_INTERVAL;
    gs->enemy_spawn_timer = 0;
    gs->enemy_speed_num = ENEMY_BASE_SPEED_NUM;
    gs->enemy_speed_den = ENEMY_BASE_SPEED_DEN;
    gs->game_time_ticks = 0;
    gs->enemy_count = 0;

    // База для MODE_DEFENSE
    if (mode == MODE_DEFENSE) {
        gs->base_hp = 10;
        gs->base_max_hp = 10;
    }

    // Пули
    gs->bullet_up_count = 0;
    gs->bullet_ur_count = 0;
    gs->bullet_ul_count = 0;

    // Усиления
    gs->powerup_count = 0;

    // Флаги
    gs->paused = 0;
    gs->game_over = 0;
    gs->in_menu = 0;
    gs->show_save_preview = 0;

    app->autosaveTimer = 60; // 1 секунда
    app->autosaveFilename[0] = '\0'; // Сбрасываем имя файла автосохранения при новой игре

    // Инициализируем RNG
    g_rng_state = static_cast<uint32_t>(time(nullptr)) ^ static_cast<uint32_t>(GetTickCount64());

    audio_play_music(app, MUS_GAME_1);
}

void game_init_from_save(AppState* app, const SaveSlot* /*save*/) {
    // Дополнительная инициализация после загрузки сейва.
    // app  -- AppState (состояние уже восстановлено в saves_load_slot)
    // save -- SaveSlot (не используется, состояние уже в app->game)
    // Действия:
    //   1. Сброс shoot_cooldown = 0 (чтобы сразу можно было стрелять).
    //   2. Автосейв таймер = 60 (1 сек).
    //   3. Запуск игровой музыки (MUS_GAME_1).
    app->game.player.shoot_cooldown = 0;
    app->autosaveTimer = 60;
    audio_play_music(app, MUS_GAME_1);
}

// -----------------------------------------------------------------------------
// Main Game Tick (60 FPS fixed timestep)
// -----------------------------------------------------------------------------

// Главный игровой тик — вызывается каждый кадр (dt ~ 1/60 сек).
// app   -- AppState
// input -- InputState (нажатые/удерживаемые клавиши, мышь)
// Логика (порядок важен):
//   1. Early return если paused/game_over/in_menu/show_save_preview.
//   2. Инкремент game_time_ticks, автосейв каждые 60 тиков.
//   3. Обновление таймеров баффов (triple_straight, triple_diagonal, shoot_cooldown).
//   4. Очки за выживание: +1 каждую секунду (каждые 60 тиков).
//   5. УПРАВЛЕНИЕ ИГРОКА: клавиатура (WASD/стрелки, input_is_held) + мышь (смещение к курсору, ограничено PLAYER_SPEED).
//      Границы: рамка (1..play_width-2) с учётом хитбокса игрока (+щит).
//   6. СТРЕЛЬБА: зажатый Space/ЛКМ + cooldown==0 -> game_player_shoot(), cooldown=FIRE_RATE(3).
//   7. ПАУЗА: ESC -> game_toggle_pause().
//   8. ОБНОВЛЕНИЕ ПУЛЬ: 3 массива (up, ur, ul). Движение по Y -BULLET_SPEED, диагональные +X ±BULLET_SPEED/2.
//      Деактивация при выходе за границы (y<1, x<1, x>=play_width-1).
//   9. СПАВН ВРАГОВ: enemy_spawn_timer++, при достижении interval -> game_spawn_enemy().
//  10. ДВИЖЕНИЕ ВРАГОВ: логарифмическая скорость speedMult = 1 + log(1+time/1000)*4.3.
//      Дробная скорость через аккумулятор (enemyAccumulator).
//      В цикле moveSteps: e->y++.
//      Коллизия Игрок-Враг: AABB с хитбоксом игрока (центр x, y-H/2-4, ±W/2+щит, ±H/2+4+щит).
//         - Если щит: поглощает, щит гасится, враг умирает, +50 очков, update_difficulty.
//         - Иначе: HP--, враг умирает, +10 очков. Если HP<=0 -> game_over, стоп музыка, leaderboard.
//           ВАЖНО: игрок НЕ респавнится, остаётся на месте (как при щите). return.
//      MODE_DEFENSE: если враг достиг низа (y>=play_height-2) -> game_damage_base(), враг умирает.
//         Если base_hp<=0 -> game_over.
//      MODE_NORMAL: враг полностью улетел за экран (y>play_height+SPRITE_ENEMY_H) -> деактивация.
//  11. УДАЛЕНИЕ МЁРТВЫХ ВРАГОВ: сжатие массива (writeIdx).
//  12. ПРОВЕРКА ПОПАДАНИЙ ПУЛЬ ПО ВРАГАМ: 3 цикла (up, ur, ul).
//      AABB: |bullet.x - enemy.x| <= W/2+2 && |bullet.y - enemy.y| <= H/2+2.
//      При попадании: пуля и враг деактивируются, +100 очков, update_difficulty, 15% шанс powerup.
//  13. ОБНОВЛЕНИЕ УСИЛЕНИЙ: падение с фикс. скоростью (powerupAccumulator).
//      Коллизия Игрок-Усиление: тот же хитбокс, что игрок-враг.
//      При подборе: game_collect_powerup(), деактивация.
//      Удаление вышедших за экран (y>=play_height-1).
//  14. СЖАТИЕ МАССИВА УСИЛЕНИЙ (writeIdx).
//  15. game_check_win_lose() (проверка базы для DEFENSE).
void game_tick(AppState* app, const InputState* input, float /*dt*/) {
    GameState* gs = &app->game;

    if (gs->paused || gs->game_over || gs->in_menu || gs->show_save_preview) {
        return;
    }

    gs->game_time_ticks++;
    app->autosaveTimer--;
    if (app->autosaveTimer <= 0) {
        saves_autosave(app);
        app->autosaveTimer = 60;
    }

    // Обновление таймеров баффов
    if (gs->player.triple_straight_timer > 0) {
        gs->player.triple_straight_timer--;
    }
    if (gs->player.triple_diagonal_timer > 0) {
        gs->player.triple_diagonal_timer--;
    }
    if (gs->player.shoot_cooldown > 0) {
        gs->player.shoot_cooldown--;
    }

    // Очки за выживание (1 очко в секунду)
    if (gs->game_time_ticks % 60 == 0) {
        gs->player.score += 1;
    }

    // ===== УПРАВЛЕНИЕ ИГРОКА =====
    int dx = 0, dy = 0;

    // Клавиатура - проверка удерживаемых клавиш (input_is_held)
    if (input_is_held(input, KEY_UP) || input_is_held(input, KEY_W)) dy -= PLAYER_SPEED;
    if (input_is_held(input, KEY_DOWN) || input_is_held(input, KEY_S)) dy += PLAYER_SPEED;
    if (input_is_held(input, KEY_LEFT) || input_is_held(input, KEY_A)) dx -= PLAYER_SPEED;
    if (input_is_held(input, KEY_RIGHT) || input_is_held(input, KEY_D)) dx += PLAYER_SPEED;

    // Мышь (если двинулась)
    if (input->mouse_moved) {
        int targetX = input->mouse_x;
        // player.y — это низ спрайта (spriteY = player.y - SPRITE_PLAYER_H + 1).
        // Визуальный центр спрайта по Y: player.y - SPRITE_PLAYER_H/2.
        // Чтобы центр корабля совпадал с курсором, целевой player.y = mouse_y + SPRITE_PLAYER_H/2.
        int targetY = input->mouse_y + SPRITE_PLAYER_H / 2;
        dx = (targetX - gs->player.x) / 2;
        dy = (targetY - gs->player.y) / 2;
        // Ограничиваем скорость мышью
        if (dx > PLAYER_SPEED) dx = PLAYER_SPEED;
        if (dx < -PLAYER_SPEED) dx = -PLAYER_SPEED;
        if (dy > PLAYER_SPEED) dy = PLAYER_SPEED;
        if (dy < -PLAYER_SPEED) dy = -PLAYER_SPEED;
    }

    // Применяем движение с проверкой границ
    int newX = gs->player.x + dx;
    int newY = gs->player.y + dy;

    int margin = SPRITE_PLAYER_W / 2 + (gs->player.shield_active ? gs->player.shield_hitbox_extra : 0);
    if (newX - margin < 1) newX = 1 + margin;
    if (newX + margin >= gs->play_width - 1) newX = gs->play_width - 2 - margin;
    if (newY - SPRITE_PLAYER_H < 1) newY = 1 + SPRITE_PLAYER_H;
    if (newY >= gs->play_height - 1) newY = gs->play_height - 2;

    gs->player.x = static_cast<int16_t>(newX);
    gs->player.y = static_cast<int16_t>(newY);

    // Стрельба - зажатый пробел/ЛКМ с кулдауном (как движение — на key_held)
    // FIRE_RATE = кадры между выстрелами (60 FPS / 20 = 3 выстрелов в сек = 20 выстрелов/сек)
    if ((input_is_held(input, KEY_SPACE) || input->mouse_left) && gs->player.shoot_cooldown == 0) {
        constexpr uint8_t FIRE_RATE = 3;
        game_player_shoot(app);
        gs->player.shoot_cooldown = FIRE_RATE;
    }

    // Пауза
    if (input_is_pressed(input, KEY_ESCAPE)) {
        game_toggle_pause(app);
        return;
    }

    // ===== ОБНОВЛЕНИЕ ПУЛЬ =====
    // Вертикальные
    for (int i = 0; i < gs->bullet_up_count; ++i) {
        Bullet* b = &gs->bullets_up[i];
        if (!b->active) continue;
        b->y -= BULLET_SPEED;
        if (b->y < 1) {
            b->active = 0;
        }
    }

    // Вверх-вправо
    for (int i = 0; i < gs->bullet_ur_count; ++i) {
        Bullet* b = &gs->bullets_ur[i];
        if (!b->active) continue;
        b->y -= BULLET_SPEED;
        b->x += BULLET_SPEED / 2;
        if (b->y < 1 || b->x >= gs->play_width - 1) {
            b->active = 0;
        }
    }

    // Вверх-влево
    for (int i = 0; i < gs->bullet_ul_count; ++i) {
        Bullet* b = &gs->bullets_ul[i];
        if (!b->active) continue;
        b->y -= BULLET_SPEED;
        b->x -= BULLET_SPEED / 2;
        if (b->y < 1 || b->x < 1) {
            b->active = 0;
        }
    }

    // ===== ОБНОВЛЕНИЕ ВРАГОВ =====
    gs->enemy_spawn_timer++;
    if (gs->enemy_spawn_timer >= gs->enemy_spawn_interval) {
        game_spawn_enemy(app);
        gs->enemy_spawn_timer = 0;
    }

    // Движение врагов вниз
    // Скорость растет вогнуто: speed = base * (1 + log(1 + time/1000))
    float speedMult = 1.0f + logf(1.0f + static_cast<float>(gs->game_time_ticks) / 1000.0f) * 4.3f;
    int enemySpeedNum = static_cast<int>(ENEMY_BASE_SPEED_NUM * speedMult * 100);
    int enemySpeedDen = ENEMY_BASE_SPEED_DEN * 100;

    // Аккумулятор для дробной скорости врагов
    static int enemyAccumulator = 0;
    enemyAccumulator += enemySpeedNum;
    int moveSteps = enemyAccumulator / enemySpeedDen;
    enemyAccumulator %= enemySpeedDen;

    // Аккумулятор для дробной скорости усилений (фиксированная скорость POWERUP_SPEED_NUM/POWERUP_SPEED_DEN)
    static int powerupAccumulator = 0;
    powerupAccumulator += POWERUP_SPEED_NUM * 100;  // *100 для точности как у врагов
    int powerupMoveSteps = powerupAccumulator / (POWERUP_SPEED_DEN * 100);
    powerupAccumulator %= (POWERUP_SPEED_DEN * 100);

    for (int step = 0; step < moveSteps; ++step) {
        for (int i = 0; i < gs->enemy_count; ++i) {
            Enemy* e = &gs->enemies[i];
            if (!e->active) continue;

            e->y += 1;

            // Проверка столкновения с игроком - хитбокс на весь спрайт (31x15), поднят на 4 вверх
            // Спрайт рисуется: верх в y - SPRITE_PLAYER_H + 1, низ в y
            // Центр спрайта по X: player.x, по Y: player.y - SPRITE_PLAYER_H/2
            // Поднимаем хитбокс на 4 символа выше центра для лучшего ощущения
            int px = gs->player.x;
            int py = gs->player.y - SPRITE_PLAYER_H / 2 - 4;  // Центр спрайта по вертикали + 4 вверх

            // Хитбокс = половина размеров спрайта (+щит), расширен вниз на 4 для раннего срабатывания
            int pHitbox = SPRITE_PLAYER_W / 2 + (gs->player.shield_active ? gs->player.shield_hitbox_extra : 0);
            int pHitboxV = SPRITE_PLAYER_H / 2 + 4 + (gs->player.shield_active ? gs->player.shield_hitbox_extra : 0);

            if (abs(e->x - px) <= pHitbox && abs(e->y - py) <= pHitboxV) {
                if (gs->player.shield_active) {
                    // Щит поглощает удар
                    gs->player.shield_active = 0;
                    gs->player.shield_hitbox_extra = 0;
                    e->active = 0;
                    gs->player.score += 50;
                    game_update_difficulty(app, static_cast<int16_t>(e->y));
                } else {
                    // Игрок получает урон: враг исчезает, HP -1, игрок остаётся на месте (как при щите)
                    gs->player.hp--;
                    e->active = 0;
                    gs->player.score += 10; // небольшой бонус за выживание

                    if (gs->player.hp <= 0) {
                        gs->game_over = 1;
                        audio_stop_music(app);
                        leaderboard_add_score(app, gs->mode, app->playerName, gs->player.score);
                    }
                    // НЕ делаем респавн - игрок остаётся на месте
                    return;
                }
            }

            // Проверка достижения низа (для MODE_DEFENSE)
            if (gs->mode == MODE_DEFENSE && e->y >= gs->play_height - 2) {
                game_damage_base(app);
                e->active = 0;
                if (gs->base_hp <= 0) {
                    gs->game_over = 1;
                }
            }

            // MODE_NORMAL: враг улетел за нижнюю границу экрана — удаляем
            // (SPRITE_ENEMY_H = 17, поэтому проверяем play_height + 17 — полностью за экраном)
            if (gs->mode == MODE_NORMAL && e->y > gs->play_height + SPRITE_ENEMY_H) {
                e->active = 0;
            }
        }
    }

    // Удаление мертвых врагов (сжатие массива)
    int writeIdx = 0;
    for (int i = 0; i < gs->enemy_count; ++i) {
        if (gs->enemies[i].active) {
            if (writeIdx != i) {
                gs->enemies[writeIdx] = gs->enemies[i];
            }
            writeIdx++;
        }
    }
    gs->enemy_count = static_cast<uint8_t>(writeIdx);

    // ===== ПРОВЕРКА ПОПАДАНИЙ ПУЛЬ ПО ВРАГАМ =====
    // Вертикальные пули
    for (int bi = 0; bi < gs->bullet_up_count; ++bi) {
        Bullet* b = &gs->bullets_up[bi];
        if (!b->active) continue;

        for (int ei = 0; ei < gs->enemy_count; ++ei) {
            Enemy* e = &gs->enemies[ei];
            if (!e->active) continue;

            // Хитбокс врага (увеличен для лучшего попадания)
            if (abs(b->x - e->x) <= SPRITE_ENEMY_W / 2 + 2 && abs(b->y - e->y) <= SPRITE_ENEMY_H / 2 + 2) {
                b->active = 0;
                e->active = 0;
                gs->player.score += 100;
                game_update_difficulty(app, static_cast<int16_t>(e->y));

                // Шанс выпадения усиления
                if (rng_range(1, 100) <= POWERUP_SPAWN_CHANCE) {
                    game_spawn_powerup(app, static_cast<int16_t>(e->x), static_cast<int16_t>(e->y));
                }
                break;
            }
        }
    }

    // Диагональные пули (общий цикл для UR и UL)
    for (int bi = 0; bi < gs->bullet_ur_count; ++bi) {
        Bullet* b = &gs->bullets_ur[bi];
        if (!b->active) continue;

        for (int ei = 0; ei < gs->enemy_count; ++ei) {
            Enemy* e = &gs->enemies[ei];
            if (!e->active) continue;

            if (abs(b->x - e->x) <= SPRITE_ENEMY_W / 2 + 2 && abs(b->y - e->y) <= SPRITE_ENEMY_H / 2 + 2) {
                b->active = 0;
                e->active = 0;
                gs->player.score += 100;
                game_update_difficulty(app, static_cast<int16_t>(e->y));
                if (rng_range(1, 100) <= POWERUP_SPAWN_CHANCE) {
                    game_spawn_powerup(app, static_cast<int16_t>(e->x), static_cast<int16_t>(e->y));
                }
                break;
            }
        }
    }

    for (int bi = 0; bi < gs->bullet_ul_count; ++bi) {
        Bullet* b = &gs->bullets_ul[bi];
        if (!b->active) continue;

        for (int ei = 0; ei < gs->enemy_count; ++ei) {
            Enemy* e = &gs->enemies[ei];
            if (!e->active) continue;

            if (abs(b->x - e->x) <= SPRITE_ENEMY_W / 2 + 2 && abs(b->y - e->y) <= SPRITE_ENEMY_H / 2 + 2) {
                b->active = 0;
                e->active = 0;
                gs->player.score += 100;
                game_update_difficulty(app, static_cast<int16_t>(e->y));
                if (rng_range(1, 100) <= POWERUP_SPAWN_CHANCE) {
                    game_spawn_powerup(app, static_cast<int16_t>(e->x), static_cast<int16_t>(e->y));
                }
                break;
            }
        }
    }

    // ===== ОБНОВЛЕНИЕ УСИЛЕНИЙ =====
    for (int i = 0; i < gs->powerup_count; ++i) {
        PowerUp* p = &gs->powerups[i];
        if (!p->active) continue;

        // Усиления падают с фиксированной скоростью POWERUP_SPEED_NUM/POWERUP_SPEED_DEN (90 клеток/сек = 1.5 клеток/кадр)
        for (int step = 0; step < powerupMoveSteps; ++step) {
            p->y += 1;
        }

        // Проверка подбора игроком - хитбокс на весь спрайт игрока (с учётом щита), поднят на 4 вверх
        // Игрок: центр X = player.x, центр Y = player.y - SPRITE_PLAYER_H/2 - 4
        // Хитбокс: ±SPRITE_PLAYER_W/2 по X, ±SPRITE_PLAYER_H/2 по Y (+щит)
        int px = gs->player.x;
        int py = gs->player.y - SPRITE_PLAYER_H / 2 - 4;
        int pHitbox = SPRITE_PLAYER_W / 2 + (gs->player.shield_active ? gs->player.shield_hitbox_extra : 0);
        int pHitboxV = SPRITE_PLAYER_H / 2 + (gs->player.shield_active ? gs->player.shield_hitbox_extra : 0);

        if (abs(p->x - px) <= pHitbox && abs(p->y - py) <= pHitboxV) {
            game_collect_powerup(app, i);
            p->active = 0;
        }

        // Удаление вышедших за экран
        if (p->y >= gs->play_height - 1) {
            p->active = 0;
        }
    }

    // Сжатие массива усилений
    writeIdx = 0;
    for (int i = 0; i < gs->powerup_count; ++i) {
        if (gs->powerups[i].active) {
            if (writeIdx != i) gs->powerups[writeIdx] = gs->powerups[i];
            writeIdx++;
        }
    }
    gs->powerup_count = static_cast<uint8_t>(writeIdx);

    // ===== ПРОВЕРКА УСЛОВИЙ ПОБЕДЫ/ПОРАЖЕНИЯ =====
    game_check_win_lose(app);
}

// -----------------------------------------------------------------------------
// Helpers: Bullet Pool & Shooting
// -----------------------------------------------------------------------------

// Вспомогательная функция: найти неактивный слот для пули или добавить новый (пул).
// bullets    -- массив пуль (bullets_up / bullets_ur / bullets_ul)
// count      -- [in/out] текущее количество пуль в массиве
// max_count  -- максимальный размер пула (48 для up, 32 для ur/ul)
// Возвращает указатель на Bullet для инициализации, или nullptr если пул переполнен.
// Логика:
//   1. Сначала ищет неактивную пулю (переиспользование).
//   2. Если все активны и count < max_count — добавляет новую (count++).
//   3. Если пул полон — возвращает nullptr (пуля не создаётся, просто теряется).
static Bullet* get_free_bullet(Bullet* bullets, uint8_t* count, uint8_t max_count) {
    // Сначала ищем неактивную пулю для переиспользования
    for (uint8_t i = 0; i < *count; ++i) {
        if (!bullets[i].active) {
            return &bullets[i];
        }
    }
    // Если все активны и есть место - добавляем новую
    if (*count < max_count) {
        return &bullets[(*count)++];
    }
    // Пула переполнен - возвращаем nullptr, пуля не создастся
    return nullptr;
}

// Создание пуль при выстреле игрока.
// app -- AppState
// Логика (порядок важен для визуала):
//   1. Вертикальная пуля (всегда): x=player.x, y=player.y - H/2 - 1 (верх спрайта).
//   2. TRIPLE_STRAIGHT: +2 вертикальные пули в x-3 и x+3 (веер).
//   3. TRIPLE_DIAGONAL: +2 диагональные (UR x+2, UL x-2).
//   4. ОБА БАФФА: +2 дополнительные диагональные чуть ниже (UR x+4, UL x-4, y на 1 ниже).
// Все пули берутся через get_free_bullet с соответствующими пулами и max_count.
void game_player_shoot(AppState* app) {
    GameState* gs = &app->game;
    Player* pl = &gs->player;

    // Вертикальная пуля (всегда)
    Bullet* b = get_free_bullet(gs->bullets_up, &gs->bullet_up_count, 48);
    if (b) {
        b->x = pl->x;
        b->y = static_cast<int16_t>(pl->y - SPRITE_PLAYER_H / 2 - 1);
        b->active = 1;
    }

    // Тройные прямые
    if (pl->triple_straight_timer > 0) {
        b = get_free_bullet(gs->bullets_up, &gs->bullet_up_count, 48);
        if (b) {
            b->x = static_cast<int16_t>(pl->x - 3);
            b->y = static_cast<int16_t>(pl->y - SPRITE_PLAYER_H / 2 - 1);
            b->active = 1;
        }
        b = get_free_bullet(gs->bullets_up, &gs->bullet_up_count, 48);
        if (b) {
            b->x = static_cast<int16_t>(pl->x + 3);
            b->y = static_cast<int16_t>(pl->y - SPRITE_PLAYER_H / 2 - 1);
            b->active = 1;
        }
    }

    // Тройные диагональные
    if (pl->triple_diagonal_timer > 0) {
        // Вверх-вправо
        b = get_free_bullet(gs->bullets_ur, &gs->bullet_ur_count, 32);
        if (b) {
            b->x = static_cast<int16_t>(pl->x + 2);
            b->y = static_cast<int16_t>(pl->y - SPRITE_PLAYER_H / 2 - 1);
            b->active = 1;
        }
        // Вверх-влево
        b = get_free_bullet(gs->bullets_ul, &gs->bullet_ul_count, 32);
        if (b) {
            b->x = static_cast<int16_t>(pl->x - 2);
            b->y = static_cast<int16_t>(pl->y - SPRITE_PLAYER_H / 2 - 1);
            b->active = 1;
        }

        // Если есть оба баффа - две дополнительные диагональные чуть ниже
        if (pl->triple_straight_timer > 0) {
            b = get_free_bullet(gs->bullets_ur, &gs->bullet_ur_count, 32);
            if (b) {
                b->x = static_cast<int16_t>(pl->x + 4);
                b->y = static_cast<int16_t>(pl->y - SPRITE_PLAYER_H / 2);
                b->active = 1;
            }
            b = get_free_bullet(gs->bullets_ul, &gs->bullet_ul_count, 32);
            if (b) {
                b->x = static_cast<int16_t>(pl->x - 4);
                b->y = static_cast<int16_t>(pl->y - SPRITE_PLAYER_H / 2);
                b->active = 1;
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Spawning
// -----------------------------------------------------------------------------

// Спавн нового врага в случайной X позиции у верха экрана.
// app -- AppState
// Логика:
//   - Проверка лимита MAX_ENEMIES.
//   - x = случайно в [W/2+2, play_width-W/2-2] (чтобы спрайт не вылезал за рамку).
//   - y = -1 (чуть выше верхней рамки, "вылезает" на экран).
//   - active = 1, frame = 0 (для анимации, если будет).
void game_spawn_enemy(AppState* app) {
    GameState* gs = &app->game;

    if (gs->enemy_count >= MAX_ENEMIES) return;

    Enemy* e = &gs->enemies[gs->enemy_count++];
    e->x = static_cast<int16_t>(rng_range(SPRITE_ENEMY_W / 2 + 2, gs->play_width - SPRITE_ENEMY_W / 2 - 2));
    e->y = -1; // спавн чуть выше верхней линии рамки (вылезает из неё)
    e->active = 1;
    e->frame = 0;
}

// Спавн усиления в позиции убитого врага.
// app -- AppState
// x, y -- координаты спавна (позиция врага на момент смерти)
// Логика:
//   - Проверка лимита MAX_POWERUPS.
//   - x, y = переданные координаты.
//   - type = случайно 1..3 (1=SHIELD, 2=TRIPLE_STRAIGHT, 3=TRIPLE_DIAGONAL).
//   - active = 1.
void game_spawn_powerup(AppState* app, int16_t x, int16_t y) {
    GameState* gs = &app->game;

    if (gs->powerup_count >= MAX_POWERUPS) return;

    PowerUp* p = &gs->powerups[gs->powerup_count++];
    p->x = x;
    p->y = y;
    p->type = static_cast<PowerUpType>(rng_range(1, 3)); // 1=shield, 2=triple straight, 3=triple diagonal
    p->active = 1;
}

// Применение эффекта подобраного усиления.
// app           -- AppState
// powerup_index -- индекс в массиве gs->powerups[]
// Логика по типу:
//   POWERUP_SHIELD:
//     Если щита нет -> shield_active=1, shield_hitbox_extra=2 (увеличивает хитбокс).
//     Не стакается (если уже есть — ничего не делает).
//   POWERUP_TRIPLE_STRAIGHT:
//     Если таймер > 0 -> продлевает на TRIPLE_EXTEND (10 сек).
//     Иначе -> устанавливает TRIPLE_DURATION (8 сек).
//   POWERUP_TRIPLE_DIAGONAL:
//     Аналогично TRIPLE_STRAIGHT.
void game_collect_powerup(AppState* app, int powerup_index) {
    GameState* gs = &app->game;
    PowerUp* p = &gs->powerups[powerup_index];
    Player* pl = &gs->player;

    switch (p->type) {
        case POWERUP_SHIELD:
            if (!pl->shield_active) {
                pl->shield_active = 1;
                pl->shield_hitbox_extra = 2; // увеличивает хитбокс
            }
            // Не стакается
            break;

        case POWERUP_TRIPLE_STRAIGHT:
            if (pl->triple_straight_timer > 0) {
                // Уже есть - продлеваем с бонусом
                pl->triple_straight_timer += TRIPLE_EXTEND;
            } else {
                pl->triple_straight_timer = TRIPLE_DURATION;
            }
            break;

        case POWERUP_TRIPLE_DIAGONAL:
            if (pl->triple_diagonal_timer > 0) {
                pl->triple_diagonal_timer += TRIPLE_EXTEND;
            } else {
                pl->triple_diagonal_timer = TRIPLE_DURATION;
            }
            break;
        default:
            break;
    }
}

// -----------------------------------------------------------------------------
// Difficulty & Game State
// -----------------------------------------------------------------------------

// Динамическая подстройка сложности (интервала спавна врагов) под уровень игры.
// app              -- AppState
// killed_enemy_y   -- Y позиция убитого врага (чем выше, тем лучше)
// Логика:
//   Цель: игрок должен убивать врагов на 2/3 высоты экрана (targetY = play_height * 2/3).
//   diff = killed_enemy_y - targetY.
//   diff < 0 (выше цели) -> игрок успевает, ускоряем спавн (interval -= 2).
//   diff > 0 (ниже цели) -> игрок не успевает, замедляем спавн (interval += 3).
//   Порог срабатывания: |diff| > 5.
//   Ограничения: ENEMY_SPAWN_MIN_INTERVAL (0) .. ENEMY_SPAWN_MAX_INTERVAL (120).
void game_update_difficulty(AppState* app, int16_t killed_enemy_y) {
    GameState* gs = &app->game;

    // Цель: враги умирают на 2/3 высоты экрана
    // Верхние 2/3 (0..2/3) — ускоряет спавн
    // Нижние 1/3 (2/3..1) — замедляет спавн
    int targetY = (gs->play_height * 2) / 3;
    int diff = killed_enemy_y - targetY;

    // Если враг умер выше 2/3 (diff < 0) - игрок успевает, ускоряем спавн
    // Если враг умер ниже 2/3 (diff > 0) - игрок не успевает, замедляем спавн
    if (diff < -5) {
        // Умер далеко выше 2/3 - слишком легко
        if (gs->enemy_spawn_interval > ENEMY_SPAWN_MIN_INTERVAL) {
            gs->enemy_spawn_interval -= 2;
        }
    } else if (diff > 5) {
        // Умер ниже 2/3 - слишком сложно
        if (gs->enemy_spawn_interval < ENEMY_SPAWN_MAX_INTERVAL) {
            gs->enemy_spawn_interval += 1;
        }
    }

    // Ограничиваем
    if (gs->enemy_spawn_interval < ENEMY_SPAWN_MIN_INTERVAL) {
        gs->enemy_spawn_interval = ENEMY_SPAWN_MIN_INTERVAL;
    }
    if (gs->enemy_spawn_interval > ENEMY_SPAWN_MAX_INTERVAL) {
        gs->enemy_spawn_interval = ENEMY_SPAWN_MAX_INTERVAL;
    }
}

// Нанесение урона базе (только MODE_DEFENSE).
// app -- AppState
// Уменьшает base_hp на 1 (если > 0).
void game_damage_base(AppState* app) {
    GameState* gs = &app->game;

    if (gs->base_hp > 0) {
        gs->base_hp--;
    }
}

// Обработка смерти игрока (вызывается при столкновении без щита).
// app -- AppState
// Логика:
//   HP--.
//   Если HP <= 0:
//     game_over = 1, стоп музыка, запись в лидерборд.
//   Иначе (есть жизни):
//     Респавн в центре снизу (play_width/2, play_height-5).
//     Сброс щита, hitbox_extra, shoot_cooldown.
// ВАЖНО: при HP<=0 НЕ делается респавн — игрок остаётся мёртвым, game_over сработает в меню.
void game_player_death(AppState* app) {
    GameState* gs = &app->game;

    gs->player.hp--;

    if (gs->player.hp <= 0) {
        gs->game_over = 1;
        audio_stop_music(app);
        // Записываем рекорд
        leaderboard_add_score(app, gs->mode, app->playerName, gs->player.score);
    } else {
        // Респавн игрока в центре
        gs->player.x = static_cast<int16_t>(gs->play_width / 2);
        gs->player.y = static_cast<int16_t>(gs->play_height - 5);
        gs->player.shield_active = 0;
        gs->player.shield_hitbox_extra = 0;
        gs->player.shoot_cooldown = 0;
    }
}

// Проверка условий победы/поражения (вызывается в конце game_tick).
// app -- AppState
// Сейчас только MODE_DEFENSE: если base_hp <= 0 -> game_over, стоп музыка, лидерборд.
// MODE_NORMAL: нет условия победы (бесконечная игра до смерти).
void game_check_win_lose(AppState* app) {
    GameState* gs = &app->game;

    if (gs->mode == MODE_DEFENSE && gs->base_hp <= 0) {
        gs->game_over = 1;
        audio_stop_music(app);
        leaderboard_add_score(app, gs->mode, app->playerName, gs->player.score);
    }
}

// -----------------------------------------------------------------------------
// Pause / Menu Transitions
// -----------------------------------------------------------------------------

// Переключение паузы (ESC во время игры).
// app -- AppState
// Если paused (resume):
//   renderer_set_font_mode(app, false) -> мелкий шрифт (игра).
//   paused=0, in_menu=0.
//   Музыка продолжает играть.
// Если не paused (pause):
//   renderer_set_font_mode(app, false) -> мелкий шрифт (пауза использует игровой шрифт).
//   paused=1, in_menu=1, menuState=MENU_PAUSE, selection=0, itemCount=PAUSE_COUNT.
//   Музыка продолжает играть.
//   Автосохранение (saves_autosave).
void game_toggle_pause(AppState* app) {
    GameState* gs = &app->game;

    if (gs->paused) {
        // Resume -> мелкий шрифт (игра)
        renderer_set_font_mode(app, false);
        gs->paused = 0;
        gs->in_menu = 0;
        // Музыка продолжает играть, не перезапускаем
    } else {
        // Pause -> мелкий шрифт (пауза использует игровой шрифт)
        renderer_set_font_mode(app, false);
        gs->paused = 1;
        gs->in_menu = 1;
        app->menuState = MENU_PAUSE;
        app->menuSelection = 0;
        app->menuItemCount = PAUSE_COUNT;
        // Музыка продолжает играть, не останавливаем
        // Автосохранение при паузе
        saves_autosave(app);
    }
}

// Выход из игры в главное меню (из паузы или Game Over).
// app -- AppState
// Логика:
//   1. Автосохранение ТОЛЬКО если были в игре (in_menu==0), не если в меню.
//   2. Стоп игровая музыка, запуск меню музыки (MUS_MENU_1).
//   3. Сброс флагов: paused=0, game_over=0, in_menu=1, show_save_preview=0.
//   4. menuState=MENU_MAIN, selection=0, itemCount=MAIN_COUNT.
//   5. renderer_set_font_mode(app, true) -> крупный шрифт для меню.
void game_exit_to_menu(AppState* app) {
    GameState* gs = &app->game;

    // Автосохранение только если мы были в игре (не в меню)
    if (gs->in_menu == 0) {
        saves_autosave(app);
    }

    audio_stop_music(app);
    audio_play_music(app, MUS_MENU_1);

    gs->paused = 0;
    gs->game_over = 0;
    gs->in_menu = 1;
    gs->show_save_preview = 0;
    app->menuState = MENU_MAIN;
    app->menuSelection = 0;
    app->menuItemCount = MAIN_COUNT;

    // Главное меню -> крупный шрифт
    renderer_set_font_mode(app, true);
}

// Запуск новой игры (из главного меню: PLAY_NORMAL или PLAY_DEFENSE).
// app  -- AppState
// mode -- MODE_NORMAL или MODE_DEFENSE
// Порядок ВАЖЕН:
//   1. СНАЧАЛА renderer_set_font_mode(app, false) -> мелкий шрифт.
//      Это обновляет playWidth/playHeight/offsetX/Y в AppState.
//   2. ПОТОМ game_init_new(app, mode) -> игрок встанет в правильный центр по НОВЫМ размерам.
void game_start(AppState* app, GameMode mode) {
    // Сначала меняем шрифт на игровой (мелкий) — это обновит playWidth/playHeight
    renderer_set_font_mode(app, false);
    // Потом инициализируем игру — игрок встанет в правильный центр по НОВЫМ размерам
    game_init_new(app, mode);
}