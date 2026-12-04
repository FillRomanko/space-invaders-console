#include "render/renderer.h"
#include "core/types.h"
#include "render/sprites.h"
#include "data/leaderboard.h"
#include "game/menu.h"
#include "data/save_system.h"
#include "render/console.h"
#include <windows.h>
#include <cstdio>
#include <cstring>

// ============================================================
// Подсистема рендеринга (Render Subsystem)
// ============================================================
// Отвечает за всю отрисовку: бэк-буфер в памяти, спрайты, текст, UI, меню.
// Использует двойную буферизацию В ПАМЯТИ (g_backBuffer) и ОДИН консольный буфер.
//
// Архитектура:
//   renderer_init()           -- инициализация: скрыть курсор, выделить бэк-буфер, загрузить шрифт
//   renderer_clear()          -- очистка бэк-буфера цветом фона
//   renderer_draw_*()         -- примитивы: char, str, sprite, frame
//   renderer_draw_player/enemies/bullets/powerups/ui -- игровые объекты
//   renderer_draw_menu/pause/game_over/leaderboard/saves/change_name/save_preview -- меню
//   renderer_present()        -- WriteConsoleOutputA: бэк-буфер -> консольный буфер (один вызов/кадр)
//   renderer_update_font()    -- смена шрифта на ОБОИХ буферах двойной буферизации + ресайз бэк-буфера
//   renderer_set_font_mode()  -- явная установка режима (крупный для меню, мелкий для игры/паузы)
//   font_load_from_file()     -- загрузка спрайтового шрифта (96 символов 32..127, каждый 6x6)
//   font_draw_*()             -- отрисовка через спрайтовый шрифт (с фоллбэком на обычный текст)
//
// Двойная буферизация в памяти:
//   g_backBuffer -- один большой CHAR_INFO массив размером консольного буфера.
//   Каждый кадр: renderer_clear -> draw_* -> renderer_present (WriteConsoleOutputA).
//   Никакого переключения консольных буферов (hBuffer[0]/[1] не используются).
//
// Спрайтовый шрифт (Font Atlas):
//   Файл assets/sprites/font.bin — 96 структур FontChar (6x6 каждый).
//   font_draw_char/str/int/menu рисуют "крупными" буквами 6x6.
//   Если шрифт не загружен — фоллбэк на renderer_draw_str (обычный текст 1x1).
//
// Режимы шрифта (console::FontMode):
//   FONT_MODE_GAME (Consolas 5x8) -- игра, пауза (мелкий, больше помещается)
//   FONT_MODE_MENU (Consolas 10x20) -- главное меню, рекорды, сохранения, смена имени, game over (крупный)
//   Переключение происходит в renderer_set_font_mode() при смене состояния меню/игры.
// -----------------------------------------------------------------------------

// Вспомогательная функция: запись символа и атрибута в буфер с проверкой границ по X.
static inline void write_cell(CHAR_INFO* buffer, int width, int x, int y, char c, WORD attr) {
    if (x < 0 || x >= width || y < 0) return;
    buffer[y * width + x].Char.AsciiChar = c;
    buffer[y * width + x].Attributes = attr;
}

// Статические буферы для двойной буферизации в памяти (не консольные).
// g_backBuffer выделяется в renderer_init под текущий размер консольного буфера
// и пересоздаётся при смене шрифта (renderer_update_font / renderer_set_font_mode).
static CHAR_INFO* g_backBuffer = nullptr;
static int g_backBufferWidth = 0;
static int g_backBufferHeight = 0;

// -----------------------------------------------------------------------------
// Font Mode Management
// -----------------------------------------------------------------------------

// Обновление шрифта консоли в зависимости от режима (меню/игра).
// Вызывать в начале кадра ДО renderer_clear.
// Меняет шрифт на ОБОИХ буферах двойной буферизации (hBuffer[0] и hBuffer[1]),
// пересчитывает playWidth/playHeight/offsetX/offsetY и пересоздаёт бэк-буфер в памяти.
// app -- AppState с хэндлами буферов и текущими размерами.
void renderer_update_font(AppState* app) {
    // Определяем желаемый режим шрифта.
    // Крупный шрифт (FONT_MODE_MENU) — только для "настоящих" меню.
    // Пауза (MENU_PAUSE) и геймплей — мелкий шрифт (FONT_MODE_GAME).
    bool isLargeFontMenu = false;
    if (app->game.in_menu) {
        switch (app->menuState) {
            case MENU_MAIN:
            case MENU_HIGHSCORES:
            case MENU_SAVES:
            case MENU_CHANGE_NAME:
            case MENU_GAME_OVER:
                isLargeFontMenu = true;
                break;
            case MENU_PAUSE:
            case MENU_PLAY_NORMAL:
            case MENU_PLAY_DEFENSE:
            case MENU_EXIT:
            default:
                isLargeFontMenu = false;
                break;
        }
    }

    console::FontMode desiredMode = isLargeFontMenu ? console::FONT_MODE_MENU : console::FONT_MODE_GAME;

    // Если режим не менялся — ничего не делаем
    if (app->currentFontMode == static_cast<uint8_t>(desiredMode)) {
        return;
    }

    // Меняем шрифт на ОБОИХ буферах двойной буферизации
    int newCols = 0, newRows = 0;
    bool ok0 = console::SetConsoleFontMode(app->hBuffer[0], desiredMode, &newCols, &newRows);
    bool ok1 = console::SetConsoleFontMode(app->hBuffer[1], desiredMode, &newCols, &newRows);

    if (!ok0 || !ok1) {
        // Не удалось сменить шрифт — остаёмся в старом режиме
        return;
    }

    // Обновляем размеры в AppState
    app->consoleWidth = newCols;
    app->consoleHeight = newRows;

    // Игровая область = окно минус рамка (2 символа по горизонтали и вертикали)
    int actualPlayWidth = newCols - 2;
    int actualPlayHeight = newRows - 2;
    if (actualPlayWidth < 10) actualPlayWidth = 10;
    if (actualPlayHeight < 10) actualPlayHeight = 10;

    app->offsetX = 1;
    app->offsetY = 1;
    app->playWidth = actualPlayWidth;
    app->playHeight = actualPlayHeight;

    // Синхронизируем GameState
    app->game.play_width = actualPlayWidth;
    app->game.play_height = actualPlayHeight;
    app->game.offset_x = 1;
    app->game.offset_y = 1;

    // Пересоздаём бэк-буфер в памяти под новый размер
    delete[] g_backBuffer;
    g_backBufferWidth = newCols;
    g_backBufferHeight = newRows;
    g_backBuffer = new CHAR_INFO[g_backBufferWidth * g_backBufferHeight];

    // Запоминаем текущий режим
    app->currentFontMode = static_cast<uint8_t>(desiredMode);
}

// -----------------------------------------------------------------------------
// Явная установка режима шрифта (вызывать ТОЛЬКО при смене состояния меню/игры).
// isLargeFont = true  -> крупный шрифт для меню (MENU_MAIN, HIGHSCORES, SAVES, CHANGE_NAME, GAME_OVER)
// isLargeFont = false -> мелкий шрифт для игры и паузы
// app         -- AppState
// isLargeFont -- true: FONT_MODE_MENU (крупный), false: FONT_MODE_GAME (мелкий)
// Логика:
//   1. Если режим не менялся — ранний возврат.
//   2. Меняет шрифт на активном консольном буфере (hConsole) с ресайзом окна.
//   3. При успехе: обновляет consoleWidth/Height, playWidth/Height, offsetX/Y.
//   4. Синхронизирует GameState (play_width, play_height, offset_x, offset_y).
//   5. Пересоздаёт g_backBuffer под новый размер.
//   6. Запоминает currentFontMode.
void renderer_set_font_mode(AppState* app, bool isLargeFont) {
    console::FontMode desiredMode = isLargeFont ? console::FONT_MODE_MENU : console::FONT_MODE_GAME;

    // Если режим не менялся — ничего не делаем
    if (app->currentFontMode == static_cast<uint8_t>(desiredMode)) {
        return;
    }

    // Один консольный буфер — меняем шрифт на нём с ресайзом окна
    int newCols = 0, newRows = 0;
    bool ok = console::SetConsoleFontMode(app->hConsole, desiredMode, &newCols, &newRows);

    if (!ok) {
        return;
    }

    // Обновляем размеры в AppState
    app->consoleWidth = newCols;
    app->consoleHeight = newRows;

    // Игровая область = окно минус рамка (2 символа по горизонтали и вертикали)
    int actualPlayWidth = newCols - 2;
    int actualPlayHeight = newRows - 2;
    if (actualPlayWidth < 10) actualPlayWidth = 10;
    if (actualPlayHeight < 10) actualPlayHeight = 10;

    app->offsetX = 1;
    app->offsetY = 1;
    app->playWidth = actualPlayWidth;
    app->playHeight = actualPlayHeight;

    // Синхронизируем GameState
    app->game.play_width = actualPlayWidth;
    app->game.play_height = actualPlayHeight;
    app->game.offset_x = 1;
    app->game.offset_y = 1;

    // Пересоздаём бэк-буфер в памяти под новый размер
    delete[] g_backBuffer;
    g_backBufferWidth = newCols;
    g_backBufferHeight = newRows;
    g_backBuffer = new CHAR_INFO[g_backBufferWidth * g_backBufferHeight];

    // Запоминаем текущий режим
    app->currentFontMode = static_cast<uint8_t>(desiredMode);
}

// -----------------------------------------------------------------------------
// Font Sprite System
// -----------------------------------------------------------------------------

// Загрузка спрайтового шрифта из бинарного файла.
// Файл содержит 96 структур FontChar (символы 32..127), каждая 6x6 пикселей.
// app      -- AppState (шрифт хранится в app->game.font)
// filename -- путь к файлу (пробуются несколько путей в renderer_init)
// Возвращает true при успехе, false если файл не найден или размер не совпадает.
bool font_load_from_file(AppState* app, const char* filename) {
    HANDLE hFile = CreateFileA(filename, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    FontAtlas* font = &app->game.font;
    DWORD read;
    BOOL result = ReadFile(hFile, font->chars, sizeof(FontChar) * FONT_TOTAL_CHARS, &read, nullptr);
    CloseHandle(hFile);

    if (!result || read != sizeof(FontChar) * FONT_TOTAL_CHARS) return false;
    font->loaded = 1;
    return true;
}

// Отрисовка одного символа через спрайтовый шрифт (6x6).
// app  -- AppState (шрифт в app->game.font)
// x, y -- координаты в игровой системе (с учётом offsetX/offsetY)
// c    -- символ (ASCII 32..127)
// color -- WORD атрибут цвета (foreground | background<<4)
// Если шрифт не загружен или символ вне диапазона — ничего не делает.
void font_draw_char(AppState* app, int x, int y, char c, WORD color) {
    FontAtlas* font = &app->game.font;
    if (!font->loaded) return;
    auto uc = static_cast<unsigned char>(c);
    if (uc < 32 || uc > 127) return;

    const FontChar* fc = &font->chars[uc - 32];
    int bufX = app->offsetX + x;
    int bufY = app->offsetY + y;

    for (int row = 0; row < FONT_CHAR_H; ++row) {
        int drawY = bufY + row;
        if (drawY < 0 || drawY >= g_backBufferHeight) continue;
        for (int col = 0; col < FONT_CHAR_W; ++col) {
            char ch = fc->data[row][col];
            if (ch != ' ') {
                int drawX = bufX + col;
                if (drawX >= 0 && drawX < g_backBufferWidth) {
                    write_cell(g_backBuffer, g_backBufferWidth, drawX, drawY, ch, color);
                }
            }
        }
    }
}

// Отрисовка строки через спрайтовый шрифт (с фоллбэком на обычный текст).
// app   -- AppState
// x, y  -- координаты в игровой системе
// str   -- C-строка
// color -- WORD атрибут цвета
// Если шрифт загружен: рисует каждый символ через font_draw_char (шаг 7 по X: 6px символ + 1px отступ).
// Если шрифт НЕ загружен: фоллбэк на renderer_draw_str (обычный текст 1x1).
void font_draw_str(AppState* app, int x, int y, const char* str, WORD color) {
    FontAtlas* font = &app->game.font;
    if (font->loaded) {
        int cursorX = x;
        for (int i = 0; str[i]; ++i) {
            font_draw_char(app, cursorX, y, str[i], color);
            cursorX += FONT_CHAR_W + 1;
        }
    } else {
        // Фоллбэк: обычный текст через renderer_draw_str
        renderer_draw_str(app, x, y, str, color);
    }
}

// Отрисовка целого числа через спрайтовый шрифт (с фоллбэком).
// app   -- AppState
// x, y  -- координаты в игровой системе
// value -- целое число (преобразуется в строку через _itoa_s)
// color -- WORD атрибут цвета
void font_draw_int(AppState* app, int x, int y, int value, WORD color) {
    char buf[32];
    _itoa_s(value, buf, 10);
    font_draw_str(app, x, y, buf, color);
}

// Отрисовка вертикального меню через спрайтовый шрифт (с фоллбэком).
// app            -- AppState
// x, y           -- координаты верхнего пункта в игровой системе
// items          -- массив строк пунктов меню
// count          -- количество пунктов
// selected       -- индекс выбранного пункта (подсвечивается selected_color)
// normal_color   -- цвет невыбранных пунктов
// selected_color -- цвет выбранного пункта
// Высота строки: FONT_CHAR_H (6) если шрифт загружен, иначе 1 (обычный текст).
void font_draw_menu(AppState* app, int x, int y, const char* items[], int count, int selected, WORD normal_color, WORD selected_color) {
    FontAtlas* font = &app->game.font;
    int lineHeight = font->loaded ? FONT_CHAR_H : 1; // обычный текст = 1 строка
    for (int i = 0; i < count; ++i) {
        WORD color = (i == selected) ? selected_color : normal_color;
        font_draw_str(app, x, y + i * lineHeight, items[i], color);
    }
}

// ============================================================
// Core Renderer API
// ============================================================

// Инициализация подсистемы рендеринга.
// app -- AppState (должен иметь валидный hConsole от console::InitializeConsole)
// Действия:
//   1. Настраивает hBuffer[0] = hConsole, hBuffer[1] = nullptr (один буфер).
//   2. Скрывает курсор (SetConsoleCursorInfo).
//   3. Выделяет g_backBuffer в памяти под размер консольного буфера.
//   4. Пытается загрузить спрайтовый шрифт из assets/sprites/font.bin (несколько путей).
// Возвращает true (всегда успешно — шрифт не критичен, есть фоллбэк).
bool renderer_init(AppState* app) {
    // Используем ТОЛЬКО ОДИН консольный буфер (hConsole).
    // Двойная буферизация делается в памяти (g_backBuffer).
    app->hBuffer[0] = app->hConsole;
    app->hBuffer[1] = nullptr; // не используется
    app->activeBuffer = 0;

    // Скрываем курсор
    CONSOLE_CURSOR_INFO cursorInfo = {1, FALSE};
    SetConsoleCursorInfo(app->hConsole, &cursorInfo);

    // Выделяем системный бэк-буфер в памяти
    CONSOLE_SCREEN_BUFFER_INFO info;
    GetConsoleScreenBufferInfo(app->hConsole, &info);
    g_backBufferWidth = info.dwSize.X;
    g_backBufferHeight = info.dwSize.Y;
    g_backBuffer = new CHAR_INFO[g_backBufferWidth * g_backBufferHeight];

    // Загружаем шрифт - пробуем несколько путей
    if (!font_load_from_file(app, "assets/sprites/font.bin")) {
        if (!font_load_from_file(app, "../assets/sprites/font.bin")) {
            font_load_from_file(app, "../../assets/sprites/font.bin");
        }
    }

    return true;
}

// Очистка бэк-буфера заданным цветом.
// app  -- AppState (не используется, для единообразия API)
// color -- WORD атрибут (foreground | background<<4), напр. COL_GAME_BG
// Заполняет весь g_backBuffer пробелами с заданным атрибутом.
void renderer_clear(AppState* /*app*/, WORD color) {
    int total = g_backBufferWidth * g_backBufferHeight;
    for (int i = 0; i < total; ++i) {
        g_backBuffer[i].Char.AsciiChar = ' ';
        g_backBuffer[i].Attributes = color;
    }
}

// Получение указателя на бэк-буфер для прямой записи (редко используется).
// app -- AppState (не используется)
// Возвращает указатель на g_backBuffer (CHAR_INFO[width*height]).
CHAR_INFO* renderer_get_buffer(AppState* /*app*/) {
    return g_backBuffer;
}

// -----------------------------------------------------------------------------
// Drawing Primitives
// -----------------------------------------------------------------------------

// Отрисовка одного символа (обычный текст 1x1, для спрайтов игры).
// app  -- AppState (для offsetX/offsetY)
// x, y -- координаты в игровой системе (0..playWidth-1, 0..playHeight-1)
// c    -- ASCII символ
// color -- WORD атрибут цвета
// Применяет offsetX/offsetY, проверяет границы g_backBuffer, пишет через write_cell.
void renderer_draw_char(const AppState* app, int x, int y, char c, WORD color) {
    // Обычный текст (для спрайтов игры)
    int bufX = app->offsetX + x;
    int bufY = app->offsetY + y;

    if (bufX >= 0 && bufX < g_backBufferWidth && bufY >= 0 && bufY < g_backBufferHeight) {
        write_cell(g_backBuffer, g_backBufferWidth, bufX, bufY, c, color);
    }
}

// Отрисовка строки (обычный текст 1x1).
// app  -- AppState
// x, y -- координаты в игровой системе
// str  -- C-строка
// color -- WORD атрибут цвета
// Пишет последовательно символы через write_cell с проверкой границ по X.
void renderer_draw_str(const AppState* app, int x, int y, const char* str, WORD color) {
    int bufX = app->offsetX + x;
    int bufY = app->offsetY + y;

    if (bufY < 0 || bufY >= g_backBufferHeight) return;

    for (int i = 0; str[i] && bufX + i < g_backBufferWidth; ++i) {
        write_cell(g_backBuffer, g_backBufferWidth, bufX + i, bufY, str[i], color);
    }
}

// Отрисовка спрайта (массива строк) обычным текстом.
// app   -- AppState
// x, y  -- координаты левого верхнего угла в игровой системе
// sprite -- массив строк (каждая строка — одна линия спрайта)
// lines  -- количество строк
// color  -- WORD атрибут цвета
// Вызывает renderer_draw_str для каждой строки со смещением по Y.
void renderer_draw_sprite(const AppState* app, int x, int y, const char* sprite[], int lines, WORD color) {
    for (int i = 0; i < lines; ++i) {
        if (sprite[i]) {
            renderer_draw_str(app, x, y + i, sprite[i], color);
        }
    }
}

// Отрисовка спрайта с прозрачным символом (пропускает transparent_char).
// app             -- AppState
// x, y            -- координаты левого верхнего угла в игровой системе
// sprite          -- массив строк спрайта
// lines           -- количество строк
// color           -- WORD атрибут цвета
// transparent_char -- символ, который НЕ рисуется (прозрачность), напр. ' '
// Вложенные циклы: по строкам спрайта, внутри — по символам строки.
// Пропускает transparent_char, пишет остальные через write_cell с проверкой границ.
void renderer_draw_sprite_transparent(const AppState* app, int x, int y, const char* sprite[], int lines, WORD color, char transparent_char) {
    for (int i = 0; i < lines; ++i) {
        if (!sprite[i]) continue;
        const char* line = sprite[i];
        int bufY = app->offsetY + y + i;
        if (bufY < 0 || bufY >= g_backBufferHeight) continue;

        for (int j = 0; line[j]; ++j) {
            if (line[j] != transparent_char) {
                int bufX = app->offsetX + x + j;
                if (bufX >= 0 && bufX < g_backBufferWidth) {
                    write_cell(g_backBuffer, g_backBufferWidth, bufX, bufY, line[j], color);
                }
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Frame & Game Objects
// -----------------------------------------------------------------------------

// Отрисовка рамки игровой области.
// app -- AppState (использует offsetX, offsetY, playWidth, playHeight)
// Рамка рисуется по периметру игровой области:
//   - Верх/низ: '-' по горизонтали
//   - Стороны: '|' по вертикали
//   - Углы: '+'
// Цвет: COL_FRAME. Проверяет границы g_backBuffer перед каждой записью.
void renderer_draw_frame(const AppState* app) {
    int left = app->offsetX;
    int right = app->offsetX + app->playWidth - 1;
    int top = app->offsetY;
    int bottom = app->offsetY + app->playHeight - 1;

    WORD frameColor = COL_FRAME;

    // Верх и низ
    for (int x = left; x <= right; ++x) {
        if (top >= 0 && top < g_backBufferHeight) write_cell(g_backBuffer, g_backBufferWidth, x, top, '-', frameColor);
        if (bottom >= 0 && bottom < g_backBufferHeight) write_cell(g_backBuffer, g_backBufferWidth, x, bottom, '-', frameColor);
    }

    // Стороны
    for (int y = top; y <= bottom; ++y) {
        if (y >= 0 && y < g_backBufferHeight) {
            write_cell(g_backBuffer, g_backBufferWidth, left, y, '|', frameColor);
            write_cell(g_backBuffer, g_backBufferWidth, right, y, '|', frameColor);
        }
    }

    // Углы
    if (top >= 0 && top < g_backBufferHeight && left >= 0 && left < g_backBufferWidth)
        write_cell(g_backBuffer, g_backBufferWidth, left, top, '+', frameColor);
    if (top >= 0 && top < g_backBufferHeight && right >= 0 && right < g_backBufferWidth)
        write_cell(g_backBuffer, g_backBufferWidth, right, top, '+', frameColor);
    if (bottom >= 0 && bottom < g_backBufferHeight && left >= 0 && left < g_backBufferWidth)
        write_cell(g_backBuffer, g_backBufferWidth, left, bottom, '+', frameColor);
    if (bottom >= 0 && bottom < g_backBufferHeight && right >= 0 && right < g_backBufferWidth)
        write_cell(g_backBuffer, g_backBufferWidth, right, bottom, '+', frameColor);
}

// Отрисовка игрока (корабля) и щита.
// app -- AppState (игрок в app->game.player)
// Спрайт игрока: SPRITE_PLAYER (прозрачный, transparent_char=' ').
// Позиция: центр спрайта в player.x, player.y.
// Если shield_active — рисует прямоугольник '#' вокруг корабля (COL_CYAN на чёрном).
// Размер щита: SPRITE_PLAYER_W/H + 2*shield_hitbox_extra по краям.
void renderer_draw_player(AppState* app) {
    GameState* gs = &app->game;
    Player* p = &gs->player;

    int spriteX = p->x - SPRITE_PLAYER_W / 2;
    int spriteY = p->y - SPRITE_PLAYER_H + 1;

    renderer_draw_sprite_transparent(app, spriteX, spriteY, SPRITE_PLAYER, SPRITE_PLAYER_H, COL_PLAYER, ' ');

    if (p->shield_active) {
        int shieldX = spriteX - p->shield_hitbox_extra;
        int shieldY = spriteY - p->shield_hitbox_extra;
        int shieldW = SPRITE_PLAYER_W + 2 * p->shield_hitbox_extra;
        int shieldH = SPRITE_PLAYER_H + 2 * p->shield_hitbox_extra;

        WORD shieldColor = COL_CYAN | (COL_BLACK << 4);
        for (int i = 0; i < shieldW; ++i) {
            renderer_draw_char(app, shieldX + i, shieldY, '#', shieldColor);
            renderer_draw_char(app, shieldX + i, shieldY + shieldH - 1, '#', shieldColor);
        }
        for (int i = 0; i < shieldH; ++i) {
            renderer_draw_char(app, shieldX, shieldY + i, '#', shieldColor);
            renderer_draw_char(app, shieldX + shieldW - 1, shieldY + i, '#', shieldColor);
        }
    }
}

// Отрисовка всех активных врагов.
// app -- AppState (враги в app->game.enemies[], count в enemy_count)
// Для каждого активного врага:
//   1. Основной спрайт: SPRITE_ENEMY (прозрачный, transparent_char=' ') цвет COL_ENEMY.
//   2. Зелёная деталь (глаза): SPRITE_ENEMY_GREEN (прозрачный) цвет COL_ENEMY_GREEN.
//      Рисуется от ТОЙ ЖЕ точки (spriteX, spriteY), что и основной спрайт.
//      В SPRITE_ENEMY_GREEN первые 2 строки пустые (""), поэтому контент (глаза в строке 2)
//      идеально совпадает с основным спрайтом при одинаковой позиции левого верхнего угла.
void renderer_draw_enemies(AppState* app) {
    GameState* gs = &app->game;

    for (int i = 0; i < gs->enemy_count; ++i) {
        Enemy* e = &gs->enemies[i];
        if (!e->active) continue;

        int spriteX = e->x - SPRITE_ENEMY_W / 2;
        int spriteY = e->y - SPRITE_ENEMY_H / 2;

        renderer_draw_sprite_transparent(app, spriteX, spriteY, SPRITE_ENEMY, SPRITE_ENEMY_H, COL_ENEMY, ' ');

        // Зелёная часть: рисуем от ТОЙ ЖЕ точки (spriteX, spriteY), что и основной спрайт.
        // В SPRITE_ENEMY_GREEN первые 2 строки пустые (""), поэтому контент (глаза в строке 2)
        // идеально совпадает с основным спрайтом при одинаковой позиции левого верхнего угла.
        renderer_draw_sprite_transparent(app, spriteX, spriteY, SPRITE_ENEMY_GREEN, SPRITE_ENEMY_GREEN_H, COL_ENEMY_GREEN, ' ');
    }
}

// Отрисовка всех пуль (три массива: вверх, вправо-вверх, влево-вверх).
// app -- AppState (пули в bullets_up, bullets_ur, bullets_ul)
// Пули вверх: символ SPRITE_BULLET (обычно '|' или '^'), цвет COL_BULLET.
// Пули UR (up-right): символ '/', цвет COL_BULLET.
// Пули UL (up-left): символ '\\', цвет COL_BULLET.
// Все пули рисуются через renderer_draw_char (обычный текст 1x1).
void renderer_draw_bullets(AppState* app) {
    GameState* gs = &app->game;

    for (int i = 0; i < gs->bullet_up_count; ++i) {
        Bullet* b = &gs->bullets_up[i];
        if (b->active) {
            renderer_draw_char(app, b->x, b->y, SPRITE_BULLET, COL_BULLET);
        }
    }

    for (int i = 0; i < gs->bullet_ur_count; ++i) {
        Bullet* b = &gs->bullets_ur[i];
        if (b->active) {
            renderer_draw_char(app, b->x, b->y, '/', COL_BULLET);
        }
    }

    for (int i = 0; i < gs->bullet_ul_count; ++i) {
        Bullet* b = &gs->bullets_ul[i];
        if (b->active) {
            renderer_draw_char(app, b->x, b->y, '\\', COL_BULLET);
        }
    }
}

// Отрисовка активных усилий (power-ups).
// app -- AppState (powerups в app->game.powerups[], count в powerup_count)
// Для каждого активного:
//   - Выбирает спрайт по типу: SHIELD, TRIPLE_STRAIGHT, TRIPLE_DIAGONAL.
//   - Рисует через renderer_draw_sprite_transparent (прозрачный, transparent_char=' ').
//   - Позиция: p->x - 1, p->y - 1 (центрирование 3x3 спрайта).
//   - Цвет: COL_POWERUP.
void renderer_draw_powerups(AppState* app) {
    GameState* gs = &app->game;

    for (int i = 0; i < gs->powerup_count; ++i) {
        PowerUp* p = &gs->powerups[i];
        if (!p->active) continue;

        const char** sprite = nullptr;
        switch (p->type) {
            case POWERUP_SHIELD:
                sprite = SPRITE_POWERUP_SHIELD;
                break;
            case POWERUP_TRIPLE_STRAIGHT:
                sprite = SPRITE_POWERUP_TRIPLE_STRAIGHT;
                break;
            case POWERUP_TRIPLE_DIAGONAL:
                sprite = SPRITE_POWERUP_TRIPLE_DIAGONAL;
                break;
            case POWERUP_NONE:
            default:
                break;
        }

        if (sprite) { // я не знаю почему компилятор при наличии default и остального пишет что всегда true :(
            renderer_draw_sprite_transparent(app, p->x - 1, p->y - 1, sprite, SPRITE_POWERUP_H, COL_POWERUP, ' ');
        }
    }
}

// -----------------------------------------------------------------------------
// UI (HUD)
// -----------------------------------------------------------------------------

// Отрисовка игрового UI (HUD): счёт, жизни, база (defense), активные баффы.
// app -- AppState
// Положение:
//   - SCORE: слева сверху (x=2, y=1), значение жёлтым.
//   - LIVES: справа сверху (play_width - 14), значение красным.
//   - BASE (только MODE_DEFENSE): по центру сверху, HP/MAX жёлтым/зелёным.
//   - Баффы (SHIELD, TRIPLE, DIAG): слева под счётом (y=2,3...), таймеры в секундах (/60).
// Все тексты через renderer_draw_str (обычный 1x1).
void renderer_draw_ui(AppState* app) {
    GameState* gs = &app->game;

    // Обычный текст — 1 символ = 1 ячейка. play_width ~300 в игровом режиме.
    renderer_draw_str(app, 2, 1, "SCORE:", COL_UI_TEXT);
    char scoreBuf[32];
    _itoa_s(static_cast<int>(gs->player.score), scoreBuf, 10);
    renderer_draw_str(app, 9, 1, scoreBuf, COL_UI_YELLOW);

    renderer_draw_str(app, gs->play_width - 14, 1, "LIVES:", COL_UI_TEXT);
    char hpBuf[16];
    _itoa_s(gs->player.hp, hpBuf, 10);
    renderer_draw_str(app, gs->play_width - 7, 1, hpBuf, COL_UI_RED);

    if (gs->mode == MODE_DEFENSE) {
        int baseX = gs->play_width / 2 - 10;
        renderer_draw_str(app, baseX, 1, "BASE:", COL_UI_TEXT);
        char baseHpBuf[16], baseMaxBuf[16];
        _itoa_s(gs->base_hp, baseHpBuf, 10);
        _itoa_s(gs->base_max_hp, baseMaxBuf, 10);
        renderer_draw_str(app, baseX + 6, 1, baseHpBuf, COL_UI_YELLOW);
        renderer_draw_str(app, baseX + 6 + static_cast<int>(strlen(baseHpBuf)), 1, "/", COL_UI_TEXT);
        renderer_draw_str(app, baseX + 6 + static_cast<int>(strlen(baseHpBuf)) + 1, 1, baseMaxBuf, COL_UI_GREEN);
    }

    int y = 2;
    if (gs->player.shield_active) {
        renderer_draw_str(app, 2, y, "SHIELD", COL_POWERUP);
        y++;
    }
    if (gs->player.triple_straight_timer > 0) {
        renderer_draw_str(app, 2, y, "TRIPLE: ", COL_POWERUP);
        char tBuf[16];
        _itoa_s(gs->player.triple_straight_timer / 60, tBuf, 10);
        renderer_draw_str(app, 10, y, tBuf, COL_YELLOW);
        y++;
    }
    if (gs->player.triple_diagonal_timer > 0) {
        renderer_draw_str(app, 2, y, "DIAG: ", COL_POWERUP);
        char dBuf[16];
        _itoa_s(gs->player.triple_diagonal_timer / 60, dBuf, 10);
        renderer_draw_str(app, 9, y, dBuf, COL_YELLOW);
    }
}

// Отрисовка главного меню.
// app -- AppState
// Полная перерисовка: clear -> frame -> заголовок -> имя игрока -> пункты меню -> подсказка.
// Заголовок "=== SPACE INVADERS ===" центрирован по playWidth.
// Имя игрока центрировано.
// Пункты меню (MAIN_COUNT=6): центрированы, выбранный = COL_MENU_SEL, остальные = COL_MENU_NORM.
// Подсказка управления внизу центрирована, COL_UI_TEXT.
void renderer_draw_menu(AppState* app) {
    renderer_clear(app, COL_MENU_BG);
    renderer_draw_frame(app);

    // Обычный текст — 1 символ = 1 ячейка. Центрируем по playWidth.
    int titleX = app->playWidth / 2 - 10; // "=== SPACE INVADERS ===" = 21 символ
    renderer_draw_str(app, titleX, 2, "=== SPACE INVADERS ===", COL_MENU_SEL);

    int nameX = app->playWidth / 2 - static_cast<int>(strlen(app->playerName)) / 2;
    renderer_draw_str(app, nameX, 4, app->playerName, COL_UI_YELLOW);

    // Пункты меню — центрированные, по 1 строке на пункт
    int startY = app->playHeight / 2 - MAIN_COUNT / 2;

    for (int i = 0; i < MAIN_COUNT; ++i) {
        const char* items[MAIN_COUNT] = {
            "PLAY NORMAL",
            "PLAY DEFENSE",
            "HIGH SCORES",
            "SAVES",
            "CHANGE NAME",
            "EXIT GAME"
        };
        WORD color = (i == app->menuSelection) ? COL_MENU_SEL : COL_MENU_NORM;
        int itemX = app->playWidth / 2 - static_cast<int>(strlen(items[i])) / 2;
        renderer_draw_str(app, itemX, startY + i, items[i], color);
    }

    const char* hint = "W/S or Arrows to navigate, Enter to select";
    int hintX = app->playWidth / 2 - static_cast<int>(strlen(hint)) / 2;
    renderer_draw_str(app, hintX, startY + MAIN_COUNT + 1, hint, COL_UI_TEXT);
}

// Отрисовка меню паузы (поверх игры, без clear).
// app -- AppState (const, только чтение)
// Рисует заголовок "=== PAUSED ===" и пункты (RESUME, MAIN MENU, EXIT GAME).
// Выбранный пункт = COL_MENU_SEL, остальные = COL_UI_TEXT.
// Не вызывает renderer_clear — игра под меню остаётся видимой.
void renderer_draw_pause(const AppState* app) {
    renderer_draw_str(app, app->playWidth / 2 - 7, app->playHeight / 2 - 4, "=== PAUSED ===", COL_MENU_SEL);

    int startY = app->playHeight / 2 - PAUSE_COUNT / 2;
    for (int i = 0; i < PAUSE_COUNT; ++i) {
        const char* items[PAUSE_COUNT] = {
            "RESUME",
            "MAIN MENU",
            "EXIT GAME"
        };
        WORD color = (i == app->menuSelection) ? COL_MENU_SEL : COL_UI_TEXT;
        int itemX = app->playWidth / 2 - static_cast<int>(strlen(items[i])) / 2;
        renderer_draw_str(app, itemX, startY + i, items[i], color);
    }
}

// Отрисовка экрана Game Over.
// app -- AppState
// Полная перерисовка: clear (COL_GAME_BG) -> frame -> "GAME OVER" (красным) -> FINAL SCORE (жёлтым) -> пункты меню.
// Пункты (GO_COUNT=3): RESTART, MAIN MENU, EXIT. Выбранный = COL_MENU_SEL, остальные = COL_UI_TEXT.
// Центрирование по playWidth.
void renderer_draw_game_over(AppState* app) {
    GameState* gs = &app->game;
    renderer_clear(app, COL_GAME_BG);
    renderer_draw_frame(app);

    renderer_draw_str(app, app->playWidth / 2 - 4, app->playHeight / 2 - 5, "GAME OVER", COL_UI_RED);

    const char* scoreLabel = "FINAL SCORE:";
    renderer_draw_str(app, app->playWidth / 2 - static_cast<int>(strlen(scoreLabel)) / 2, app->playHeight / 2 - 3, scoreLabel, COL_UI_TEXT);
    char scoreBuf[32];
    _itoa_s(static_cast<int>(gs->player.score), scoreBuf, 10);
    renderer_draw_str(app, app->playWidth / 2 - static_cast<int>(strlen(scoreBuf)) / 2, app->playHeight / 2 - 2, scoreBuf, COL_UI_YELLOW);

    int startY = app->playHeight / 2;
    for (int i = 0; i < GO_COUNT; ++i) {
        const char* items[GO_COUNT] = {
            "RESTART",
            "MAIN MENU",
            "EXIT"
        };
        WORD color = (i == app->menuSelection) ? COL_MENU_SEL : COL_UI_TEXT;
        int itemX = app->playWidth / 2 - static_cast<int>(strlen(items[i])) / 2;
        renderer_draw_str(app, itemX, startY + i, items[i], color);
    }
}

// Отрисовка таблицы рекордов (Leaderboard) — две колонки: NORMAL и DEFENSE.
// app -- AppState
// Полная перерисовка: clear -> frame -> заголовок -> заголовки колонок -> записи -> ранги игрока -> подсказка.
// Читает обе таблицы через leaderboard_get (уже отсортированы по убыванию score).
// Получает ранг текущего игрока через leaderboard_get_rank.
// Левая колонка: NORMAL MODE, правая: DEFENSE MODE.
// Формат строки: "NN.  NAME                 SCORE".
// Имя текущего игрока подсвечивается жёлтым (COL_UI_YELLOW), остальные — COL_UI_TEXT.
// Максимум строк ограничен высотой экрана (playHeight - 10) и MAX_LEADERBOARD.
// Внизу: YOUR RANK (NORMAL/DEFENSE) жёлтым, подсказка ESC — COL_UI_TEXT.
void renderer_draw_leaderboard(AppState* app) {
    renderer_clear(app, COL_MENU_BG);
    renderer_draw_frame(app);

    const char* title = "HIGH SCORES";
    renderer_draw_str(app, app->playWidth / 2 - static_cast<int>(strlen(title)) / 2, 2, title, COL_MENU_SEL);

    // Заголовки двух колонок
    int halfWidth = app->playWidth / 2;
    int leftColX = 4;
    int rightColX = halfWidth + 2;

    renderer_draw_str(app, leftColX, 4, "NORMAL MODE", COL_MENU_SEL);
    renderer_draw_str(app, rightColX, 4, "DEFENSE MODE", COL_MENU_SEL);

    const char* header = "RANK  NAME              SCORE";
    renderer_draw_str(app, leftColX, 5, header, COL_UI_TEXT);
    renderer_draw_str(app, rightColX, 5, header, COL_UI_TEXT);

    // Читаем обе таблицы рекордов (уже отсортированы по убыванию score в файле)
    LeaderboardEntry normal_entries[MAX_LEADERBOARD];
    LeaderboardEntry defense_entries[MAX_LEADERBOARD];
    int normal_count = leaderboard_get(app, MODE_NORMAL, normal_entries, MAX_LEADERBOARD);
    int defense_count = leaderboard_get(app, MODE_DEFENSE, defense_entries, MAX_LEADERBOARD);

    // Получаем ранг текущего игрока в каждом режиме
    int normal_rank = leaderboard_get_rank(app, MODE_NORMAL, app->playerName);
    int defense_rank = leaderboard_get_rank(app, MODE_DEFENSE, app->playerName);

    // Рисуем две независимые колонки
    int maxRows = (app->playHeight - 10 > MAX_LEADERBOARD) ? MAX_LEADERBOARD : app->playHeight - 10;

    // Левая колонка - NORMAL
    for (int i = 0; i < normal_count && i < maxRows; ++i) {
        int y = 7 + i;
        char scoreBuf[32];
        _itoa_s(static_cast<int>(normal_entries[i].score), scoreBuf, 10);
        char line[128];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "%2d.  %-20s  %s", i + 1, normal_entries[i].name, scoreBuf);
        // Подсвечиваем жёлтым, если имя совпадает с текущим игроком
        WORD color = (strcmp(normal_entries[i].name, app->playerName) == 0) ? COL_UI_YELLOW : COL_UI_TEXT;
        renderer_draw_str(app, leftColX, y, line, color);
    }

    // Правая колонка - DEFENSE
    for (int i = 0; i < defense_count && i < maxRows; ++i) {
        int y = 7 + i;
        char scoreBuf[32];
        _itoa_s(static_cast<int>(defense_entries[i].score), scoreBuf, 10);
        char line[128];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "%2d.  %-20s  %s", i + 1, defense_entries[i].name, scoreBuf);
        // Подсвечиваем жёлтым, если имя совпадает с текущим игроком
        WORD color = (strcmp(defense_entries[i].name, app->playerName) == 0) ? COL_UI_YELLOW : COL_UI_TEXT;
        renderer_draw_str(app, rightColX, y, line, color);
    }

    if (normal_count == 0 && defense_count == 0) {
        renderer_draw_str(app, app->playWidth / 2 - 5, app->playHeight / 2, "NO SCORES YET", COL_UI_TEXT);
    }

    // Показываем ранг текущего игрока внизу
    int rankY = app->playHeight - 5;
    char rankBuf[64];

    // NORMAL rank
    if (normal_rank > 0) {
        _snprintf_s(rankBuf, sizeof(rankBuf), _TRUNCATE, "YOUR RANK (NORMAL): %d", normal_rank);
    } else {
        _snprintf_s(rankBuf, sizeof(rankBuf), _TRUNCATE, "YOUR RANK (NORMAL): ---");
    }
    renderer_draw_str(app, leftColX, rankY, rankBuf, COL_UI_YELLOW);

    // DEFENSE rank
    if (defense_rank > 0) {
        _snprintf_s(rankBuf, sizeof(rankBuf), _TRUNCATE, "YOUR RANK (DEFENSE): %d", defense_rank);
    } else {
        _snprintf_s(rankBuf, sizeof(rankBuf), _TRUNCATE, "YOUR RANK (DEFENSE): ---");
    }
    renderer_draw_str(app, rightColX, rankY, rankBuf, COL_UI_YELLOW);

    const char* hint = "PRESS ESC TO RETURN";
    renderer_draw_str(app, app->playWidth / 2 - static_cast<int>(strlen(hint)) / 2, app->playHeight - 3, hint, COL_UI_TEXT);
}

// Отрисовка меню сохранений (список слотов).
// app -- AppState
// Полная перерисовка: clear -> frame -> заголовок -> список слотов / "NO SAVES FOUND" -> подсказка.
// Читает список сохранений через saves_get_list.
// Формат строки: "NN  PLAYER        DD.MM.YYYY HH:MM  MODE     SCORE".
// Выбранный слот = COL_MENU_SEL, остальные = COL_UI_TEXT.
// Подсказка: ENTER=LOAD, DEL=DELETE, ESC=BACK.
void renderer_draw_saves(AppState* app) {
    renderer_clear(app, COL_MENU_BG);
    renderer_draw_frame(app);

    const char* title = "SAVED GAMES";
    renderer_draw_str(app, app->playWidth / 2 - static_cast<int>(strlen(title)) / 2, 2, title, COL_MENU_SEL);

    SaveSlot saves[MAX_SAVES];
    int count = saves_get_list(app, saves, MAX_SAVES);

    if (count == 0) {
        const char* msg = "NO SAVES FOUND";
        renderer_draw_str(app, app->playWidth / 2 - static_cast<int>(strlen(msg)) / 2, app->playHeight / 2, msg, COL_UI_TEXT);
    } else {
        const char* header = "SEL  PLAYER        DATE       TIME     MODE     SCORE";
        renderer_draw_str(app, 4, 4, header, COL_UI_TEXT);

        for (int i = 0; i < count; ++i) {
            FILETIME ft;
            ft.dwLowDateTime = static_cast<DWORD>(saves[i].timestamp & 0xFFFFFFFF);
            ft.dwHighDateTime = static_cast<DWORD>(saves[i].timestamp >> 32);

            SYSTEMTIME st;
            FileTimeToSystemTime(&ft, &st);

            char buffer[128];
            const char* modeStr = (saves[i].mode == MODE_NORMAL) ? "NORMAL" : "DEFENSE";
            _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%2d  %-12s  %02d.%02d.%04d %02d:%02d  %-6s  %u",
                i, saves[i].player_name, st.wDay, st.wMonth, st.wYear, st.wHour, st.wMinute, modeStr, saves[i].player.score);

            WORD color = (i == app->menuSelection) ? COL_MENU_SEL : COL_UI_TEXT;
            int y = 6 + i;
            renderer_draw_str(app, 4, y, buffer, color);
        }
    }

    const char* hint = "ENTER: LOAD  DEL: DELETE  ESC: BACK";
    renderer_draw_str(app, app->playWidth / 2 - static_cast<int>(strlen(hint)) / 2, app->playHeight - 3, hint, COL_UI_TEXT);
}


// Отрисовка экрана смены имени игрока.
// app -- AppState (использует глобальные g_nameInput, g_nameInputLen для вводимого имени)
// Полная перерисовка: clear -> frame -> заголовок -> CURRENT name -> NEW name (с подчеркиванием-курсором) -> подсказка.
// CURRENT: текущее имя (app->playerName), жёлтым.
// NEW: вводимое имя (g_nameInput), белым. Курсор — '_' в позиции g_nameInputLen, COL_MENU_SEL.
// Подсказка: TYPE NAME AND PRESS ENTER, ESC TO CANCEL.
void renderer_draw_change_name(AppState* app) {
    renderer_clear(app, COL_MENU_BG);
    renderer_draw_frame(app);

    int centerY = app->playHeight / 2;

    const char* title = "CHANGE NAME";
    renderer_draw_str(app, app->playWidth / 2 - static_cast<int>(strlen(title)) / 2, centerY - 4, title, COL_MENU_SEL);

    const char* currLabel = "CURRENT: ";
    renderer_draw_str(app, app->playWidth / 2 - 10, centerY - 2, currLabel, COL_UI_TEXT);
    renderer_draw_str(app, app->playWidth / 2 + 1, centerY - 2, app->playerName, COL_MENU_SEL);

    const char* newLabel = "NEW: ";
    renderer_draw_str(app, app->playWidth / 2 - 10, centerY, newLabel, COL_UI_TEXT);
    renderer_draw_str(app, app->playWidth / 2 + 1, centerY, g_nameInput, COL_UI_TEXT);

    // Курсор подчеркиванием
    int cursorX = app->playWidth / 2 + 1 + g_nameInputLen;
    renderer_draw_char(app, cursorX, centerY, '_', COL_MENU_SEL);

    const char* hint = "TYPE NAME AND PRESS ENTER, ESC TO CANCEL";
    renderer_draw_str(app, app->playWidth / 2 - static_cast<int>(strlen(hint)) / 2, centerY + 3, hint, COL_UI_TEXT);
}

// Отрисовка превью сохранения (при загрузке игры — показывает состояние перед продолжением).
// app -- AppState
// Полная перерисовка игровой сцены: clear -> frame -> player -> enemies -> bullets -> powerups -> UI.
// По центру: "PRESS ANY KEY TO RESUME..." (COL_MENU_SEL).
// Используется когда app.game.show_save_preview = 1 (после загрузки сохранения).
void renderer_draw_save_preview(AppState* app) {
    renderer_clear(app, COL_GAME_BG);
    renderer_draw_frame(app);
    renderer_draw_player(app);
    renderer_draw_enemies(app);
    renderer_draw_bullets(app);
    renderer_draw_powerups(app);
    renderer_draw_ui(app);

    const char* msg = "PRESS ANY KEY TO RESUME...";
    renderer_draw_str(app, app->playWidth / 2 - static_cast<int>(strlen(msg)) / 2, app->playHeight / 2, msg, COL_MENU_SEL);
}

// -----------------------------------------------------------------------------
// Presentation
// -----------------------------------------------------------------------------

// Презентация кадра: копирует бэк-буфер в памяти (g_backBuffer) в консольный буфер.
// app -- AppState (использует hConsole)
// Один вызов WriteConsoleOutputA за кадр.
// Параметры:
//   - hBuf = app->hConsole (активный консольный буфер)
//   - bufSize = размер g_backBuffer (width x height)
//   - bufCoord = {0,0} (читаем из начала бэк-буфера)
//   - writeRegion = весь буфер (0,0 до width-1, height-1)
// Это единственный вызов Win32 API для вывода на экран за кадр.
void renderer_present(const AppState* app) {
    // Один буфер — без переключения
    HANDLE hBuf = app->hConsole;

    COORD bufSize = { static_cast<SHORT>(g_backBufferWidth), static_cast<SHORT>(g_backBufferHeight) };
    COORD bufCoord = { 0, 0 };
    SMALL_RECT writeRegion = { 0, 0, static_cast<SHORT>(g_backBufferWidth - 1), static_cast<SHORT>(g_backBufferHeight - 1) };

    WriteConsoleOutputA(hBuf, g_backBuffer, bufSize, bufCoord, &writeRegion);
}