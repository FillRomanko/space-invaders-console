#include "data/save_system.h"
#include "core/types.h"
#include <windows.h>
#include <cstring>
#include <cstdio>
#include <cctype>

// ============================================================
// Система сохранений (Save System)
// ============================================================
// Отвечает за автосохранение, ручное сохранение, загрузку, список и удаление сейвов.
// Формат: бинарные файлы save_YYYYMMDDHHMMSS_playername.dat в рабочей директории.
// Каждый файл = одна структура SaveSlot (все состояние GameState + метаданные).
//
// Архитектура:
//   saves_init()              -- заглушка (файлы создаются автоматически)
//   saves_autosave()          -- автосейв каждую секунду: новый файл, удаление старого
//   saves_delete_autosave()   -- удаление автосева при Game Over
//   saves_save_new()          -- ручное сохранение (не трогает автосейв)
//   saves_save_slot()         -- совместимость: делегирует в saves_save_new
//   saves_load_file()         -- загрузка по имени файла (расшифровка, проверки, восстановление)
//   saves_load_slot()         -- устарело (возвращает false)
//   saves_get_list()          -- список сохранений текущего игрока (сортировка по времени)
//   saves_delete_by_index()   -- удаление по индексу в отсортированном списке
//   saves_load_by_index()     -- загрузка по индексу (для меню)
//   saves_delete_slot()       -- совместимость: делегирует в saves_delete_by_index
//
// Шифрование: XOR с ключом SAVE_KEY + позиционная соль (i*7+13).
//   saves_encrypt/decrypt — симметричны (XOR).
// Целостность: чексумма (custom hash: sum = sum*31 ^ byte, seed=0x12345678).
//   Проверяется при загрузке и листинге.
// Валидация: magic (SAVE_MAGIC), checksum, player_name == app->playerName.
// Имена файлов: save_YYYYMMDDHHMMSS_sanitizedname.dat (санетайз: alnum/_- -> _, остальное -> _).
//
// Автосейв: один файл на игрока. При новом автосейве старый удаляется.
//   app->autosaveFilename хранит имя текущего файла.
//   Удаляется при Game Over (saves_delete_autosave) или перезаписывается.
// -----------------------------------------------------------------------------

// Ключи шифрования (XOR + позиционная соль)
const char SAVE_KEY[] = "SPACE_INVADERS_SAVE_KEY_2024";
const char LEADERBOARD_KEY[] = "SPACE_INVADERS_LB_KEY_2024";
static constexpr size_t TIMESTAMP_BUF_SIZE = 32;
static constexpr size_t NAME_BUF_SIZE      = 32;
static constexpr size_t FILENAME_BUF_SIZE  = 260;

// XOR шифрование/дешифрование с позиционной солью.
// data     -- буфер данных (in-place)
// size     -- размер в байтах
// key      -- ключ шифрования
// key_len  -- длина ключа
// Алгоритм: byte[i] ^= key[i % key_len] ^ (i*7 + 13).
// Дешифрование идентично (XOR обратим).
void saves_encrypt(void* data, size_t size, const char* key, size_t key_len) {
    auto bytes = static_cast<uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        bytes[i] ^= key[i % key_len] ^ static_cast<uint8_t>(i * 7 + 13);
    }
}

void saves_decrypt(void* data, size_t size, const char* key, size_t key_len) {
    // XOR дешифрование идентично шифрованию (XOR обратим).
    saves_encrypt(data, size, key, key_len);
}

// Вычисление чексуммы для проверки целостности.
// data -- буфер данных
// size -- размер в байтах
// Возвращает uint32_t checksum.
// Алгоритм: seed = 0x12345678; для каждого байта: sum = sum * 31 ^ byte.
// Используется для SaveSlot (проверяется при загрузке/листинге).
uint32_t saves_checksum(const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    uint32_t sum = 0x12345678;
    for (size_t i = 0; i < size; ++i) {
        sum = (sum * 31) ^ bytes[i];
    }
    return sum;
}

// Получение текущего времени как uint64_t (FILETIME).
// Возвращает 64-битный timestamp: (HighDateTime << 32) | LowDateTime.
// Используется для имен файлов и сортировки.
uint64_t saves_get_timestamp() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | static_cast<uint64_t>(ft.dwLowDateTime);
}

// -----------------------------------------------------------------------------
// Helpers: Filename & Timestamp
// -----------------------------------------------------------------------------

// Форматирует FILETIME timestamp в строку "YYYYMMDDHHMMSS" для имени файла.
// timestamp -- uint64_t от saves_get_timestamp()
// out_buf   -- выходной буфер ( минимум TIMESTAMP_BUF_SIZE = 32 байта)
// Формат: %04d%02d%02d%02d%02d%02d (Year, Month, Day, Hour, Min, Sec).
static void format_timestamp_for_filename(uint64_t timestamp, char* out_buf) {
    FILETIME ft;
    ft.dwLowDateTime = static_cast<DWORD>(timestamp & 0xFFFFFFFF);
    ft.dwHighDateTime = static_cast<DWORD>(timestamp >> 32);

    SYSTEMTIME st;
    FileTimeToSystemTime(&ft, &st);

    snprintf(out_buf, TIMESTAMP_BUF_SIZE, "%04d%02d%02d%02d%02d%02d",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

// Санитизация имени игрока для безопасного использования в имени файла.
// input  -- исходное имя (app->playerName)
// output -- выходной буфер ( минимум NAME_BUF_SIZE = 32 байта)
// Правила: разрешены a-z, A-Z, 0-9, '_', '-'. Остальное заменяется на '_'.
// Обрезает до NAME_BUF_SIZE-1 символов.
static void sanitize_filename(const char* input, char* output) {
    size_t j = 0;
    for (size_t i = 0; input[i] && j < NAME_BUF_SIZE - 1; ++i) {
        char c = input[i];
        // Разрешаем только al num, underscore, hyphen
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            output[j++] = c;
        } else {
            output[j++] = '_';
        }
    }
    output[j] = '\0';
}

// Формирует имя файла сохранения: save_YYYYMMDDHHMMSS_sanitizedname.dat
// app       -- AppState (playerName)
// timestamp -- uint64_t времени сохранения
// out_buf   -- выходной буфер ( минимум FILENAME_BUF_SIZE = 260 байт)
// Вызывает format_timestamp_for_filename + sanitize_filename.
// Паттерн: "save_%s_%s.dat" (timestamp, safe_name).
static void make_autosave_filename(const AppState* app, uint64_t timestamp, char* out_buf) {
    char timestamp_str[32];
    format_timestamp_for_filename(timestamp, timestamp_str);

    char safe_name[MAX_NAME_LEN];
    sanitize_filename(app->playerName, safe_name);

    snprintf(out_buf, FILENAME_BUF_SIZE, "save_%s_%s.dat", timestamp_str, safe_name);
}

// -----------------------------------------------------------------------------
// Helpers: SaveSlot Preparation & I/O
// -----------------------------------------------------------------------------

// Подготавливает SaveSlot из текущего GameState для сохранения.
// app       -- AppState (game + playerName)
// save      -- выходная структура SaveSlot (заполняется)
// timestamp -- uint64_t времени сохранения
// Действия:
//   1. Обнуляет структуру, устанавливает magic=SAVE_MAGIC, version=1, timestamp.
//   2. Копирует: player_name, mode, player (полностью).
//   3. Копирует игровые параметры: spawn_timer/interval, game_time_ticks, base_hp/max_hp, enemy_count.
//   4. Копирует массивы: enemies[], bullets_up/ur/ul (только активные, сжато), powerups[].
//   5. Вычисляет checksum (offsetof до поля checksum).
//   6. Шифрует всю структуру saves_encrypt(SAVE_KEY).
static void prepare_save_slot(AppState* app, SaveSlot* save, uint64_t timestamp) {
    GameState* gs = &app->game;
    std::memset(save, 0, sizeof(SaveSlot));
    save->magic = SAVE_MAGIC;
    save->version = 1;
    save->timestamp = timestamp;
    strncpy_s(save->player_name, app->playerName, MAX_NAME_LEN);
    save->mode = gs->mode;
    save->player = gs->player;
    save->enemy_spawn_timer = gs->enemy_spawn_timer;
    save->enemy_spawn_interval = gs->enemy_spawn_interval;
    save->game_time_ticks = gs->game_time_ticks;
    save->base_hp = gs->base_hp;
    save->base_max_hp = gs->base_max_hp;
    save->enemy_count = gs->enemy_count;

    // Копируем врагов
    for (int i = 0; i < gs->enemy_count && i < MAX_ENEMIES; ++i) {
        save->enemies[i] = gs->enemies[i];
    }

    // Копируем пули (все три типа)
    int up_idx = 0, ur_idx = 0, ul_idx = 0;
    for (int i = 0; i < 48 && up_idx < 48; ++i) {
        if (gs->bullets_up[i].active) {
            save->bullets_up[up_idx++] = gs->bullets_up[i];
        }
    }
    save->bullet_up_count = static_cast<uint8_t>(up_idx);

    for (int i = 0; i < 32 && ur_idx < 32; ++i) {
        if (gs->bullets_ur[i].active) {
            save->bullets_ur[ur_idx++] = gs->bullets_ur[i];
        }
    }
    save->bullet_ur_count = static_cast<uint8_t>(ur_idx);

    for (int i = 0; i < 32 && ul_idx < 32; ++i) {
        if (gs->bullets_ul[i].active) {
            save->bullets_ul[ul_idx++] = gs->bullets_ul[i];
        }
    }
    save->bullet_ul_count = static_cast<uint8_t>(ul_idx);

    // Копируем усиления
    save->powerup_count = gs->powerup_count;
    for (int i = 0; i < gs->powerup_count && i < MAX_POWERUPS; ++i) {
        save->powerups[i] = gs->powerups[i];
    }

    // Вычисляем чексумму (до шифрования)
    size_t dataSize = offsetof(SaveSlot, checksum);
    save->checksum = saves_checksum(save, dataSize);

    // Шифруем
    saves_encrypt(save, sizeof(SaveSlot), SAVE_KEY, sizeof(SAVE_KEY) - 1);
}

// Записывает зашифрованный SaveSlot в файл (CreateFile + WriteFile).
// filename -- полный путь/имя файла
// save     -- указатель на уже подготовленный и зашифрованный SaveSlot
// Возвращает true при успехе (written == sizeof(SaveSlot)).
// Флаги: CREATE_ALWAYS (перезаписывает), FILE_ATTRIBUTE_NORMAL.
static bool write_save_file(const char* filename, const SaveSlot* save) {
    HANDLE hFile = CreateFileA(filename,
        GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (hFile == INVALID_HANDLE_VALUE) return false;

    DWORD written;
    BOOL result = WriteFile(hFile, save, sizeof(SaveSlot), &written, nullptr);
    CloseHandle(hFile);

    return result && written == sizeof(SaveSlot);
}

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

// Инициализация системы сохранений.
// app -- AppState (не используется)
// Возвращает true (всегда успешно — файлы создаются при первом сохранении).
bool saves_init(AppState* /*app*/) {
    // Файлы создаются автоматически при первом сохранении
    return true;
}

// Автосохранение (вызывается каждую секунду в game_tick + при паузе).
// app -- AppState
// Логика:
//   1. timestamp = saves_get_timestamp().
//   2. Имя файла: make_autosave_filename() -> save_YYYYMMDDHHMMSS_name.dat.
//   3. prepare_save_slot() -> заполнение + шифрование.
//   4. write_save_file() -> запись нового файла.
//   5. Удаляет СТАРЫЙ файл автосохранения (app->autosaveFilename), если был.
//   6. Обновляет app->autosaveFilename = новое имя.
// Гарантирует: только один файл автосохранения на игрока.
void saves_autosave(AppState* app) {
    uint64_t timestamp = saves_get_timestamp();
    char new_filename[MAX_PATH_LEN];
    make_autosave_filename(app, timestamp, new_filename);

    // Подготавливаем данные сохранения
    SaveSlot save{};
    prepare_save_slot(app, &save, timestamp);

    // Записываем новый файл
    if (!write_save_file(new_filename, &save)) {
        return; // Не удалось записать
    }

    // Удаляем старый файл автосохранения (если есть)
    if (app->autosaveFilename[0] != '\0') {
        DeleteFileA(app->autosaveFilename);
    }

    // Обновляем имя текущего файла автосохранения
    strncpy_s(app->autosaveFilename, new_filename, MAX_PATH_LEN);
}

// Удаление файла автосохранения (при Game Over / смерти игрока).
// app -- AppState
// Если app->autosaveFilename не пуст: DeleteFileA() + обнуляет строку.
// Вызывается в main.cpp при переходе в MENU_GAME_OVER, чтобы не загрузить "мёртвую" игру.
void saves_delete_autosave(AppState* app) {
    if (app->autosaveFilename[0] != '\0') {
        DeleteFileA(app->autosaveFilename);
        app->autosaveFilename[0] = '\0';
    }
}

// Ручное сохранение (создаёт НОВЫЙ файл, НЕ трогает автосохранение).
// app -- AppState
// Логика как в автосейве, но:
//   - Не удаляет старый автосейв (app->autosaveFilename не меняется).
//   - Создаёт отдельный файл с текущим timestamp.
//   - Возвращает bool (успех записи).
// Используется для ручного "Save Game" (пока нет в меню, но API есть).
bool saves_save_new(AppState* app) {
    uint64_t timestamp = saves_get_timestamp();
    char filename[MAX_PATH_LEN];
    make_autosave_filename(app, timestamp, filename);

    SaveSlot save{};
    prepare_save_slot(app, &save, timestamp);

    return write_save_file(filename, &save);
}

// Совместимость со старым API слотов: делегирует в saves_save_new().
// app  -- AppState
// slot -- игнорируется (слоты больше не используются, файловая система вместо слотов).
// Возвращает результат saves_save_new().
bool saves_save_slot(AppState* app, int /*slot*/) {
    return saves_save_new(app);
}

// Загрузка сохранения по имени файла (основная функция загрузки).
// app      -- AppState
// filename -- имя файла (save_*.dat)
// Возвращает true при успехе.
// Логика:
//   1. CreateFile + ReadFile (sizeof(SaveSlot)).
//   2. saves_decrypt(SAVE_KEY).
//   3. Валидация: magic == SAVE_MAGIC, checksum верный, player_name == app->playerName.
//   4. Восстанавливает GameState: mode, player, spawn_*, game_time_ticks, base_hp/max_hp, enemy_count, enemies[].
//   5. Восстанавливает пули: обнуляет массивы, копирует активные (bullet_up/ur/ul_count).
//   6. Восстанавливает усиления: powerup_count, powerups[].
//   7. Флаги: show_save_preview=1, paused=0, game_over=0, in_menu=0.
//   8. menuState = MENU_PLAY_NORMAL (переключится в game_start).
//   9. app->autosaveFilename = filename (загруженный файл становится "автосейвом" для продолжения).
// При ошибке на любом этапе — false, состояние не меняется.
bool saves_load_file(AppState* app, const char* filename) {
    HANDLE hFile = CreateFileA(filename,
        GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (hFile == INVALID_HANDLE_VALUE) return false;

    SaveSlot save{};
    DWORD read;
    BOOL result = ReadFile(hFile, &save, sizeof(SaveSlot), &read, nullptr);
    CloseHandle(hFile);

    if (!result || read != sizeof(SaveSlot)) return false;

    // Расшифровываем
    saves_decrypt(&save, sizeof(SaveSlot), SAVE_KEY, sizeof(SAVE_KEY) - 1);

    // Проверяем магию
    if (save.magic != SAVE_MAGIC) return false;

    // Проверяем чексумму
    size_t dataSize = offsetof(SaveSlot, checksum);
    uint32_t calcChecksum = saves_checksum(&save, dataSize);
    if (calcChecksum != save.checksum) return false;

    // Проверяем имя игрока
    if (strcmp(save.player_name, app->playerName) != 0) return false;

    // Восстанавливаем состояние игры
    GameState* gs = &app->game;
    gs->mode = save.mode;
    gs->player = save.player;
    gs->enemy_spawn_timer = save.enemy_spawn_timer;
    gs->enemy_spawn_interval = save.enemy_spawn_interval;
    gs->game_time_ticks = save.game_time_ticks;
    gs->base_hp = save.base_hp;
    gs->base_max_hp = save.base_max_hp;
    gs->enemy_count = save.enemy_count;

    for (int i = 0; i < save.enemy_count && i < MAX_ENEMIES; ++i) {
        gs->enemies[i] = save.enemies[i];
    }

    // Восстанавливаем пули
    memset(gs->bullets_up, 0, sizeof(gs->bullets_up));
    memset(gs->bullets_ur, 0, sizeof(gs->bullets_ur));
    memset(gs->bullets_ul, 0, sizeof(gs->bullets_ul));

    for (int i = 0; i < save.bullet_up_count && i < 48; ++i) {
        gs->bullets_up[i] = save.bullets_up[i];
    }
    gs->bullet_up_count = save.bullet_up_count;

    for (int i = 0; i < save.bullet_ur_count && i < 32; ++i) {
        gs->bullets_ur[i] = save.bullets_ur[i];
    }
    gs->bullet_ur_count = save.bullet_ur_count;

    for (int i = 0; i < save.bullet_ul_count && i < 32; ++i) {
        gs->bullets_ul[i] = save.bullets_ul[i];
    }
    gs->bullet_ul_count = save.bullet_ul_count;

    // Восстанавливаем усиления
    gs->powerup_count = save.powerup_count;
    for (int i = 0; i < save.powerup_count && i < MAX_POWERUPS; ++i) {
        gs->powerups[i] = save.powerups[i];
    }

    // Устанавливаем флаг превью
    gs->show_save_preview = 1;
    gs->paused = 0;
    gs->game_over = 0;
    gs->in_menu = 0;

    app->menuState = MENU_PLAY_NORMAL; // Будет переключено в game_start
    app->game = *gs;

    // Обновляем имя файла автосохранения на загруженный
    strncpy_s(app->autosaveFilename, filename, MAX_PATH_LEN);

    return true;
}

// Устаревшая загрузка из слота (слоты заменены файловой системой).
// app  -- AppState (unused)
// slot -- номер слота (unused)
// Всегда возвращает false.
bool saves_load_slot(const AppState* app, int slot) {
    // Переход на новую систему - слоты больше не используются
    (void)app;
    (void)slot;
    return false;
}

// -----------------------------------------------------------------------------
// Listing & Indexing Helpers
// -----------------------------------------------------------------------------

// Структура для временного хранения при перечислении файлов (только имя + timestamp).
// Используется в saves_get_list, saves_delete_by_index, saves_load_by_index
// чтобы не читать полные SaveSlot до сортировки.
struct SaveFileInfo {
    char filename[MAX_PATH_LEN];
    uint64_t timestamp;
};

// Компаратор для qsort: сортировка по timestamp (новые сверху).
// a, b -- указатели на SaveFileInfo
// Возвращает: 1 если b новее, -1 если a новее, 0 если равно.
static int compare_save_files(const void* a, const void* b) {
    const auto* fa = static_cast<const SaveFileInfo*>(a);
    const auto* fb = static_cast<const SaveFileInfo*>(b);
    if (fb->timestamp > fa->timestamp) return 1;
    if (fa->timestamp > fb->timestamp) return -1;
    return 0;
}

// Читает, расшифровывает и валидирует файл сохранения.
// filename     -- имя файла
// player_name  -- имя игрока для проверки (app->playerName)
// out_save     -- выход: если не nullptr, копирует расшифрованный SaveSlot
// Возвращает true если файл прошёл все проверки.
// Проверки:
//   1. ReadFile(sizeof(SaveSlot)).
//   2. saves_decrypt(SAVE_KEY).
//   3. magic == SAVE_MAGIC.
//   4. checksum верный.
//   5. save.player_name == player_name.
// Используется в saves_get_list, saves_delete_by_index, saves_load_by_index
// для фильтрации и предварительной валидации перед полной загрузкой.
static bool read_and_validate_save(const char* filename, const char* player_name, SaveSlot* out_save) {
    HANDLE hFile = CreateFileA(filename,
        GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (hFile == INVALID_HANDLE_VALUE) return false;

    SaveSlot save{};
    DWORD read;
    BOOL result = ReadFile(hFile, &save, sizeof(SaveSlot), &read, nullptr);
    CloseHandle(hFile);

    if (!result || read != sizeof(SaveSlot)) return false;

    // Расшифровываем для проверки
    saves_decrypt(&save, sizeof(SaveSlot), SAVE_KEY, sizeof(SAVE_KEY) - 1);

    if (save.magic != SAVE_MAGIC) return false;

    // Проверяем чексумму
    size_t dataSize = offsetof(SaveSlot, checksum);
    if (saves_checksum(&save, dataSize) != save.checksum) return false;

    // Проверяем имя игрока
    if (strcmp(save.player_name, player_name) != 0) return false;

    // я хз как убрать предупреждение
    if (out_save) *out_save = save;
    return true;
}

// Получение списка сохранений текущего игрока (для меню SAVES).
// app        -- AppState (playerName для фильтрации)
// out_saves  -- выходной массив SaveSlot (заполняется полными данными)
// max_saves  -- максимум элементов в out_saves
// Возвращает количество найденных сохранений (<= max_saves).
// Алгоритм (двухпроходный для эффективности):
//   1. FindFirstFile/FindNextFile "save_*.dat".
//   2. Для каждого: read_and_validate_save() (чтение + расшифровка + проверки).
//      Сохраняет в SaveFileInfo[]: filename + timestamp (мало памяти).
//   3. qsort по timestamp (новые сверху).
//   4. Для первых max_saves: читает файлы ЗАНОВО (read_and_validate_save)
//      и копирует полные SaveSlot в out_saves.
// Двухпроходный подход: первый проход — быстрая фильтрация/сортировка только по метаданным,
// второй — чтение полных данных только для отображаемых элементов.
int saves_get_list(const AppState* app, SaveSlot* out_saves, int max_saves) {
    // Ищем все файлы save_*.dat
    WIN32_FIND_DATAA findData;
    HANDLE hFind = FindFirstFileA("save_*.dat", &findData);

    if (hFind == INVALID_HANDLE_VALUE) return 0;

    SaveFileInfo files[1024]; // Только имя файла + timestamp - мало памяти
    int file_count = 0;

    do {
        // Пропускаем директории
        if (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;

        // Проверяем префикс save_
        if (strncmp(findData.cFileName, "save_", 5) != 0) continue;

        // Читаем и валидируем
        SaveSlot save{};
        if (!read_and_validate_save(findData.cFileName, app->playerName, &save)) continue;

        // Добавляем в список
        strncpy_s(files[file_count].filename, findData.cFileName, MAX_PATH_LEN);
        files[file_count].timestamp = save.timestamp;
        file_count++;
    } while (FindNextFileA(hFind, &findData) && file_count < 1024);

    FindClose(hFind);

    // Сортируем по времени (новые сверху)
    qsort(files, file_count, sizeof(SaveFileInfo), compare_save_files);

    // Копируем в выходной массив (читаем файлы заново для получения полных данных)
    int count = (file_count < max_saves) ? file_count : max_saves;
    for (int i = 0; i < count; ++i) {
        SaveSlot save{};
        if (read_and_validate_save(files[i].filename, app->playerName, &save)) {
            out_saves[i] = save;
        }
    }

    return count;
}

// Удаление сохранения по индексу в отсортированном списке (для меню: DEL).
// app   -- AppState (playerName, autosaveFilename)
// index -- индекс в списке, отсортированном по времени (новые сверху, 0 = новое)
// Возвращает true при успехе.
// Алгоритм:
//   1. Аналогично saves_get_list: собирает SaveFileInfo[] из save_*.dat с валидацией.
//   2. qsort по timestamp (новые сверху).
//   3. Проверка границ index.
//   4. Если удаляемый файл == app->autosaveFilename -> обнуляет autosaveFilename.
//   5. DeleteFileA(filename).
bool saves_delete_by_index(AppState* app, int index) {
    // Получаем список файлов
    WIN32_FIND_DATAA findData;
    HANDLE hFind = FindFirstFileA("save_*.dat", &findData);

    if (hFind == INVALID_HANDLE_VALUE) return false;

    SaveFileInfo files[1024];
    int file_count = 0;

    do {
        if (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (strncmp(findData.cFileName, "save_", 5) != 0) continue;

        // Читаем и валидируем
        SaveSlot save{};
        if (!read_and_validate_save(findData.cFileName, app->playerName, &save)) continue;

        strncpy_s(files[file_count].filename, findData.cFileName, MAX_PATH_LEN);
        files[file_count].timestamp = save.timestamp;
        file_count++;
    } while (FindNextFileA(hFind, &findData) && file_count < 1024);

    FindClose(hFind);

    if (file_count == 0 || index < 0 || index >= file_count) return false;

    // Сортируем
    qsort(files, file_count, sizeof(SaveFileInfo), compare_save_files);

    // Если удаляем текущий файл автосохранения, очищаем autosaveFilename
    if (strcmp(files[index].filename, app->autosaveFilename) == 0) {
        app->autosaveFilename[0] = '\0';
    }

    // Удаляем файл
    return DeleteFileA(files[index].filename);
}

// Загрузка сохранения по индексу в отсортированном списке (ENTER в меню SAVES).
// app   -- AppState
// index -- индекс в списке (новые сверху)
// Возвращает true при успехе.
// Алгоритм:
//   1. Собирает SaveFileInfo[] из save_*.dat с валидацией (как в delete).
//   2. qsort по timestamp (новые сверху).
//   3. Проверка границ index.
//   4. Делегирует в saves_load_file(files[index].filename) — полная загрузка с восстановлением состояния.
bool saves_load_by_index(AppState* app, int index) {
    // Получаем список файлов
    WIN32_FIND_DATAA findData;
    HANDLE hFind = FindFirstFileA("save_*.dat", &findData);

    if (hFind == INVALID_HANDLE_VALUE) return false;

    SaveFileInfo files[1024];
    int file_count = 0;

    do {
        if (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (strncmp(findData.cFileName, "save_", 5) != 0) continue;

        // Читаем и валидируем
        SaveSlot save{};
        if (!read_and_validate_save(findData.cFileName, app->playerName, &save)) continue;

        strncpy_s(files[file_count].filename, findData.cFileName, MAX_PATH_LEN);
        files[file_count].timestamp = save.timestamp;
        file_count++;
    } while (FindNextFileA(hFind, &findData) && file_count < 1024);

    FindClose(hFind);

    if (file_count == 0 || index < 0 || index >= file_count) return false;

    // Сортируем
    qsort(files, file_count, sizeof(SaveFileInfo), compare_save_files);

    // Загружаем файл
    return saves_load_file(app, files[index].filename);
}

// Совместимость со старым API слотов: делегирует в saves_delete_by_index().
// app  -- AppState
// slot -- индекс (теперь = индекс в отсортированном списке)
// Возвращает результат saves_delete_by_index().
bool saves_delete_slot(AppState* app, int slot) {
    return saves_delete_by_index(app, slot);
}