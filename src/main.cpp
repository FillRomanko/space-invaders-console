#include "render/console.h"
#include "core/types.h"
#include "render/renderer.h"
#include "input/input.h"
#include "audio/audio.h"
#include "game/game.h"
#include "game/menu.h"
#include "data/save_system.h"
#include "data/leaderboard.h"
#include <windows.h>
#include <cstdio>
#include <cstring>

// ============================================================
// MAIN — точка входа и главный игровой цикл
// ============================================================
// Инициализирует все подсистемы, запускает меню, затем игровой цикл
// с фиксированным timestep (60 FPS). Использует двойную буферизацию
// в памяти (g_backBuffer в renderer.cpp) и один консольный буфер.
// -----------------------------------------------------------------------------

int main() {
    // Обнуляем всё состояние приложения
    AppState app{};
    std::memset(&app, 0, sizeof(AppState));

    // Имя игрока по умолчанию (может измениться через MENU_CHANGE_NAME)
    strcpy_s(app.playerName, "player1");

    // -------------------------------------------------------------------------
    // 1. ИНИЦИАЛИЗАЦИЯ КОНСОЛИ
    // -------------------------------------------------------------------------
    // Создаёт полноэкранный консольный буфер, подбирает шрифт (Terminal 4x8
    // или Consolas 5x8 для игры, Consolas 10x20 для меню), убирает декорации
    // окна, максимизирует на весь экран.
    // PLAY_WIDTH/HEIGHT — желаемый размер игровой области ВНУТРИ рамки (1 клетка
    // рамки с каждой стороны). Итоговый буфер = PLAY + 2.
    constexpr int PLAY_WIDTH = 300;
    constexpr int PLAY_HEIGHT = 150;

    if (!console::InitializeConsole(PLAY_WIDTH + 2, PLAY_HEIGHT + 2)) {
        return 1; // Критическая ошибка — консоль не создалась
    }

    // Получаем хэндл активного консольного буфера после инициализации
    app.hConsole = GetStdHandle(STD_OUTPUT_HANDLE);

    // Забираем актуальные размеры окна/буфера
    GetConsoleScreenBufferInfo(app.hConsole, &app.bufferInfo);
    app.consoleWidth = app.bufferInfo.srWindow.Right - app.bufferInfo.srWindow.Left + 1;
    app.consoleHeight = app.bufferInfo.srWindow.Bottom - app.bufferInfo.srWindow.Top + 1;

    // Вычисляем игровую область: окно минус рамка (2 символа по горизонтали и вертикали)
    CONSOLE_SCREEN_BUFFER_INFO info;
    GetConsoleScreenBufferInfo(app.hConsole, &info);

    int winCols = info.srWindow.Right - info.srWindow.Left + 1;
    int winRows = info.srWindow.Bottom - info.srWindow.Top + 1;

    // Use actual console size for play area (minus 2 for border)
    int actualPlayWidth = winCols - 2;
    int actualPlayHeight = winRows - 2;
    if (actualPlayWidth < 10) actualPlayWidth = 10;
    if (actualPlayHeight < 10) actualPlayHeight = 10;

    app.offsetX = 1;  // Рамка слева
    app.offsetY = 1;  // Рамка сверху

    app.playWidth = actualPlayWidth;
    app.playHeight = actualPlayHeight;

    // -------------------------------------------------------------------------
    // 2. ИНИЦИАЛИЗАЦИЯ ПОДСИСТЕМ
    // -------------------------------------------------------------------------
    // Порядок важен: renderer создаёт бэк-буфер в памяти под текущий размер консоли.
    if (!renderer_init(&app)) {
        return 1;
    }

    if (!input_init(&app)) {
        return 1;
    }

    // Аудио/сохранения/лидерборд — не критичны, ошибки игнорируем
    if (!audio_init(&app)) {
        // Аудио не критично, продолжаем
    }

    if (!saves_init(&app)) {
        // Сохранения не критичны
    }

    if (!leaderboard_init(&app)) {
        // Лидерборд не критичен
    }

    // -------------------------------------------------------------------------
    // 3. НАЧАЛЬНОЕ СОСТОЯНИЕ — ГЛАВНОЕ МЕНЮ
    // -------------------------------------------------------------------------
    app.menuState = MENU_MAIN;
    app.menuSelection = 0;
    app.menuItemCount = MAIN_COUNT;
    app.game.in_menu = 1;
    app.game.mode = MODE_NORMAL;
    app.shouldExit = 0;

    // Initialize font mode tracking: InitializeConsole sets up small (game) font (FONT_MODE_GAME = 1).
    app.currentFontMode = 1; // console::FONT_MODE_GAME

    // Главное меню -> крупный шрифт (явный вызов меняет шрифт и пересоздаёт бэк-буфер)
    renderer_set_font_mode(&app, true);

    // Запускаем музыку меню (случайный трек из menu1..menu3)
    audio_play_music(&app, MUS_MENU_1);

    // -------------------------------------------------------------------------
    // 4. ОСНОВНОЙ ИГРОВОЙ ЦИКЛ (Fixed Timestep 60 FPS)
    // -------------------------------------------------------------------------
    // Используем QueryPerformanceCounter для точного тайминга.
    // Кадр:
    //   1. Засекаем время -> dt
    //   2. Если dt < targetFrameTime -> Sleep до цели (ограничение FPS)
    //   3. input_poll() — читает все события ввода за кадр
    //   4. Проверка app.shouldExit
    //   5. Если in_menu -> menu_handle_input + menu_update
    //      Иначе -> game_tick
    //   6. Проверка show_save_preview / game_over -> переход в меню
    //   7. renderer_clear + отрисовка сцены (меню или игра)
    //   8. renderer_present -> WriteConsoleOutputA в консольный буфер
    //   9. frameCount++
    //
    // Fixed timestep гарантирует детерминизм физики (пули, враги, усиления
    // движутся одинаково на любом железе). dt передаётся в game_tick для
    // возможного будущего использования (интерполяция и т.д.).

    InputState input{};
    LARGE_INTEGER freq, lastTime, currentTime;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&lastTime);

    constexpr double targetFrameTime = 1.0 / 60.0; // 60 FPS

    while (true) {
        QueryPerformanceCounter(&currentTime);
        double dt = static_cast<double>(currentTime.QuadPart - lastTime.QuadPart) / static_cast<double>(freq.QuadPart);

        // Ограничение FPS: если кадр прошёл быстрее 1/60 сек — спим остаток
        if (dt < targetFrameTime) {
            Sleep(static_cast<DWORD>((targetFrameTime - dt) * 1000.0));
            QueryPerformanceCounter(&currentTime);
            dt = static_cast<double>(currentTime.QuadPart - lastTime.QuadPart) / static_cast<double>(freq.QuadPart);
        }
        lastTime = currentTime;

        // Опрос ввода (неблокирующий, читает все события за кадр)
        input_poll(&app, &input);

        // Проверка на выход (устанавливается в меню EXIT или по Alt+F4)
        if (app.shouldExit) {
            break;
        }

        if (app.game.in_menu) {
            // ----- ОБРАБОТКА МЕНЮ -----
            menu_handle_input(&app, &input);
            menu_update(&app);
        } else {
            // ----- ИГРОВОЙ ТИК -----
            game_tick(&app, &input, static_cast<float>(dt));

            // Проверка показа превью сохранения (после загрузки — ждём нажатия клавиши)
            if (app.game.show_save_preview) {
                if (input_is_pressed(&input, KEY_ENTER) || input_is_pressed(&input, KEY_SPACE) || input_is_pressed(&input, KEY_ESCAPE) || input.mouse_left) {
                    app.game.show_save_preview = 0;
                }
            }

            // Проверка Game Over
            if (app.game.game_over) {
                app.menuState = MENU_GAME_OVER;
                app.menuSelection = 0;
                app.menuItemCount = GO_COUNT;
                app.game.in_menu = 1;
                audio_stop_music(&app);
                // Удаляем автосохранение при проигрыше (чтобы не загрузить мёртвую игру)
                saves_delete_autosave(&app);
                // Game Over экран -> крупный шрифт
                renderer_set_font_mode(&app, true);
            }
        }

        // ---------------------------------------------------------------------
        // РЕНДЕРИНГ
        // ---------------------------------------------------------------------
        // Чистим бэк-буфер, рисуем рамку, затем сцену в зависимости от состояния
        renderer_clear(&app, COL_GAME_BG);
        renderer_draw_frame(&app);

        if (app.game.in_menu) {
            // ----- ОТРИСОВКА МЕНЮ -----
            switch (app.menuState) {
                case MENU_MAIN:
                    renderer_draw_menu(&app);
                    break;
                case MENU_PAUSE:
                    // Пауза: рисуем игру под полупрозрачным меню (без clear)
                    renderer_draw_player(&app);
                    renderer_draw_enemies(&app);
                    renderer_draw_bullets(&app);
                    renderer_draw_powerups(&app);
                    renderer_draw_ui(&app);
                    renderer_draw_pause(&app);
                    break;
                case MENU_GAME_OVER:
                    renderer_draw_game_over(&app);
                    break;
                case MENU_HIGHSCORES:
                    renderer_draw_leaderboard(&app);
                    break;
                case MENU_SAVES:
                    renderer_draw_saves(&app);
                    break;
                case MENU_CHANGE_NAME:
                    renderer_draw_change_name(&app);
                    break;
                default:
                    break;
            }
        } else {
            // ----- ОТРИСОВКА ИГРЫ -----
            renderer_draw_player(&app);
            renderer_draw_enemies(&app);
            renderer_draw_bullets(&app);
            renderer_draw_powerups(&app);
            renderer_draw_ui(&app);

            if (app.game.show_save_preview) {
                renderer_draw_save_preview(&app);
            }
        }

        // Презентация кадра: копируем бэк-буфер в консольный буфер (один вызов)
        renderer_present(&app);

        app.frameCount++;
    }

    // -------------------------------------------------------------------------
    // 5. ОЧИСТКА ПРИ ВЫХОДЕ
    // -------------------------------------------------------------------------
    audio_cleanup(&app);

    // Восстанавливаем консоль (активный буфер)
    SetConsoleActiveScreenBuffer(app.hConsole);

    return 0;
}