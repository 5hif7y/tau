#ifndef TAU_CORE_ARENA_H
#define TAU_CORE_ARENA_H

#include <stddef.h>

#include "core/err.h"

typedef struct tau_arena_block tau_arena_block;

typedef struct {
	tau_arena_block *head;
	size_t block_size;
} tau_arena;

void tau_arena_init(tau_arena *a, size_t block_size);
void tau_arena_reset(tau_arena *a);
void tau_arena_free(tau_arena *a);
void *tau_arena_alloc(tau_arena *a, size_t size, tau_err *err);
char *tau_arena_strdup(tau_arena *a, const char *s, tau_err *err);

#endif
