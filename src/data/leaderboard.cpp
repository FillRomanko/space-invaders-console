#include "data/leaderboard.h"
#include "core/types.h"
#include <windows.h>
#include <cstring>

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

bool leaderboard_init(AppState* /*app*/) {
    // Файлы создаются автоматически
    return true;
}

static const char* get_leaderboard_file(GameMode mode) {
    return (mode == MODE_NORMAL) ? LEADERBOARD_FILE_NORMAL : LEADERBOARD_FILE_DEFENSE;
}

// Вспомогательная: читает все записи из файла (без лимита)
static int read_all_entries(const char* filename, LeaderboardEntry** out_entries) {
    HANDLE hFile = CreateFileA(filename,
        GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (hFile == INVALID_HANDLE_VALUE) {
        *out_entries = nullptr;
        return 0;
    }

    // Считаем количество записей
    LARGE_INTEGER fileSize;
    GetFileSizeEx(hFile, &fileSize);
    int max_possible = static_cast<int>(fileSize.QuadPart / sizeof(LeaderboardEntry));

    // Выделяем буфер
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
        saves_decrypt(&entry, sizeof(LeaderboardEntry), LEADERBOARD_KEY, strlen(LEADERBOARD_KEY));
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

// Сравнение для сортировки по убыванию score, при равенстве - по timestamp (старые выше)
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

bool leaderboard_add_score(AppState* /*app*/, GameMode mode, const char* name, uint32_t score) {
    const char* filename = get_leaderboard_file(mode);

    // Читаем все текущие записи
    LeaderboardEntry* entries = nullptr;
    int count = read_all_entries(filename, &entries);

    // Находим лучший скор текущего игрока (если есть)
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

    // Удаляем ВСЕ записи этого игрока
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

    // Добавляем в массив
    auto* new_entries = static_cast<LeaderboardEntry*>(realloc(entries, (count + 1) * sizeof(LeaderboardEntry)));
    if (!new_entries) {
        free(entries);
        return false;
    } // утечка решена, компиль ошибается
    entries = new_entries;
    entries[count++] = newEntry;

    // Сортируем по убыванию score (при равенстве - старые выше)
    qsort(entries, count, sizeof(LeaderboardEntry), compare_entries_desc);

    // Записываем ВСЕ записи обратно в файл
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

// Новая функция: получить ранг игрока (1-based, или 0 если нет в таблице)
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

void leaderboard_clear(AppState* /*app*/, GameMode mode) {
    const char* filename = get_leaderboard_file(mode);
    DeleteFileA(filename);
}