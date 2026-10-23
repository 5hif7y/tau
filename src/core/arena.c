#include "core/arena.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define TAU_ARENA_ALIGN 16u
#define TAU_ARENA_MIN_BLOCK 256u

struct tau_arena_block {
	tau_arena_block *next;
	size_t used;
	size_t cap;
	unsigned char *data;
};

void tau_arena_init(tau_arena *a, size_t block_size) {
	a->head = NULL;
	a->block_size = block_size < TAU_ARENA_MIN_BLOCK ? TAU_ARENA_MIN_BLOCK : block_size;
}

void tau_arena_reset(tau_arena *a) {
	tau_arena_block *block = a->head;

	for (; block != NULL; block = block->next) {
		block->used = 0;
	}
}

void tau_arena_free(tau_arena *a) {
	tau_arena_block *block = a->head;

	while (block != NULL) {
		tau_arena_block *next = block->next;
		free(block->data);
		free(block);
		block = next;
	}
	a->head = NULL;
}

static int tau_arena_add_block(tau_arena *a, size_t min_size, tau_err *err) {
	tau_arena_block *block;
	size_t size = a->block_size;

	if (min_size > size) {
		size = min_size;
	}
	block = (tau_arena_block *)malloc(sizeof(*block));
	if (block == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "arena", "out of memory allocating block header");
		return TAU_ERR_NOMEM;
	}
	block->data = (unsigned char *)malloc(size);
	if (block->data == NULL) {
		free(block);
		tau_err_set(err, TAU_ERR_NOMEM, "arena", "out of memory allocating %zu byte block", size);
		return TAU_ERR_NOMEM;
	}
	block->used = 0;
	block->cap = size;
	block->next = a->head;
	a->head = block;
	return TAU_OK;
}

void *tau_arena_alloc(tau_arena *a, size_t size, tau_err *err) {
	tau_arena_block *block;
	uintptr_t base;
	uintptr_t aligned;
	size_t padding;
	size_t needed;

	if (a == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "arena", "null arena");
		return NULL;
	}
	if (size == 0) {
		size = 1;
	}
	if (size > SIZE_MAX - TAU_ARENA_ALIGN) {
		tau_err_set(err, TAU_ERR_NOMEM, "arena", "allocation overflow");
		return NULL;
	}
	needed = size + TAU_ARENA_ALIGN;
	for (block = a->head; block != NULL; block = block->next) {
		base = (uintptr_t)(block->data + block->used);
		aligned = (base + (TAU_ARENA_ALIGN - 1)) & ~(uintptr_t)(TAU_ARENA_ALIGN - 1);
		padding = (size_t)(aligned - base);
		if (padding <= block->cap - block->used && size <= block->cap - block->used - padding) {
			block->used += padding + size;
			return (void *)aligned;
		}
	}
	if (tau_arena_add_block(a, needed, err) != TAU_OK) {
		return NULL;
	}
	block = a->head;
	base = (uintptr_t)block->data;
	aligned = (base + (TAU_ARENA_ALIGN - 1)) & ~(uintptr_t)(TAU_ARENA_ALIGN - 1);
	padding = (size_t)(aligned - base);
	block->used = padding + size;
	return (void *)aligned;
}

char *tau_arena_strdup(tau_arena *a, const char *s, tau_err *err) {
	size_t len;
	char *copy;

	if (s == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "arena", "null string");
		return NULL;
	}
	len = strlen(s) + 1;
	copy = (char *)tau_arena_alloc(a, len, err);
	if (copy == NULL) {
		return NULL;
	}
	memcpy(copy, s, len);
	return copy;
}
