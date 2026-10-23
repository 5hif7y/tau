#ifndef TAU_CORE_VEC_H
#define TAU_CORE_VEC_H

#include <stddef.h>

#include "core/err.h"

typedef struct {
	unsigned char *data;
	size_t len;
	size_t cap;
	size_t elem;
} tau_vec;

int tau_vec_init(tau_vec *v, size_t elem, tau_err *err);
void tau_vec_free(tau_vec *v);
void tau_vec_clear(tau_vec *v);
int tau_vec_reserve(tau_vec *v, size_t count, tau_err *err);
void *tau_vec_push(tau_vec *v, tau_err *err);
void *tau_vec_at(const tau_vec *v, size_t index);
size_t tau_vec_len(const tau_vec *v);

#endif
