#ifndef SPACE_INVADERS_SAVE_SYSTEM_H
#define SPACE_INVADERS_SAVE_SYSTEM_H

#include "core/types.h"
#include <windows.h>

// Инициализация системы сохранений
bool saves_init(AppState* app);

// Автосохранение (вызывается каждую секунду) - создает новый файл, удаляет старый
void saves_autosave(AppState* app);

// Удаляет файл автосохранения (при смерти игрока / game over)
void saves_delete_autosave(AppState* app);

// Сохранение новой игры (с таймстампом в имени файла, не трогает автосохранение)
bool saves_save_new(AppState* app);

// Сохранение в слот (для совместимости - теперь просто создает новое сохранение)
bool saves_save_slot(AppState* app, int slot);

// Загрузка сохранения по имени файла
bool saves_load_file(AppState* app, const char* filename);

// Загрузка из слота (устарело - слоты больше не используются)
bool saves_load_slot(const AppState* app, int slot);

// Получение списка сохранений для текущего игрока (отсортировано по времени, новые сверху)
int saves_get_list(const AppState* app, SaveSlot* out_saves, int max_saves);

// Удаление сохранения по индексу в отсортированном списке
bool saves_delete_by_index(AppState* app, int index);

// Загрузка сохранения по индексу в отсортированном списке (для меню)
bool saves_load_by_index(AppState* app, int index);

// Удаление сохранения (для совместимости)
bool saves_delete_slot(AppState* app, int slot);

// Шифрование/дешифрование данных (простой XOR с ключом)
void saves_encrypt(void* data, size_t size, const char* key, size_t key_len);
void saves_decrypt(void* data, size_t size, const char* key, size_t key_len);

// Вычисление контрольной суммы
uint32_t saves_checksum(const void* data, size_t size);

// Получение текущего времени как FILETIME
uint64_t saves_get_timestamp();

// Ключи шифрования (определены в save_system.cpp)
extern const char SAVE_KEY[];
extern const char LEADERBOARD_KEY[];
constexpr size_t SAVE_KEY_LEN = 31;        // strlen("SPACE_INVADERS_SAVE_KEY_2024")
constexpr size_t LEADERBOARD_KEY_LEN = 29; // strlen("SPACE_INVADERS_LB_KEY_2024")

#endif // SPACE_INVADERS_SAVE_SYSTEM_H