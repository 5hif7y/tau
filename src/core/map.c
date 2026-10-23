#include "core/map.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define TAU_MAP_MIN_CAP 16
#define TAU_MAP_EMPTY 0ULL
#define TAU_MAP_TOMBSTONE 1ULL

static uint64_t tau_map_hash(const char *key, size_t key_len) {
	uint64_t hash = 1469598103934665603ULL;
	size_t i;

	for (i = 0; i < key_len; i++) {
		hash ^= (unsigned char)key[i];
		hash *= 1099511628211ULL;
	}
	if (hash < 2) {
		hash += 2;
	}
	return hash;
}

static size_t tau_map_find(const tau_map *m, uint64_t hash, const char *key, size_t key_len, int *found) {
	size_t mask = m->cap - 1;
	size_t index = (size_t)hash & mask;
	size_t tombstone = SIZE_MAX;

	for (;;) {
		const tau_map_slot *slot = &m->slots[index];
		if (slot->hash == TAU_MAP_EMPTY) {
			*found = 0;
			return tombstone != SIZE_MAX ? tombstone : index;
		}
		if (slot->hash == TAU_MAP_TOMBSTONE) {
			if (tombstone == SIZE_MAX) {
				tombstone = index;
			}
		} else if (slot->hash == hash && slot->key_len == key_len && memcmp(slot->key, key, key_len) == 0) {
			*found = 1;
			return index;
		}
		index = (index + 1) & mask;
	}
}

static int tau_map_rehash(tau_map *m, size_t new_cap, tau_err *err) {
	tau_map_slot *old_slots = m->slots;
	size_t old_cap = m->cap;
	size_t i;

	m->slots = (tau_map_slot *)calloc(new_cap, sizeof(*m->slots));
	if (m->slots == NULL) {
		m->slots = old_slots;
		tau_err_set(err, TAU_ERR_NOMEM, "map", "out of memory growing map to %zu slots", new_cap);
		return TAU_ERR_NOMEM;
	}
	m->cap = new_cap;
	m->len = 0;
	m->tombstones = 0;
	for (i = 0; i < old_cap; i++) {
		tau_map_slot *slot = &old_slots[i];
		if (slot->hash >= 2) {
			int found = 0;
			size_t target = tau_map_find(m, slot->hash, slot->key, slot->key_len, &found);
			m->slots[target] = *slot;
			m->len++;
		}
	}
	free(old_slots);
	return TAU_OK;
}

void tau_map_init(tau_map *m) {
	m->slots = NULL;
	m->cap = 0;
	m->len = 0;
	m->tombstones = 0;
}

void tau_map_free(tau_map *m) {
	size_t i;

	if (m == NULL) {
		return;
	}
	for (i = 0; i < m->cap; i++) {
		if (m->slots[i].hash >= 2) {
			free(m->slots[i].key);
		}
	}
	free(m->slots);
	m->slots = NULL;
	m->cap = 0;
	m->len = 0;
	m->tombstones = 0;
}

int tau_map_put(tau_map *m, const char *key, void *value, tau_err *err) {
	size_t key_len;
	uint64_t hash;
	int found = 0;
	size_t index;
	char *copy;

	if (m == NULL || key == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "map", "null map or key");
		return TAU_ERR_INVALID;
	}
	if (m->cap == 0) {
		if (tau_map_rehash(m, TAU_MAP_MIN_CAP, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	if ((m->len + m->tombstones + 1) * 4 >= m->cap * 3) {
		size_t next_cap = m->cap * 2;
		if (m->tombstones > m->len) {
			next_cap = m->cap;
		}
		if (next_cap < TAU_MAP_MIN_CAP) {
			next_cap = TAU_MAP_MIN_CAP;
		}
		if (tau_map_rehash(m, next_cap, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
	}
	key_len = strlen(key);
	hash = tau_map_hash(key, key_len);
	index = tau_map_find(m, hash, key, key_len, &found);
	if (found) {
		m->slots[index].value = value;
		return TAU_OK;
	}
	copy = (char *)malloc(key_len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "map", "out of memory copying key");
		return TAU_ERR_NOMEM;
	}
	memcpy(copy, key, key_len + 1);
	if (m->slots[index].hash == TAU_MAP_TOMBSTONE) {
		m->tombstones--;
	}
	m->slots[index].key = copy;
	m->slots[index].key_len = key_len;
	m->slots[index].hash = hash;
	m->slots[index].value = value;
	m->len++;
	return TAU_OK;
}

void *tau_map_get(const tau_map *m, const char *key) {
	size_t key_len;
	uint64_t hash;
	int found = 0;
	size_t index;

	if (m == NULL || key == NULL || m->cap == 0) {
		return NULL;
	}
	key_len = strlen(key);
	hash = tau_map_hash(key, key_len);
	index = tau_map_find(m, hash, key, key_len, &found);
	if (!found) {
		return NULL;
	}
	return m->slots[index].value;
}

int tau_map_remove(tau_map *m, const char *key) {
	size_t key_len;
	uint64_t hash;
	int found = 0;
	size_t index;

	if (m == NULL || key == NULL || m->cap == 0) {
		return 0;
	}
	key_len = strlen(key);
	hash = tau_map_hash(key, key_len);
	index = tau_map_find(m, hash, key, key_len, &found);
	if (!found) {
		return 0;
	}
	free(m->slots[index].key);
	m->slots[index].key = NULL;
	m->slots[index].key_len = 0;
	m->slots[index].hash = TAU_MAP_TOMBSTONE;
	m->slots[index].value = NULL;
	m->len--;
	m->tombstones++;
	return 1;
}

size_t tau_map_len(const tau_map *m) {
	return m != NULL ? m->len : 0;
}
