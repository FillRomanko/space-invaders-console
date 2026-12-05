#include "game/menu.h"
#include "game/game.h"
#include "core/types.h"
#include "data/save_system.h"
#include "input/input.h"
#include "render/renderer.h"
#include <cstring>
#include <cstdio>

// ============================================================
// Подсистема меню (Menu Subsystem)
// ============================================================
// Отвечает за логику ввода и состояний всех меню. Отрисовка вынесена в renderer.cpp.
// Состояния меню (MenuState):
//   MENU_MAIN         -- главное меню (6 пунктов)
//   MENU_PAUSE        -- пауза в игре (3 пункта, рисуется поверх игры БЕЗ clear)
//   MENU_GAME_OVER    -- экран проигрыша (3 пункта)
//   MENU_HIGHSCORES   -- таблица рекордов (две колонки, только ESC для выхода)
//   MENU_SAVES        -- список сохранений (динамическое кол-во пунктов, ENTER=load, DEL=delete)
//   MENU_CHANGE_NAME  -- ввод имени (текстовое поле, ENTER=сохранить, ESC=отмена)
//   MENU_PLAY_NORMAL  -- переход в игру (не обрабатывается здесь)
//   MENU_PLAY_DEFENSE -- переход в защиту (не обрабатывается здесь)
//   MENU_EXIT         -- выход (не обрабатывается здесь)
//
// Архитектура:
//   menu_handle_input() -- диспетчер, вызывает соответствующий handler по app->menuState
//   menu_handle_*()     -- обработка ввода для конкретного меню (навигация + действия)
//   menu_draw_*()       -- заглушки, реальная отрисовка в renderer_draw_*()
//   menu_update()       -- обновление анимаций (пока не используется)
//   menu_return_to_main() -- вспомогательная: возврат в главное меню БЕЗ перезапуска музыки
//
// Глобальные буферы ввода имени:
//   g_nameInput[MAX_NAME_LEN] -- текущий вводимый текст
//   g_nameInputLen            -- длина вводимого текста
// -----------------------------------------------------------------------------

// Глобальный буфер для ввода имени игрока (используется в MENU_CHANGE_NAME).
char g_nameInput[MAX_NAME_LEN];
int g_nameInputLen = 0;

// -----------------------------------------------------------------------------
// Draw Stubs (реальная отрисовка в renderer.cpp)
// -----------------------------------------------------------------------------

// Заглушка: главное меню рисуется в renderer_draw_menu().
void menu_draw_main(AppState* /*app*/) {
    // Рисуется в renderer_draw_menu
}

// Заглушка: меню паузы рисуется в renderer_draw_pause().
void menu_draw_pause(AppState* /*app*/) {
    // Рисуется в renderer_draw_pause
}

// Заглушка: Game Over рисуется в renderer_draw_game_over().
void menu_draw_game_over(AppState* /*app*/) {
    // Рисуется в renderer_draw_game_over
}

// Заглушка: таблица рекордов рисуется в renderer_draw_leaderboard().
void menu_draw_highscores(AppState* /*app*/) {
    // Рисуется в renderer_draw_leaderboard
}

// Заглушка: список сохранений рисуется в renderer_draw_saves().
void menu_draw_saves(AppState* /*app*/) {
    // Рисуется в renderer_draw_saves
}

// Заглушка: смена имени рисуется в renderer_draw_change_name().
void menu_draw_change_name(AppState* /*app*/) {
    // Рисуется в renderer_draw_change_name
}

// -----------------------------------------------------------------------------
// Input Handlers
// -----------------------------------------------------------------------------

// Обработка ввода в главном меню.
// app   -- AppState (menuSelection, menuState, menuItemCount, shouldExit)
// input -- InputState (нажатые клавиши текущего кадра)
// Логика:
//   - Навигация: W/Up, S/Down (циклично в пределах menuItemCount).
//   - Enter/Space: выбор пункта:
//       MAIN_PLAY_NORMAL  -> game_start(MODE_NORMAL)
//       MAIN_PLAY_DEFENSE -> game_start(MODE_DEFENSE)
//       MAIN_HIGHSCORES   -> MENU_HIGHSCORES, крупный шрифт
//       MAIN_SAVES        -> MENU_SAVES, крупный шрифт
//       MAIN_CHANGE_NAME  -> MENU_CHANGE_NAME, очистка g_nameInput, крупный шрифт
//       MAIN_EXIT         -> shouldExit = 1
void menu_handle_main(AppState* app, const InputState* input) {
    // Навигация - нажатие в текущем кадре
    if (input_is_pressed(input, KEY_UP) || input_is_pressed(input, KEY_W)) {
        if (app->menuSelection > 0) {
            app->menuSelection--;
        }
    }
    if (input_is_pressed(input, KEY_DOWN) || input_is_pressed(input, KEY_S)) {
        if (app->menuSelection < app->menuItemCount - 1) {
            app->menuSelection++;
        }
    }

    // Выбор
    if (input_is_pressed(input, KEY_ENTER) || input_is_pressed(input, KEY_SPACE)) {

        switch (app->menuSelection) {
            case MAIN_PLAY_NORMAL:
                game_start(app, MODE_NORMAL);
                break;
            case MAIN_PLAY_DEFENSE:
                game_start(app, MODE_DEFENSE);
                break;
            case MAIN_HIGHSCORES:
                app->menuState = MENU_HIGHSCORES;
                app->menuSelection = 0;
                app->menuItemCount = 1; // только выход
                renderer_set_font_mode(app, true); // крупный шрифт
                break;
            case MAIN_SAVES:
                app->menuState = MENU_SAVES;
                app->menuSelection = 0;
                // menuItemCount обновится в saves_get_list
                renderer_set_font_mode(app, true); // крупный шрифт
                break;
            case MAIN_CHANGE_NAME:
                app->menuState = MENU_CHANGE_NAME;
                app->menuSelection = 0;
                g_nameInputLen = 0;
                memset(g_nameInput, 0, MAX_NAME_LEN);
                renderer_set_font_mode(app, true); // крупный шрифт
                break;
            case MAIN_EXIT:
                app->shouldExit = 1;
                break;
        }
    }
}

// Обработка ввода в меню паузы.
// app   -- AppState
// input -- InputState
// Логика:
//   - Навигация: W/Up, S/Down (3 пункта: RESUME, MAIN MENU, EXIT GAME).
//   - Enter/Space: выбор:
//       PAUSE_RESUME     -> game_toggle_pause() (возврат в игру, мелкий шрифт)
//       PAUSE_MAIN_MENU  -> game_exit_to_menu() (выход в меню, крупный шрифт, стоп музыка)
//       PAUSE_EXIT_GAME  -> shouldExit = 1
//   - ESC: также закрывает паузу (game_toggle_pause).
void menu_handle_pause(AppState* app, const InputState* input) {
    if (input_is_pressed(input, KEY_UP) || input_is_pressed(input, KEY_W)) {
        if (app->menuSelection > 0) {
            app->menuSelection--;
        }
    }
    if (input_is_pressed(input, KEY_DOWN) || input_is_pressed(input, KEY_S)) {
        if (app->menuSelection < app->menuItemCount - 1) {
            app->menuSelection++;
        }
    }

    if (input_is_pressed(input, KEY_ENTER) || input_is_pressed(input, KEY_SPACE)) {

        switch (app->menuSelection) {
            case PAUSE_RESUME:
                game_toggle_pause(app);
                break;
            case PAUSE_MAIN_MENU:
                game_exit_to_menu(app);
                break;
            case PAUSE_EXIT_GAME:
                app->shouldExit = 1;
                break;
        }
    }

    // ESC также закрывает паузу
    if (input_is_pressed(input, KEY_ESCAPE)) {
        game_toggle_pause(app);
    }
}

// Обработка ввода в экране Game Over.
// app   -- AppState
// input -- InputState
// Логика:
//   - Навигация: W/Up, S/Down (3 пункта: RESTART, MAIN MENU, EXIT).
//   - Enter/Space: выбор:
//       GO_RESTART    -> game_start(app->game.mode) (тот же режим)
//       GO_MAIN_MENU  -> game_exit_to_menu() (крупный шрифт, стоп музыка)
//       GO_EXIT       -> shouldExit = 1
void menu_handle_game_over(AppState* app, const InputState* input) {
    if (input_is_pressed(input, KEY_UP) || input_is_pressed(input, KEY_W)) {
        if (app->menuSelection > 0) {
            app->menuSelection--;
        }
    }
    if (input_is_pressed(input, KEY_DOWN) || input_is_pressed(input, KEY_S)) {
        if (app->menuSelection < app->menuItemCount - 1) {
            app->menuSelection++;
        }
    }

    if (input_is_pressed(input, KEY_ENTER) || input_is_pressed(input, KEY_SPACE)) {

        switch (app->menuSelection) {
            case GO_RESTART:
                game_start(app, app->game.mode);
                break;
            case GO_MAIN_MENU:
                game_exit_to_menu(app);
                break;
            case GO_EXIT:
                app->shouldExit = 1;
                break;
        }
    }
}

// -----------------------------------------------------------------------------
// Helpers
// -----------------------------------------------------------------------------

// Возврат в главное меню БЕЗ перезапуска музыки (для подменю: рекорды, сохранения, смена имени).
// app -- AppState
// Сбрасывает menuState = MENU_MAIN, menuSelection = 0, menuItemCount = MAIN_COUNT.
// Включает крупный шрифт (renderer_set_font_mode(app, true)).
// Не трогает аудио — используется при возврате из подменю, где музыка меню уже играет.
static void menu_return_to_main(AppState* app) {
    app->menuState = MENU_MAIN;
    app->menuSelection = 0;
    app->menuItemCount = MAIN_COUNT;
    renderer_set_font_mode(app, true); // крупный шрифт
}

// Обработка ввода в таблице рекордов.
// app   -- AppState
// input -- InputState
// Логика:
//   - ESC / Enter / Space: возврат в главное меню через menu_return_to_main().
//   - Навигации нет (только один "пункт" — выход).
void menu_handle_highscores(AppState* app, const InputState* input) {
    if (input_is_pressed(input, KEY_ESCAPE) || input_is_pressed(input, KEY_ENTER) || input_is_pressed(input, KEY_SPACE)) {
        menu_return_to_main(app);
    }
}

// Обработка ввода в меню сохранений.
// app   -- AppState
// input -- InputState
// Логика:
//   - Обновляет menuItemCount из saves_get_list (или 1 если пусто).
//   - Навигация: W/Up, S/Down по слотам.
//   - Enter/Space (если есть сохранения):
//       saves_load_by_index() -> game_init_from_save() -> show_save_preview = 1
//       Переключает на мелкий шрифт (renderer_set_font_mode(app, false)).
//   - Delete (VK_DELETE): saves_delete_slot() -> обновляет selection.
//   - ESC: menu_return_to_main() (крупный шрифт).
void menu_handle_saves(AppState* app, const InputState* input) {
    SaveSlot saves[MAX_SAVES];
    int count = saves_get_list(app, saves, MAX_SAVES);
    app->menuItemCount = count > 0 ? count : 1;

    if (input_is_pressed(input, KEY_UP) || input_is_pressed(input, KEY_W)) {
        if (app->menuSelection > 0) {
            app->menuSelection--;
        }
    }
    if (input_is_pressed(input, KEY_DOWN) || input_is_pressed(input, KEY_S)) {
        if (app->menuSelection < app->menuItemCount - 1) {
            app->menuSelection++;
        }
    }

    if ((input_is_pressed(input, KEY_ENTER) || input_is_pressed(input, KEY_SPACE)) && count > 0) {
        // Загружаем сохранение по индексу
        if (saves_load_by_index(app, app->menuSelection)) {
            // Инициализируем игру из сохранения (запускает игровую музыку)
            game_init_from_save(app, nullptr);
            // Игра запустится из превью в game_tick
            app->game.show_save_preview = 1;
            // Переход в игру -> мелкий шрифт
            renderer_set_font_mode(app, false);
        }
    }

    // Удаление сохранения (Delete ключ - VK_DELETE = 0x2E)
    if (input_is_pressed(input, KEY_DELETE) && count > 0) {
        saves_delete_slot(app, app->menuSelection);
        // После удаления обновляем список
        if (app->menuSelection >= count - 1 && app->menuSelection > 0) {
            app->menuSelection--;
        }
    }

    if (input_is_pressed(input, KEY_ESCAPE)) {
        menu_return_to_main(app);
    }
}

// Обработка ввода в экране смены имени.
// app   -- AppState (playerName, game.player_name, autosaveFilename)
// input -- InputState (input_chars[], input_char_count)
// Глобальные: g_nameInput[], g_nameInputLen
// Логика:
//   - ESC: сброс g_nameInputLen, menu_return_to_main().
//   - Enter (если g_nameInputLen > 0):
//       Копирует g_nameInput -> app->playerName и app->game.player_name.
//       Сбрасывает autosaveFilename (принудительно новое имя файла при следующем автосохранении).
//       Сбрасывает g_nameInputLen, menu_return_to_main().
//   - Backspace: удаляет последний символ из g_nameInput.
//   - Ввод символов: добавляет input->input_chars[] в g_nameInput (макс MAX_NAME_LEN-1).
void menu_handle_change_name(AppState* app, const InputState* input) {
    if (input_is_pressed(input, KEY_ESCAPE)) {
        g_nameInputLen = 0;
        menu_return_to_main(app);
        return;
    }

    if (input_is_pressed(input, KEY_ENTER) && g_nameInputLen > 0) {
        strncpy_s(app->playerName, g_nameInput, MAX_NAME_LEN);
        strncpy_s(app->game.player_name, g_nameInput, MAX_NAME_LEN);
        // Сбрасываем имя файла автосохранения при смене имени
        app->autosaveFilename[0] = '\0';
        g_nameInputLen = 0;
        menu_return_to_main(app);
        return;
    }

    // Обработка Backspace
    if (input_is_pressed(input, KEY_BACKSPACE) && g_nameInputLen > 0) {
        g_nameInputLen--;
        g_nameInput[g_nameInputLen] = 0;
    }

    // Обработка введенных символов
    for (uint8_t i = 0; i < input->input_char_count; ++i) {
        if (g_nameInputLen < MAX_NAME_LEN - 1) {
            g_nameInput[g_nameInputLen++] = input->input_chars[i];
            g_nameInput[g_nameInputLen] = 0;
        }
    }
}

// -----------------------------------------------------------------------------
// Update & Dispatch
// -----------------------------------------------------------------------------

// Обновление состояния меню (анимации, таймеры и т.д.).
// app -- AppState
// Пока пусто, зарезервировано для будущих анимаций меню.
void menu_update(AppState* /*app*/) {
    // Обновление состояния меню (анимации и т.д.)
    // Пока пусто
}

// Главный диспетчер ввода меню: вызывает соответствующий handler по app->menuState.
// app   -- AppState
// input -- InputState
// Switch по menuState:
//   MENU_MAIN         -> menu_handle_main()
//   MENU_PAUSE        -> menu_handle_pause()
//   MENU_GAME_OVER    -> menu_handle_game_over()
//   MENU_HIGHSCORES   -> menu_handle_highscores()
//   MENU_SAVES        -> menu_handle_saves()
//   MENU_CHANGE_NAME  -> menu_handle_change_name()
//   MENU_PLAY_NORMAL  -> (нет обработки, переход в игру)
//   MENU_PLAY_DEFENSE -> (нет обработки, переход в игру)
//   MENU_EXIT         -> (нет обработки, выход)
void menu_handle_input(AppState* app, const InputState* input) {
    switch (app->menuState) {
        case MENU_MAIN:
            menu_handle_main(app, input);
            break;
        case MENU_PAUSE:
            menu_handle_pause(app, input);
            break;
        case MENU_GAME_OVER:
            menu_handle_game_over(app, input);
            break;
        case MENU_HIGHSCORES:
            menu_handle_highscores(app, input);
            break;
        case MENU_SAVES:
            menu_handle_saves(app, input);
            break;
        case MENU_CHANGE_NAME:
            menu_handle_change_name(app, input);
            break;
        case MENU_PLAY_NORMAL:
        case MENU_PLAY_DEFENSE:
        case MENU_EXIT:
            // Эти состояния не должны обрабатываться здесь (переход в игру/выход)
            break;
    }
}