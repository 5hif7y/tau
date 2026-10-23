#ifndef TAU_CORE_MAP_H
#define TAU_CORE_MAP_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

typedef struct {
	char *key;
	size_t key_len;
	uint64_t hash;
	void *value;
} tau_map_slot;

typedef struct {
	tau_map_slot *slots;
	size_t cap;
	size_t len;
	size_t tombstones;
} tau_map;

void tau_map_init(tau_map *m);
void tau_map_free(tau_map *m);
int tau_map_put(tau_map *m, const char *key, void *value, tau_err *err);
void *tau_map_get(const tau_map *m, const char *key);
int tau_map_remove(tau_map *m, const char *key);
size_t tau_map_len(const tau_map *m);

#endif
