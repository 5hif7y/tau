#include "core/vec.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int tau_vec_init(tau_vec *v, size_t elem, tau_err *err) {
	if (v == NULL || elem == 0) {
		tau_err_set(err, TAU_ERR_INVALID, "vec", "invalid vector");
		return TAU_ERR_INVALID;
	}
	v->data = NULL;
	v->len = 0;
	v->cap = 0;
	v->elem = elem;
	return TAU_OK;
}

void tau_vec_free(tau_vec *v) {
	if (v == NULL) {
		return;
	}
	free(v->data);
	v->data = NULL;
	v->len = 0;
	v->cap = 0;
}

void tau_vec_clear(tau_vec *v) {
	if (v != NULL) {
		v->len = 0;
	}
}

int tau_vec_reserve(tau_vec *v, size_t count, tau_err *err) {
	unsigned char *next;
	size_t new_cap;

	if (v == NULL || v->elem == 0) {
		tau_err_set(err, TAU_ERR_INVALID, "vec", "uninitialized vector");
		return TAU_ERR_INVALID;
	}
	if (count <= v->cap) {
		return TAU_OK;
	}
	if (count > (SIZE_MAX / v->elem)) {
		tau_err_set(err, TAU_ERR_NOMEM, "vec", "vector capacity overflow");
		return TAU_ERR_NOMEM;
	}
	new_cap = v->cap != 0 ? v->cap : 8;
	while (new_cap < count) {
		if (new_cap > (SIZE_MAX / 2)) {
			new_cap = count;
			break;
		}
		new_cap *= 2;
	}
	if (new_cap > (SIZE_MAX / v->elem)) {
		tau_err_set(err, TAU_ERR_NOMEM, "vec", "vector capacity overflow");
		return TAU_ERR_NOMEM;
	}
	next = (unsigned char *)realloc(v->data, new_cap * v->elem);
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "vec", "out of memory growing vector to %zu elements", new_cap);
		return TAU_ERR_NOMEM;
	}
	v->data = next;
	v->cap = new_cap;
	return TAU_OK;
}

void *tau_vec_push(tau_vec *v, tau_err *err) {
	void *slot;

	if (v == NULL || v->elem == 0) {
		tau_err_set(err, TAU_ERR_INVALID, "vec", "uninitialized vector");
		return NULL;
	}
	if (v->len == SIZE_MAX) {
		tau_err_set(err, TAU_ERR_NOMEM, "vec", "vector length overflow");
		return NULL;
	}
	if (tau_vec_reserve(v, v->len + 1, err) != TAU_OK) {
		return NULL;
	}
	slot = v->data + (v->len * v->elem);
	memset(slot, 0, v->elem);
	v->len++;
	return slot;
}

void *tau_vec_at(const tau_vec *v, size_t index) {
	if (v == NULL || index >= v->len || v->data == NULL) {
		return NULL;
	}
	return v->data + (index * v->elem);
}

size_t tau_vec_len(const tau_vec *v) {
	return v != NULL ? v->len : 0;
}
