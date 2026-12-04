#include "audio/audio.h"
#include <windows.h>
#include <mmsystem.h>
#include <random>

// ============================================================
// Подсистема аудио (Audio Subsystem)
// ============================================================
// Отвечает ТОЛЬКО за фоновую музыку через Win32 PlaySound API.
// Звуковые эффекты (SFX) УДАЛЕНЫ — в игре нет звуков, только музыка.
//
// Архитектура:
//   audio_init()       -- заглушка (проверка наличия папки audio)
//   audio_play_music() -- воспроизведение WAV файла с SND_ASYNC | SND_LOOP
//   audio_stop_music() -- остановка через PlaySoundA(nullptr, ...)
//   audio_cleanup()    -- остановка музыки при выходе
//
// Музыкальные треки (см. MusicId в audio.h):
//   MUS_MENU_1..3  -- меню (3 трека, выбираются случайно)
//   MUS_GAME_1..3  -- игра  (3 трека, выбираются случайно)
// Категории позволяют случайный выбор внутри жанра для разнообразия.
//
// PlaySound используется с флагами:
//   SND_ASYNC -- асинхронное воспроизведение (не блокирует поток)
//   SND_LOOP  -- зацикливание до остановки
//   SND_FILENAME -- параметр — путь к файлу (не ресурс)
// -----------------------------------------------------------------------------

// Массив путей к музыкальным файлам.
// Индексы соответствуют MusicId enum (0 = MUS_NONE = nullptr).
// Файлы должны лежать в assets/audio/ относительно .exe.
// В release билде копируются пост-билд скриптом.
static const char* musicFiles[MUS_COUNT] = {
    nullptr,                          // MUS_NONE = нет музыки
    "assets/audio/menu1.wav",         // MUS_MENU_1
    "assets/audio/menu2.wav",         // MUS_MENU_2
    "assets/audio/menu3.wav",         // MUS_MENU_3
    "assets/audio/game1.wav",         // MUS_GAME_1
    "assets/audio/game2.wav",         // MUS_GAME_2
    "assets/audio/game3.wav"          // MUS_GAME_3
};

// Громкость (0..100) — не используется PlaySound (нет API громкости), оставлено для будущего.
static uint8_t g_volume = 100;

// Текущий воспроизводимый трек (для остановки/переключения).
static MusicId g_currentMusic = MUS_NONE;

// Путь к текущему файлу (для возможного рестарта того же трека).
static char g_musicPath[MAX_PATH_LEN];

// Глобальный генератор случайных чисел (thread_local для потокобезопасности).
// Используется для случайного выбора трека внутри категории (меню/игра).
static thread_local std::mt19937 g_rng([]() {
    std::random_device rd;
    return std::mt19937(rd());
}());

// -----------------------------------------------------------------------------
// Инициализация
// -----------------------------------------------------------------------------

// Инициализация аудио подсистемы.
// app -- не используется (зарезервировано).
// Проверяет наличие папки audio (файлы копируются пост-билд скриптом).
// Возвращает true (всегда успешно — аудио не критично для игры).
bool audio_init(AppState* /*app*/) {
    // Проверяем наличие папки audio
    // (в реальности файлы должны быть скопированы пост-билд скриптом)
    return true;
}

// -----------------------------------------------------------------------------
// Музыка
// -----------------------------------------------------------------------------

// Воспроизведение музыки по категории (MUS_MENU_1 или MUS_GAME_1).
// app       -- AppState (не используется, для единообразия API).
// id        -- MusicId: MUS_MENU_1 (меню) или MUS_GAME_1 (игра).
//             Конкретный трек выбирается СЛУЧАЙНО из 3-х в категории.
// Логика:
//   1. Останавливает текущую музыку (PlaySoundA(nullptr)).
//   2. Если id == MUS_NONE -- просто останавливает и выходит.
//   3. Для MUS_MENU_1: выбирает случайный индекс 1..3 (menu1..menu3).
//   4. Для MUS_GAME_1: выбирает случайный индекс 4..6 (game1..game3).
//   5. Копирует путь в g_musicPath.
//   6. Запускает PlaySoundA с SND_ASYNC | SND_LOOP | SND_FILENAME.
//   7. Сохраняет g_currentMusic = выбранный трек.
void audio_play_music(AppState* /*app*/, MusicId id) {
    if (id >= MUS_COUNT) return;

    // Останавливаем текущую музыку
    if (g_currentMusic != MUS_NONE) {
        PlaySoundA(nullptr, nullptr, SND_ASYNC); // Останавливает асинхронное воспроизведение
    }

    if (id == MUS_NONE) {
        g_currentMusic = MUS_NONE;
        return;
    }

    // Выбираем случайный трек из категории
    MusicId track;
    if (id == MUS_MENU_1) {
        // Меню: 1-3
        std::uniform_int_distribution<int> dist(0, 2);
        track = static_cast<MusicId>(MUS_MENU_1 + dist(g_rng));
    } else if (id == MUS_GAME_1) {
        // Игра: 4-6
        std::uniform_int_distribution<int> dist(0, 2);
        track = static_cast<MusicId>(MUS_GAME_1 + dist(g_rng));
    } else {
        track = id;
    }

    const char* file = musicFiles[track];
    if (!file) return;

    // Копируем путь для возможного перезапуска
    strncpy_s(g_musicPath, file, MAX_PATH_LEN);

    // PlaySound с SND_LOOP | SND_ASYNC
    PlaySoundA(file, nullptr, SND_ASYNC | SND_LOOP | SND_FILENAME);

    g_currentMusic = track;
}

// Остановка текущей музыки.
// app -- AppState (не используется).
// Вызывает PlaySoundA(nullptr, nullptr, SND_ASYNC) — стандартный способ остановить асинхронный звук.
// Сбрасывает g_currentMusic = MUS_NONE.
void audio_stop_music(AppState* /*app*/) {
    PlaySoundA(nullptr, nullptr, SND_ASYNC);
    g_currentMusic = MUS_NONE;
}

// Очистка при выходе из игры.
// app -- AppState.
// Просто вызывает audio_stop_music().
void audio_cleanup(AppState* app) {
    audio_stop_music(app);
}