#ifndef SPACE_INVADERS_CONSOLE_H
#define SPACE_INVADERS_CONSOLE_H

#include <windows.h>

namespace console {

// Режимы шрифта консоли
enum FontMode {
    FONT_MODE_MENU = 0,  // Крупный шрифт для меню
    FONT_MODE_GAME = 1   // Мелкий шрифт для игры
};

// Инициализация консоли: создает новый буфер, настраивает шрифт, размер окна, полноэкранный режим
// Возвращает true при успехе
[[nodiscard]] bool InitializeConsole(int cols, int rows);

// Смена шрифта консоли на лету для указанного буфера С ресайзом окна.
// Возвращает true при успехе. Обновляет *outCols и *outRows новым размером окна в символах.
bool SetConsoleFontMode(HANDLE hBuffer, FontMode mode, int* outCols, int* outRows);

// Только смена шрифта БЕЗ ресайза окна/буфера (для вторичного буфера двойной буферизации).
bool SetConsoleFontOnly(HANDLE hBuffer, FontMode mode);

} // namespace console

#endif // SPACE_INVADERS_CONSOLE_H