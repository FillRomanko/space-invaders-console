#include "../../Include/render/console.h"
#include <cstdio>

// ============================================================
// Консольная подсистема (Console Subsystem)
// ============================================================
// Отвечает за создание консольного буфера, настройку шрифтов, полноэкранный режим,
// и переключение между режимами шрифта (меню/игра).
//
// Архитектура:
//   InitializeConsole()      -- создание нового консольного буфера, установка шрифта,
//                                размера буфера/окна, полноэкранный режим, скрытие курсора
//   SetConsoleFontMode()     -- смена шрифта С ресайзом буфера/окна (для основного буфера)
//   SetConsoleFontOnly()     -- смена шрифта БЕЗ ресайза (для вторичного буфера)
//   ApplyFontToBuffer()      -- внутренняя: применяет шрифт, меняет буфер/окно на максимум
//
// Два режима шрифта (FontMode):
//   FONT_MODE_GAME (Consolas 5x8 или Terminal 4x8) -- мелкий, для игры (максимум ячеек)
//   FONT_MODE_MENU (Consolas 10x20)                 -- крупный, для меню (читаемо)
//
// Полноэкранный режим:
//   - Создаёт НОВЫЙ буфер (CreateConsoleScreenBuffer)
//   - Убирает декорации окна (WS_CAPTION, WS_THICKFRAME, etc.)
//   - Максимизирует на весь экран (SetWindowPos + SW_MAXIMIZE)
//   - Делает активным (SetConsoleActiveScreenBuffer)
//   - Перенаправляет STDOUT на новый буфер (SetStdHandle)
//
// Важная деталь ресайза буфера:
//   Чтобы изменить размер буфера (увеличить ИЛИ уменьшить), нужно:
//   1. Уменьшить окно до минимума (1x1) через SetConsoleWindowInfo
//   2. Изменить буфер через SetConsoleScreenBufferSize
//   3. Установить окно на новый максимум
//   Иначе SetConsoleScreenBufferSize вернёт ошибку, если новый буфер меньше текущего окна.
// -----------------------------------------------------------------------------

// Внутренняя функция: применяет шрифт к буферу и возвращает новый размер окна.
// hBuffer    -- хэндл консольного буфера
// mode       -- FONT_MODE_MENU (крупный) или FONT_MODE_GAME (мелкий)
// outCols    -- [out] ширина окна в символах после применения
// outRows    -- [out] высота окна в символах после применения
// Возвращает true при успехе.
// Логика:
//   1. Настраивает CONSOLE_FONT_INFOEX под режим (размер + имя шрифта).
//   2. Пытается применить через SetCurrentConsoleFontEx.
//   3. При неудаче — фоллбэк на Consolas с альтернативными размерами.
//   4. Получает максимальный размер окна для текущего шрифта (GetLargestConsoleWindowSize).
//   5. Ресайз буфера: окно -> 1x1 -> буфер = maxWindow -> окно = maxWindow.
//   6. Возвращает размеры через outCols/outRows.
static bool ApplyFontToBuffer(HANDLE hBuffer, console::FontMode mode, int* outCols, int* outRows) {
    CONSOLE_FONT_INFOEX font{};
    font.cbSize = sizeof(font);
    font.nFont = 0;
    font.FontFamily = FF_DONTCARE;
    font.FontWeight = FW_NORMAL;

    if (mode == console::FONT_MODE_MENU) {
        // Меню: крупный шрифт — 10x20 Consolas (читаемо, достаточно места для меню)
        font.dwFontSize.X = 10;
        font.dwFontSize.Y = 20;
        wcscpy_s(font.FaceName, L"Consolas");
    } else {
        // Игра: мелкий шрифт — 4x8 Terminal (максимум игровой области)
        font.dwFontSize.X = 4;
        font.dwFontSize.Y = 8;
        wcscpy_s(font.FaceName, L"Terminal");
    }

    if (!SetCurrentConsoleFontEx(hBuffer, FALSE, &font)) {
        // Фоллбэк: пробуем Consolas для обоих режимов
        if (mode == console::FONT_MODE_MENU) {
            font.dwFontSize.X = 8;
            font.dwFontSize.Y = 16;
        } else {
            font.dwFontSize.X = 5;
            font.dwFontSize.Y = 8;
        }
        wcscpy_s(font.FaceName, L"Consolas");
        if (!SetCurrentConsoleFontEx(hBuffer, FALSE, &font)) {
            return false;
        }
    }

    // После смены шрифта получаем максимальный размер окна
    COORD maxWindow = GetLargestConsoleWindowSize(hBuffer);
    if (maxWindow.X == 0 || maxWindow.Y == 0) {
        return false;
    }

    // ВАЖНО: чтобы изменить размер буфера (увеличить ИЛИ уменьшить),
    // нужно СНАЧАЛА уменьшить окно до минимума (1x1),
    // потом изменить буфер, потом установить окно в новый максимум.
    // Иначе SetConsoleScreenBufferSize вернёт ошибку, если новый буфер меньше текущего окна.
    SMALL_RECT minWindow = { 0, 0, 0, 0 };
    SetConsoleWindowInfo(hBuffer, TRUE, &minWindow);

    // Меняем размер буфера под новый максимум
    COORD newBufferSize = maxWindow;
    if (!SetConsoleScreenBufferSize(hBuffer, newBufferSize)) {
        return false;
    }

    // Устанавливаем окно на максимальный доступный размер
    SMALL_RECT windowRect = { 0, 0, static_cast<SHORT>(maxWindow.X - 1), static_cast<SHORT>(maxWindow.Y - 1) };
    if (!SetConsoleWindowInfo(hBuffer, TRUE, &windowRect)) {
        return false;
    }

    if (outCols) *outCols = maxWindow.X;
    if (outRows) *outRows = maxWindow.Y;
    return true;
}

// -----------------------------------------------------------------------------
// Публичный API
// -----------------------------------------------------------------------------

// Инициализация консоли: создание буфера, шрифт, полноэкранный режим.
// cols, rows -- ЖЕЛАЕМЫЙ размер буфера (обычно PLAY_WIDTH+2, PLAY_HEIGHT+2).
// Возвращает true при успехе.
// Порядок действий:
//   1. CreateConsoleScreenBuffer -> новый буфер (независимый от текущего).
//   2. Подбор шрифта: пробует Terminal 4x8, Consolas 5x8, 6x10, 6x12 (цель — 150+ строк).
//   3. SetConsoleScreenBufferSize под желаемый cols/rows.
//   4. Ограничивает окно максимально возможным для шрифта (GetLargestConsoleWindowSize).
//   5. SetConsoleWindowInfo устанавливает размер окна.
//   6. SetConsoleActiveScreenBuffer делает буфер активным.
//   7. SetStdHandle(STD_OUTPUT_HANDLE) перенаправляет stdout.
//   8. Полноэкранный режим: убирает декорации окна, SetWindowPos на весь экран, SW_MAXIMIZE.
//   9. Скрывает курсор на новом буфере (и на старом stdout на случай).
//  10. Агрессивный фокус: SetForegroundWindow, SetFocus, AttachThreadInput trick.
bool console::InitializeConsole(int cols, int rows) {
    if (cols <= 0 || rows <= 0) {
        return false;
    }

    // Создаём новый консольный экранный буфер
    HANDLE hNewBuffer = CreateConsoleScreenBuffer(
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        CONSOLE_TEXTMODE_BUFFER,
        nullptr
    );

    if (hNewBuffer == INVALID_HANDLE_VALUE) {
        return false;
    }

    // Подбираем мелкие шрифты для максимума строк (цель: 150+ строк)
    // Пробуем: 4x8, затем 5x8, затем 6x12
    CONSOLE_FONT_INFOEX font;
    font.cbSize = sizeof(font);
    font.nFont = 0;
    font.FontFamily = FF_DONTCARE;
    font.FontWeight = FW_NORMAL;

    bool fontSet = false;
    constexpr struct { short w, h; const wchar_t* name; } fonts[] = {
        {4, 8, L"Terminal"},      // Растровый шрифт, самый маленький
        {5, 8, L"Consolas"},      // Маленький Consolas
        {6, 10, L"Consolas"},     // Средний Consolas
        {6, 12, L"Consolas"},     // Оригинальный
    };

    for (auto i : fonts) {
        font.dwFontSize.X = i.w;
        font.dwFontSize.Y = i.h;
        wcscpy_s(font.FaceName, i.name);
        if (SetCurrentConsoleFontEx(hNewBuffer, FALSE, &font)) {
            fontSet = true;
            break;
        }
    }

    if (!fontSet) {
        // Фоллбэк
        font.dwFontSize.X = 6;
        font.dwFontSize.Y = 12;
        wcscpy_s(font.FaceName, L"Consolas");
        SetCurrentConsoleFontEx(hNewBuffer, FALSE, &font);
    }

    // Устанавливаем размер буфера по запросу (или максимум доступный)
    COORD bufferSize = { static_cast<SHORT>(cols), static_cast<SHORT>(rows) };
    if (!SetConsoleScreenBufferSize(hNewBuffer, bufferSize)) {
        CloseHandle(hNewBuffer);
        return false;
    }

    // Проверяем максимальный размер окна с текущим шрифтом
    COORD maxWindow = GetLargestConsoleWindowSize(hNewBuffer);
    int winCols = cols;
    int winRows = rows;
    if (winCols > maxWindow.X) winCols = maxWindow.X;
    if (winRows > maxWindow.Y) winRows = maxWindow.Y;

    // Устанавливаем размер окна
    SMALL_RECT windowRect = { 0, 0, static_cast<SHORT>(winCols - 1), static_cast<SHORT>(winRows - 1) };
    if (!SetConsoleWindowInfo(hNewBuffer, TRUE, &windowRect)) {
        CloseHandle(hNewBuffer);
        return false;
    }

    // Делаем буфер активным
    if (!SetConsoleActiveScreenBuffer(hNewBuffer)) {
        CloseHandle(hNewBuffer);
        return false;
    }

    // Также устанавливаем как стандартный хэндл вывода
    SetStdHandle(STD_OUTPUT_HANDLE, hNewBuffer);

    // Разворачиваем окно на весь экран
    HWND hwnd = GetConsoleWindow();
    if (hwnd) {
        // Убираем декорации окна для настоящего полноэкранного режима
        LONG style = GetWindowLong(hwnd, GWL_STYLE);
        style &= ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_BORDER);
        SetWindowLong(hwnd, GWL_STYLE, style);

        // Получаем размер экрана
        int screenW = GetSystemMetrics(SM_CXSCREEN);
        int screenH = GetSystemMetrics(SM_CYSCREEN);

        // Растягиваем окно на весь экран
        SetWindowPos(hwnd, HWND_TOP, 0, 0, screenW, screenH, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        ShowWindow(hwnd, SW_MAXIMIZE);

        // Принудительно фокусируем
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
    }

    // Скрываем курсор на новом буфере
    CONSOLE_CURSOR_INFO cursorInfo = { 1, FALSE };
    SetConsoleCursorInfo(hNewBuffer, &cursorInfo);

    // Также скрываем курсор на исходном stdout буфере (на случай, если он отличается)
    HANDLE hOrigOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOrigOut != hNewBuffer && hOrigOut != INVALID_HANDLE_VALUE) {
        SetConsoleCursorInfo(hOrigOut, &cursorInfo);
    }

    // Принудительно фокусируем ещё агрессивнее (переиспользуем hwnd)
    if (hwnd) {
        // Выводим на передний план и активируем
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
        SetActiveWindow(hwnd);
        // Также пробуем трюк с AttachThreadInput для фокуса
        DWORD foreThread = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
        DWORD currThread = GetCurrentThreadId();
        if (foreThread != currThread) {
            AttachThreadInput(currThread, foreThread, TRUE);
            SetForegroundWindow(hwnd);
            SetFocus(hwnd);
            AttachThreadInput(currThread, foreThread, FALSE);
        }
    }

    return true;
}

// Смена режима шрифта С ресайзом буфера и окна.
// Используется для ОСНОВНОГО буфера при переключении меню <-> игра.
// hBuffer  -- хэндл буфера (обычно hConsole)
// mode     -- FONT_MODE_MENU или FONT_MODE_GAME
// outCols  -- [out] новая ширина окна в символах
// outRows  -- [out] новая высота окна в символах
// Возвращает true при успехе.
// Делегирует в ApplyFontToBuffer (полный цикл: шрифт -> maxWindow -> ресайз буфера/окна).
bool console::SetConsoleFontMode(HANDLE hBuffer, FontMode mode, int* outCols, int* outRows) {
    return ApplyFontToBuffer(hBuffer, mode, outCols, outRows);
}

// Только смена шрифта БЕЗ ресайза окна/буфера (для ВТОРИЧНОГО буфера двойной буферизации).
// hBuffer -- хэндл буфера (hBuffer[1] в двойной буферизации)
// mode    -- FONT_MODE_MENU или FONT_MODE_GAME
// Возвращает true при успехе.
// Логика та же, что в ApplyFontToBuffer, но БЕЗ GetLargestConsoleWindowSize
// и БЕЗ изменения размера буфера/окна. Только SetCurrentConsoleFontEx.
// Используется в renderer_update_font() для синхронизации шрифта на втором буфере.
bool console::SetConsoleFontOnly(HANDLE hBuffer, FontMode mode) {
    CONSOLE_FONT_INFOEX font{};
    font.cbSize = sizeof(font);
    font.nFont = 0;
    font.FontFamily = FF_DONTCARE;
    font.FontWeight = FW_NORMAL;

    if (mode == FONT_MODE_MENU) {
        font.dwFontSize.X = 10;
        font.dwFontSize.Y = 20;
        wcscpy_s(font.FaceName, L"Consolas");
    } else {
        font.dwFontSize.X = 4;
        font.dwFontSize.Y = 8;
        wcscpy_s(font.FaceName, L"Terminal");
    }

    if (!SetCurrentConsoleFontEx(hBuffer, FALSE, &font)) {
        // Фоллбэк: Consolas
        if (mode == FONT_MODE_MENU) {
            font.dwFontSize.X = 8;
            font.dwFontSize.Y = 16;
        } else {
            font.dwFontSize.X = 5;
            font.dwFontSize.Y = 8;
        }
        wcscpy_s(font.FaceName, L"Consolas");
        if (!SetCurrentConsoleFontEx(hBuffer, FALSE, &font)) {
            return false;
        }
    }
    return true;
}