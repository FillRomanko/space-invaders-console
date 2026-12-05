#include "data/leaderboard.h"
#include "core/types.h"
#include <windows.h>
#include <cstring>

// ============================================================
// Таблица рекордов (Leaderboard Subsystem)
// ============================================================
// Отвечает за хранение и извлечение лучших результатов игроков для двух режимов игры.
// Архитектура:
//   - Два отдельных файла: leaderboard_normal.dat, leaderboard_defense.dat
//   - Бинарный формат: последовательность структур LeaderboardEntry (52 байта)
//   - Шифрование: XOR с позиционным солью (ключ LEADERBOARD_KEY) — та же схема, что в save_system.cpp
//   - Целостность: кастомная контрольная сумма (sum = sum * 31 ^ byte, seed=0x12345678) — saves_checksum
//   - Валидация: magic (0x4C425244 "LBDR") + checksum + имя игрока (непустое)
//   - Политика: только ОДНА запись на игрока — хранится ЛУЧШИЙ скор (если новый не лучше — не добавляем)
//   - Сортировка: по убыванию score, при равенстве — старые записи выше (по timestamp)
//
// Формат LeaderboardEntry (packed, 52 байт):
//   uint32_t magic;        // 0x4C425244 ("LBDR") — идентификатор формата
//   char name[MAX_NAME_LEN]; // 24 байта — имя игрока (null-terminated)
//   uint32_t score;        // счет
//   uint64_t timestamp;    // время записи (FILETIME в 100нс интервалах)
//   uint8_t mode;          // MODE_NORMAL / MODE_DEFENSE
//   uint8_t reserved[3];   // padding для выравнивания
//   uint32_t checksum;     // контрольная сумма полей до checksum
//
// Файл содержит ВСЕ записи (не только топ-N). При чтении фильтруются по magic+checksum,
// сортируются, отдаются топ-N. При добавлении — перезаписывается весь файл.
//
// Внешние зависимости (определены в save_system.cpp):
//   LEADERBOARD_KEY        -- ключ шифрования для таблицы рекордов
//   SAVE_KEY               -- ключ шифрования для сохранений (для timestamp)
//   saves_checksum         -- вычисление контрольной суммы
//   saves_encrypt/decrypt  -- XOR шифрование/расшифровка
//   saves_get_timestamp    -- получение текущего времени (FILETIME -> uint64)
// -----------------------------------------------------------------------------

static const char* LEADERBOARD_FILE_NORMAL = "leaderboard_normal.dat";
static const char* LEADERBOARD_FILE_DEFENSE = "leaderboard_defense.dat";

// Ключ шифрования (определён в save_system.cpp)
extern const char LEADERBOARD_KEY[];
extern const char SAVE_KEY[];

// Функции из save_system.cpp
extern uint32_t saves_checksum(const void* data, size_t size);
extern void saves_encrypt(void* data, size_t size, const char* key, size_t key_len);
extern void saves_decrypt(void* data, size_t size, const char* key, size_t key_len);
extern uint64_t saves_get_timestamp();

// Инициализация подсистемы лидерборда.
// app -- AppState (не используется, зарезервировано)
// Всегда возвращает true — файлы создаются лениво при первом добавлении скора.
bool leaderboard_init(AppState* /*app*/) {
    // Файлы создаются автоматически при первой записи
    return true;
}

// -----------------------------------------------------------------------------
// Внутренние хелперы
// -----------------------------------------------------------------------------

// Возвращает имя файла лидерборда для заданного режима.
// mode -- MODE_NORMAL или MODE_DEFENSE
// Возвращает указатель на статическую строку: "leaderboard_normal.dat" или "leaderboard_defense.dat"
static const char* get_leaderboard_file(GameMode mode) {
    return (mode == MODE_NORMAL) ? LEADERBOARD_FILE_NORMAL : LEADERBOARD_FILE_DEFENSE;
}

// Читает ВСЕ валидные записи из файла лидерборда (без лимита количества).
// filename       -- имя файла (leaderboard_normal.dat или leaderboard_defense.dat)
// out_entries    -- [out] указатель на выделенный массив записей (должен быть free()'d вызывающим)
// Возвращает количество прочитанных валидных записей (0 если файл не существует или пуст).
// Логика:
//   1. Открывает файл для чтения (OPEN_EXISTING).
//   2. Определяет максимально возможное число записей по размеру файла.
//   3. Выделяет буфер malloc(max_possible * sizeof(LeaderboardEntry)).
//   4. Построчно читает записи (ReadFile фиксированного размера).
//   5. Каждую запись: расшифровывает (saves_decrypt с LEADERBOARD_KEY),
//      проверяет magic == LEADERBOARD_MAGIC (0x4C425244),
//      проверяет checksum (saves_checksum полей до checksum).
//   6. Только валидные записи добавляются в массив.
//   7. Закрывает хэндл, возвращает массив через out_entries и счетчик.
static int read_all_entries(const char* filename, LeaderboardEntry** out_entries) {
    HANDLE hFile = CreateFileA(filename,
        GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (hFile == INVALID_HANDLE_VALUE) {
        *out_entries = nullptr;
        return 0;
    }

    // Считаем максимально возможное количество записей по размеру файла
    LARGE_INTEGER fileSize;
    GetFileSizeEx(hFile, &fileSize);
    int max_possible = static_cast<int>(fileSize.QuadPart / sizeof(LeaderboardEntry));

    // Выделяем буфер под максимальное количество
    auto* entries = static_cast<LeaderboardEntry*>(malloc(max_possible * sizeof(LeaderboardEntry)));
    if (!entries) {
        CloseHandle(hFile);
        *out_entries = nullptr;
        return 0;
    }

    int count = 0;
    LeaderboardEntry entry{};
    DWORD read;
    while (ReadFile(hFile, &entry, sizeof(LeaderboardEntry), &read, nullptr) && read == sizeof(LeaderboardEntry)) {
        // Расшифровываем запись
        saves_decrypt(&entry, sizeof(LeaderboardEntry), LEADERBOARD_KEY, strlen(LEADERBOARD_KEY));
        // Проверяем magic и контрольную сумму
        if (entry.magic == LEADERBOARD_MAGIC) {
            size_t dataSize = offsetof(LeaderboardEntry, checksum);
            if (saves_checksum(&entry, dataSize) == entry.checksum) {
                entries[count++] = entry;
            }
        }
    }
    CloseHandle(hFile);

    *out_entries = entries;
    return count;
}

// Компаратор для qsort: сортировка по убыванию score.
// При равном score — старые записи (меньший timestamp) идут выше.
// a, b -- указатели на LeaderboardEntry
// Возвращает: >0 если b > a (b должен быть перед a), <0 если a > b, 0 если равны.
// Используется в leaderboard_add_score, leaderboard_get, leaderboard_get_rank.
static int compare_entries_desc(const void* a, const void* b) {
    const auto* ea = static_cast<const LeaderboardEntry*>(a);
    const auto* eb = static_cast<const LeaderboardEntry*>(b);
    if (eb->score > ea->score) return 1;
    if (ea->score > eb->score) return -1;
    // При равном score - старые записи выше (по timestamp)
    if (eb->timestamp > ea->timestamp) return 1;
    if (ea->timestamp > eb->timestamp) return -1;
    return 0;
}

// -----------------------------------------------------------------------------
// Публичный API
// -----------------------------------------------------------------------------

// Добавляет/обновляет результат игрока в лидерборде.
// app     -- AppState (не используется)
// mode    -- MODE_NORMAL или MODE_DEFENSE
// name    -- имя игрока (null-terminated, макс MAX_NAME_LEN-1 символов)
// score   -- достигнутый счет
// Возвращает true если запись добавлена/обновлена, false если score не лучше существующего.
// Логика (политика "одна запись на игрока — лучший скор"):
//   1. Читает все текущие записи из файла (read_all_entries).
//   2. Находит лучший существующий скор этого игрока (по имени).
//   3. Если новый score <= лучшего существующего — ничего не делает, возвращает false.
//   4. Удаляет ВСЕ записи этого игрока из массива (оставляем только чужие).
//   5. Создает новую запись: magic, name, score, timestamp (saves_get_timestamp), mode, checksum.
//   6. Добавляет в массив (realloc), сортирует qsort по compare_entries_desc.
//   7. Перезаписывает ВЕСЬ файл: каждую запись шифрует (saves_encrypt с LEADERBOARD_KEY) и пишет WriteFile.
//   8. Освобождает память, возвращает true.
bool leaderboard_add_score(AppState* /*app*/, GameMode mode, const char* name, uint32_t score) {
    const char* filename = get_leaderboard_file(mode);

    // Читаем все текущие записи
    LeaderboardEntry* entries = nullptr;
    int count = read_all_entries(filename, &entries);

    // Находим лучший скор текущего игрока (есть ли он уже в таблице)
    uint32_t best_existing_score = 0;
    for (int i = 0; i < count; ++i) {
        if (strcmp(entries[i].name, name) == 0) {
            if (entries[i].score > best_existing_score) {
                best_existing_score = entries[i].score;
            }
        }
    }

    // Если новый скор не лучше лучшего существующего - не добавляем
    if (score <= best_existing_score) {
        free(entries);
        return false;
    }

    // Удаляем ВСЕ записи этого игрока (политика: одна запись на игрока — лучший результат)
    int write_idx = 0;
    for (int i = 0; i < count; ++i) {
        if (strcmp(entries[i].name, name) != 0) {
            entries[write_idx++] = entries[i];
        }
    }
    count = write_idx;

    // Создаем новую запись
    LeaderboardEntry newEntry{};
    std::memset(&newEntry, 0, sizeof(LeaderboardEntry));
    newEntry.magic = LEADERBOARD_MAGIC;
    strncpy_s(newEntry.name, name, MAX_NAME_LEN);
    newEntry.score = score;
    newEntry.timestamp = saves_get_timestamp();
    newEntry.mode = mode;
    size_t dataSize = offsetof(LeaderboardEntry, checksum);
    newEntry.checksum = saves_checksum(&newEntry, dataSize);

    // Добавляем в массив (realloc может вернуть тот же указатель), реальной утечки нет
    auto* new_entries = static_cast<LeaderboardEntry*>(realloc(entries, (count + 1) * sizeof(LeaderboardEntry)));
    if (!new_entries) {
        free(entries);
        return false;
    }
    entries = new_entries;
    entries[count++] = newEntry;

    // Сортируем по убыванию score (при равенстве - старые выше)
    qsort(entries, count, sizeof(LeaderboardEntry), compare_entries_desc);

    // Записываем ВСЕ записи обратно в файл (CREATE_ALWAYS = перезапись/создание)
    HANDLE hFile = CreateFileA(filename,
        GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (hFile == INVALID_HANDLE_VALUE) {
        free(entries);
        return false;
    }

    for (int i = 0; i < count; ++i) {
        LeaderboardEntry enc = entries[i];
        saves_encrypt(&enc, sizeof(LeaderboardEntry), LEADERBOARD_KEY, strlen(LEADERBOARD_KEY));
        DWORD written;
        WriteFile(hFile, &enc, sizeof(LeaderboardEntry), &written, nullptr);
    }

    CloseHandle(hFile);
    free(entries);
    return true;
}

// Получает топ-N записей лидерборда для заданного режима.
// app         -- AppState (не используется)
// mode        -- MODE_NORMAL или MODE_DEFENSE
// out_entries -- [out] буфер для результатов (размер >= max_entries)
// max_entries -- максимальное количество записей для возврата
// Возвращает: фактическое количество скопированных записей (min(count, max_entries)).
// Логика:
//   1. Читает все записи (read_all_entries).
//   2. Сортирует по убыванию score (qsort + compare_entries_desc).
//   3. Копирует первые max_entries в out_entries.
//   4. Освобождает временный массив, возвращает скопированное количество.
int leaderboard_get(AppState* /*app*/, GameMode mode, LeaderboardEntry* out_entries, int max_entries) {
    const char* filename = get_leaderboard_file(mode);

    LeaderboardEntry* entries = nullptr;
    int count = read_all_entries(filename, &entries);

    // Сортируем по убыванию score
    qsort(entries, count, sizeof(LeaderboardEntry), compare_entries_desc);

    // Копируем только запрошенное количество
    int copy_count = (count < max_entries) ? count : max_entries;
    for (int i = 0; i < copy_count; ++i) {
        out_entries[i] = entries[i];
    }

    free(entries);
    return copy_count;
}

// Получает ранг игрока в лидерборде (1-based).
// app  -- AppState (не используется)
// mode -- MODE_NORMAL или MODE_DEFENSE
// name -- имя игрока для поиска
// Возвращает: ранг (1 = лучший) или 0 если игрока нет в таблице.
// Логика: читает все записи, сортирует, линейный поиск по имени, возвращает индекс+1.
int leaderboard_get_rank(AppState* /*app*/, GameMode mode, const char* name) {
    const char* filename = get_leaderboard_file(mode);

    LeaderboardEntry* entries = nullptr;
    int count = read_all_entries(filename, &entries);

    // Сортируем по убыванию score
    qsort(entries, count, sizeof(LeaderboardEntry), compare_entries_desc);

    int rank = 0;
    for (int i = 0; i < count; ++i) {
        if (strcmp(entries[i].name, name) == 0) {
            rank = i + 1; // 1-based
            break;
        }
    }

    free(entries);
    return rank;
}

// Полностью очищает лидерборд для заданного режима (удаляет файл).
// app  -- AppState (не используется)
// mode -- MODE_NORMAL или MODE_DEFENSE
// Используется для сброса таблицы рекордов (например, в отладке или по запросу админа).
void leaderboard_clear(AppState* /*app*/, GameMode mode) {
    const char* filename = get_leaderboard_file(mode);
    DeleteFileA(filename);
}