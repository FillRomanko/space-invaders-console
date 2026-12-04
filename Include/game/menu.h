#ifndef SPACE_INVADERS_MENU_H
#define SPACE_INVADERS_MENU_H

#include "../../Include/core/types.h"
#include "../../Include/input/input.h"

// ============================================================
// Меню и UI (Menu System)
// ============================================================
// Отвечает за отрисовку и обработку ввода всех меню:
// главное меню, пауза, Game Over, таблица рекордов, сохранения, смена имени.
// Отрисовка делается через renderer (font sprite system для крупного текста).
// Логика переключений меню — через app->menuState и app->menuSelection.
//
// Архитектура:
//   menu_update()   — вызывается каждый кадр в главном цикле когда in_menu == 1.
//                     Анимации, таймеры, циклическая смена музыкальных треков.
//   menu_handle_input() — диспетчер, вызывает соответствующий handler по app->menuState.
//   menu_draw_*()   — отрисовка конкретного меню через renderer.
// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
// Пункты меню (индексы для menuSelection)
// -----------------------------------------------------------------------------

// Главное меню (MENU_MAIN)
enum MainMenuItem : uint8_t {
    MAIN_PLAY_NORMAL  = 0,  // "Играть (Normal)" — классический бесконечный режим
    MAIN_PLAY_DEFENSE = 1,  // "Играть (Defense)" — защита базы (HP)
    MAIN_HIGHSCORES   = 2,  // "Рекорды" — таблица лидеров (Normal + Defense)
    MAIN_SAVES        = 3,  // "Загрузка игры" — список сохранений с превью
    MAIN_CHANGE_NAME  = 4,  // "Сменить имя" — ввод имени игрока (A-Z, 0-9, backspace)
    MAIN_EXIT         = 5,  // "Выход" — закрыть программу
    MAIN_COUNT        = 6   // всего пунктов
};

// Меню паузы (MENU_PAUSE) — вызывается Esc во время игры
enum PauseMenuItem : uint8_t {
    PAUSE_RESUME      = 0,  // "Продолжить" — вернуться в игру (снять паузу)
    PAUSE_MAIN_MENU   = 1,  // "Главное меню" — выйти в меню (сброс текущей игры, автосохранение)
    PAUSE_EXIT_GAME   = 2,  // "Выход в Windows" — закрыть программу полностью
    PAUSE_COUNT       = 3
};

// Меню Game Over (MENU_GAME_OVER) — при проигрыше (hp = 0 или base_hp = 0)
enum GameOverMenuItem : uint8_t {
    GO_RESTART        = 0,  // "Заново" — рестарт в том же режиме (game_start)
    GO_MAIN_MENU      = 1,  // "Главное меню" — выйти в меню
    GO_EXIT           = 2,  // "Выход" — закрыть программу
    GO_COUNT          = 3
};

// -----------------------------------------------------------------------------
// Функции отрисовки меню (делегируют renderer)
// -----------------------------------------------------------------------------
// Все функции отрисовки используют font sprite system (крупный текст 6x6).
// Цвета: выбранный пункт — COL_MENU_SEL (жёлтый), остальные — COL_MENU_NORM (зелёный).

// Отрисовка главного меню — крупный заголовок "SPACE INVADERS" + список пунктов.
// Использует renderer_draw_menu -> font_draw_menu.
void menu_draw_main(AppState* app);

// Отрисовка меню паузы — заголовок "PAUSED" + пункты.
void menu_draw_pause(AppState* app);

// Отрисовка экрана Game Over — "GAME OVER", финальный счёт, пункты.
void menu_draw_game_over(AppState* app);

// Отрисовка таблицы рекордов — два режима (Normal/Defense) рядом.
// Читает leaderboard_get для обоих режимов, отрисовывает через font sprite.
void menu_draw_highscores(AppState* app);

// Отрисовка списка сохранений — слоты с превью (имя, счёт, время, режим).
// Использует saves_get_list для получения массива SaveSlot.
void menu_draw_saves(AppState* app);

// Отрисовка экрана смены имени — текущее имя + вводимые символы.
// Показывает g_nameInput как "_ИМЯ_" с мигающим курсором.
void menu_draw_change_name(AppState* app);

// -----------------------------------------------------------------------------
// Обработка ввода в меню
// -----------------------------------------------------------------------------
// Каждая функция читает InputState (key_pressed: UP/DOWN/ENTER/ESCAPE/BACKSPACE/символы)
// и меняет app->menuSelection, app->menuState, запускает игры и т.д.
// Важно: используют input_is_pressed() для разовых нажатий (навигация, подтверждение).

// Главное меню: UP/DOWN = навигация, ENTER = выбор, ESC = выход из программы.
void menu_handle_main(AppState* app, const InputState* input);

// Меню паузы: UP/DOWN = навигация, ENTER = выбор, ESC = продолжить (Resume).
void menu_handle_pause(AppState* app, const InputState* input);

// Game Over: UP/DOWN = навигация, ENTER = выбор.
void menu_handle_game_over(AppState* app, const InputState* input);

// Таблица рекордов: ESC / ENTER / BACKSPACE = вернуться в главное меню.
void menu_handle_highscores(AppState* app, const InputState* input);

// Список сохранений: UP/DOWN = навигация, ENTER = загрузить (game_init_from_save),
// DELETE = удалить слот, ESC = назад в главное меню.
void menu_handle_saves(AppState* app, const InputState* input);

// Смена имени: печатаемые символы = добавить, BACKSPACE = удалить,
// ENTER = сохранить имя (в app->playerName), ESC = отмена.
void menu_handle_change_name(AppState* app, const InputState* input);

// -----------------------------------------------------------------------------
// Диспетчер и обновление
// -----------------------------------------------------------------------------

// Главный диспетчер ввода меню.
// Вызывается из main loop когда app->in_menu == 1.
// Переключает на соответствующий handler по app->menuState.
void menu_handle_input(AppState* app, const InputState* input);

// Обновление меню (анимации, таймеры, смена музыки).
// Вызывается каждый кадр в главном цикле когда in_menu == 1.
// Например: циклическая смена музыкальных треков в меню (каждые ~30 сек).
void menu_update(AppState* app);

// -----------------------------------------------------------------------------
// Глобальный буфер ввода имени
// -----------------------------------------------------------------------------
// Используется в меню смены имени И в renderer_draw_change_name.
// g_nameInput — накапливаемые символы (макс MAX_NAME_LEN - 1).
// g_nameInputLen — текущая длина.
extern char g_nameInput[MAX_NAME_LEN];
extern int g_nameInputLen;

#endif // SPACE_INVADERS_MENU_H