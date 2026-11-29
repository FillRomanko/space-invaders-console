#ifndef SPACE_INVADERS_LEADERBOARD_H
#define SPACE_INVADERS_LEADERBOARD_H

#include "core/types.h"

// Инициализация таблицы рекордов
bool leaderboard_init(AppState* app);

// Добавление рекорда (сохраняет все, обновляет лучший для игрока)
bool leaderboard_add_score(AppState* app, GameMode mode, const char* name, uint32_t score);

// Получение таблицы рекордов для режима (до max_entries, сортировано по убыванию score)
int leaderboard_get(AppState* app, GameMode mode, LeaderboardEntry* out_entries, int max_entries);

// Получение ранга игрока (1-based, 0 если игрок нет в таблице)
int leaderboard_get_rank(AppState* app, GameMode mode, const char* name);

// Очистка таблицы (для отладки)
void leaderboard_clear(AppState* app, GameMode mode);

#endif // SPACE_INVADERS_LEADERBOARD_H