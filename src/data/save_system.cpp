#include "data/save_system.h"
#include "core/types.h"
#include <windows.h>
#include <cstring>
#include <cstdio>
#include <cctype>

// Ключ шифрования (простой XOR ключ на основе имени игрока + соль)
const char SAVE_KEY[] = "SPACE_INVADERS_SAVE_KEY_2024";
const char LEADERBOARD_KEY[] = "SPACE_INVADERS_LB_KEY_2024";

void saves_encrypt(void* data, size_t size, const char* key, size_t key_len) {
    uint8_t* bytes = static_cast<uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        bytes[i] ^= key[i % key_len] ^ static_cast<uint8_t>(i * 7 + 13);
    }
}

void saves_decrypt(void* data, size_t size, const char* key, size_t key_len) {
    // XOR дешифрование такое же как шифрование
    saves_encrypt(data, size, key, key_len);
}

uint32_t saves_checksum(const void* data, size_t size) {
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    uint32_t sum = 0x12345678;
    for (size_t i = 0; i < size; ++i) {
        sum = (sum * 31) ^ bytes[i];
    }
    return sum;
}

uint64_t saves_get_timestamp() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | static_cast<uint64_t>(ft.dwLowDateTime);
}

// Вспомогательная: форматирует timestamp в строку YYYYMMDDHHMMSS
static void format_timestamp_for_filename(uint64_t timestamp, char* out_buf, size_t buf_size) {
    FILETIME ft;
    ft.dwLowDateTime = static_cast<DWORD>(timestamp & 0xFFFFFFFF);
    ft.dwHighDateTime = static_cast<DWORD>(timestamp >> 32);

    SYSTEMTIME st;
    FileTimeToSystemTime(&ft, &st);

    snprintf(out_buf, buf_size, "%04d%02d%02d%02d%02d%02d",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

// Вспомогательная: санитизирует имя игрока для использования в имени файла
static void sanitize_filename(const char* input, char* output, size_t max_len) {
    size_t j = 0;
    for (size_t i = 0; input[i] && j < max_len - 1; ++i) {
        char c = input[i];
        // Разрешаем только alnum, underscore, hyphen
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            output[j++] = c;
        } else {
            output[j++] = '_';
        }
    }
    output[j] = '\0';
}

// Вспомогательная: формирует имя файла автосохранения
static void make_autosave_filename(AppState* app, uint64_t timestamp, char* out_buf, size_t buf_size) {
    char timestamp_str[32];
    format_timestamp_for_filename(timestamp, timestamp_str, sizeof(timestamp_str));

    char safe_name[MAX_NAME_LEN];
    sanitize_filename(app->playerName, safe_name, sizeof(safe_name));

    snprintf(out_buf, buf_size, "save_%s_%s.dat", timestamp_str, safe_name);
}

// Вспомогательная: подготавливает структуру SaveSlot из текущего состояния игры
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

// Вспомогательная: записывает SaveSlot в файл
static bool write_save_file(const char* filename, const SaveSlot* save) {
    HANDLE hFile = CreateFileA(filename,
        GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    if (hFile == INVALID_HANDLE_VALUE) return false;

    DWORD written;
    BOOL result = WriteFile(hFile, save, sizeof(SaveSlot), &written, NULL);
    CloseHandle(hFile);

    return result && written == sizeof(SaveSlot);
}

// Инициализация системы сохранений
bool saves_init(AppState* /*app*/) {
    // Файлы создаются автоматически при первом сохранении
    return true;
}

// Автосохранение: создает новый файл с текущим временем, удаляет старый
void saves_autosave(AppState* app) {
    uint64_t timestamp = saves_get_timestamp();
    char new_filename[MAX_PATH_LEN];
    make_autosave_filename(app, timestamp, new_filename, sizeof(new_filename));

    // Подготавливаем данные сохранения
    SaveSlot save;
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

// Удаляет файл автосохранения (при смерти игрока / game over)
void saves_delete_autosave(AppState* app) {
    if (app->autosaveFilename[0] != '\0') {
        DeleteFileA(app->autosaveFilename);
        app->autosaveFilename[0] = '\0';
    }
}

// Ручное сохранение (создает отдельный файл с текущим временем, не трогает автосохранение)
bool saves_save_new(AppState* app) {
    uint64_t timestamp = saves_get_timestamp();
    char filename[MAX_PATH_LEN];
    make_autosave_filename(app, timestamp, filename, sizeof(filename));

    SaveSlot save;
    prepare_save_slot(app, &save, timestamp);

    return write_save_file(filename, &save);
}

// Сохранение в слот (для совместимости - создает ручное сохранение)
bool saves_save_slot(AppState* app, int /*slot*/) {
    return saves_save_new(app);
}

// Загрузка сохранения по полному имени файла
bool saves_load_file(AppState* app, const char* filename) {
    HANDLE hFile = CreateFileA(filename,
        GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

    if (hFile == INVALID_HANDLE_VALUE) return false;

    SaveSlot save;
    DWORD read;
    BOOL result = ReadFile(hFile, &save, sizeof(SaveSlot), &read, NULL);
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

// Загрузка из слота (устарело - слоты больше не используются)
bool saves_load_slot(AppState* app, int slot) {
    // Переход на новую систему - слоты больше не используются
    (void)app;
    (void)slot;
    return false;
}

// Структура для хранения информации о сохранении при перечислении (только имя файла и timestamp)
struct SaveFileInfo {
    char filename[MAX_PATH_LEN];
    uint64_t timestamp;
};

// Сравнение для qsort (новые сверху)
static int compare_save_files(const void* a, const void* b) {
    const SaveFileInfo* fa = static_cast<const SaveFileInfo*>(a);
    const SaveFileInfo* fb = static_cast<const SaveFileInfo*>(b);
    if (fb->timestamp > fa->timestamp) return 1;
    if (fa->timestamp > fb->timestamp) return -1;
    return 0;
}

// Вспомогательная: читает и валидирует файл сохранения, возвращает true если успешно
static bool read_and_validate_save(const char* filename, const char* player_name, SaveSlot* out_save) {
    HANDLE hFile = CreateFileA(filename,
        GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

    if (hFile == INVALID_HANDLE_VALUE) return false;

    SaveSlot save;
    DWORD read;
    BOOL result = ReadFile(hFile, &save, sizeof(SaveSlot), &read, NULL);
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

    if (out_save) *out_save = save;
    return true;
}

// Получение списка сохранений для текущего игрока
int saves_get_list(AppState* app, SaveSlot* out_saves, int max_saves) {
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
        SaveSlot save;
        if (!read_and_validate_save(findData.cFileName, app->playerName, &save)) continue;

        // Добавляем в список
        if (file_count < 1024) {
            strncpy_s(files[file_count].filename, findData.cFileName, MAX_PATH_LEN);
            files[file_count].timestamp = save.timestamp;
            file_count++;
        }
    } while (FindNextFileA(hFind, &findData) && file_count < 1024);

    FindClose(hFind);

    // Сортируем по времени (новые сверху)
    qsort(files, file_count, sizeof(SaveFileInfo), compare_save_files);

    // Копируем в выходной массив (читаем файлы заново для получения полных данных)
    int count = (file_count < max_saves) ? file_count : max_saves;
    for (int i = 0; i < count; ++i) {
        SaveSlot save;
        if (read_and_validate_save(files[i].filename, app->playerName, &save)) {
            out_saves[i] = save;
        }
    }

    return count;
}

// Удаление сохранения по индексу в отсортированном списке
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
        SaveSlot save;
        if (!read_and_validate_save(findData.cFileName, app->playerName, &save)) continue;

        if (file_count < 1024) {
            strncpy_s(files[file_count].filename, findData.cFileName, MAX_PATH_LEN);
            files[file_count].timestamp = save.timestamp;
            file_count++;
        }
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

// Загрузка сохранения по индексу в отсортированном списке (для меню)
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
        SaveSlot save;
        if (!read_and_validate_save(findData.cFileName, app->playerName, &save)) continue;

        if (file_count < 1024) {
            strncpy_s(files[file_count].filename, findData.cFileName, MAX_PATH_LEN);
            files[file_count].timestamp = save.timestamp;
            file_count++;
        }
    } while (FindNextFileA(hFind, &findData) && file_count < 1024);

    FindClose(hFind);

    if (file_count == 0 || index < 0 || index >= file_count) return false;

    // Сортируем
    qsort(files, file_count, sizeof(SaveFileInfo), compare_save_files);

    // Загружаем файл
    return saves_load_file(app, files[index].filename);
}

// Для совместимости со старым API
bool saves_delete_slot(AppState* app, int slot) {
    return saves_delete_by_index(app, slot);
}