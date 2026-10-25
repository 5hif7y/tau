#ifndef TAU_CORE_JSON_H
#define TAU_CORE_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

typedef struct {
	void *doc;
} tau_json;

/* Zero-initialize before first use: tau_json json = {0}; */
void tau_json_init(tau_json *json);
int tau_json_parse(tau_json *json, const char *data, size_t len, tau_err *err);
void tau_json_free(tau_json *json);
bool tau_json_is_object(const tau_json *json);
bool tau_json_is_array(const tau_json *json);
const char *tau_json_get_str(const tau_json *json, const char *key);
bool tau_json_get_bool(const tau_json *json, const char *key, bool *out);
bool tau_json_get_int(const tau_json *json, const char *key, int64_t *out);
size_t tau_json_get_array_len(const tau_json *json, const char *key);
bool tau_json_has_key(const tau_json *json, const char *key);
const char *tau_json_get_array_str(const tau_json *json, const char *key, size_t index);
bool tau_json_get_nested_str(const tau_json *json, const char *key, const char *subkey,
							 const char **out);
bool tau_json_get_nested_bool(const tau_json *json, const char *key, const char *subkey,
							  bool *out);
bool tau_json_get_nested_int(const tau_json *json, const char *key, const char *subkey,
							 int64_t *out);
int tau_json_write(const tau_json *json, tau_str *out, tau_err *err);

#endif
