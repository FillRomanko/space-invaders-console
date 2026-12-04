#ifndef SPACE_INVADERS_AUDIO_H
#define SPACE_INVADERS_AUDIO_H

#include "../../Include/core/types.h"

// ============================================================
// Аудио подсистема
// ============================================================
// Использует Windows Multimedia API (winmm.lib) для воспроизведения
// музыки через PlaySound() для WAV файлов.
// Музыка играет циклически в фоновом режиме.

// Идентификаторы музыкальных треков
enum MusicId : uint8_t {
    MUS_NONE = 0,       // музыка выключена
    MUS_MENU_1,         // меню: трек 1
    MUS_MENU_2,         // меню: трек 2
    MUS_MENU_3,         // меню: трек 3
    MUS_GAME_1,         // игра: трек 1
    MUS_GAME_2,         // игра: трек 2
    MUS_GAME_3,         // игра: трек 3
    MUS_COUNT           // всего треков
};

// Инициализация аудио подсистемы.
// Вызывается один раз при старте приложения.
// Возвращает true при успехе, false при ошибке.
bool audio_init(AppState* app);

// Запуск музыкального трека в цикле.
// id — идентификатор трека из enum MusicId.
// Предыдущий трек (если играл) останавливается.
// Музыка играет до вызова audio_stop_music() или смены трека.
void audio_play_music(AppState* app, MusicId id);

// Остановка текущей музыки.
void audio_stop_music(AppState* app);

// Очистка ресурсов аудио подсистемы.
// Останавливает музыку, освобождает ресурсы.
// Вызывается при выходе из программы.
void audio_cleanup(AppState* app);

#endif // SPACE_INVADERS_AUDIO_H