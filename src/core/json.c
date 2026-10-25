#include "core/json.h"

#include <stdlib.h>
#include <string.h>

#include "yyjson.h"

static yyjson_doc *json_doc(const tau_json *json) {
	return json != NULL ? (yyjson_doc *)json->doc : NULL;
}

/* yyjson_read_opts takes char* but does not modify the input unless INSITU is set. */
static char *json_readable_input(const char *data) {
	union {
		const char *readonly;
		char *writable;
	} cast;

	cast.readonly = data;
	return cast.writable;
}

static yyjson_val *json_root(const tau_json *json) {
	yyjson_doc *doc = json_doc(json);
	return doc != NULL ? yyjson_doc_get_root(doc) : NULL;
}

void tau_json_init(tau_json *json) {
	if (json != NULL) {
		json->doc = NULL;
	}
}

int tau_json_parse(tau_json *json, const char *data, size_t len, tau_err *err) {
	yyjson_read_err read_err;
	yyjson_doc *doc;

	if (json == NULL || data == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "json", "null document or input");
		return TAU_ERR_INVALID;
	}
	if (json->doc != NULL) {
		yyjson_doc_free((yyjson_doc *)json->doc);
		json->doc = NULL;
	}
	memset(&read_err, 0, sizeof(read_err));
	doc = yyjson_read_opts(json_readable_input(data), len, YYJSON_READ_NOFLAG, NULL, &read_err);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "json", "parse error at byte %zu: %s", read_err.pos,
					read_err.msg != NULL ? read_err.msg : "invalid JSON");
		return TAU_ERR_JSON;
	}
	json->doc = doc;
	return TAU_OK;
}

void tau_json_free(tau_json *json) {
	if (json == NULL) {
		return;
	}
	yyjson_doc_free(json_doc(json));
	json->doc = NULL;
}

bool tau_json_is_object(const tau_json *json) {
	return yyjson_is_obj(json_root(json));
}

bool tau_json_is_array(const tau_json *json) {
	return yyjson_is_arr(json_root(json));
}

const char *tau_json_get_str(const tau_json *json, const char *key) {
	yyjson_val *value;

	if (key == NULL) {
		return NULL;
	}
	value = yyjson_obj_get(json_root(json), key);
	if (value == NULL || !yyjson_is_str(value)) {
		return NULL;
	}
	return yyjson_get_str(value);
}

bool tau_json_get_bool(const tau_json *json, const char *key, bool *out) {
	yyjson_val *value;

	if (key == NULL || out == NULL) {
		return false;
	}
	value = yyjson_obj_get(json_root(json), key);
	if (value == NULL || !yyjson_is_bool(value)) {
		return false;
	}
	*out = yyjson_get_bool(value);
	return true;
}

bool tau_json_get_int(const tau_json *json, const char *key, int64_t *out) {
	yyjson_val *value;

	if (key == NULL || out == NULL) {
		return false;
	}
	value = yyjson_obj_get(json_root(json), key);
	if (value == NULL || !yyjson_is_int(value)) {
		return false;
	}
	*out = yyjson_get_sint(value);
	return true;
}

size_t tau_json_get_array_len(const tau_json *json, const char *key) {
	yyjson_val *value;

	if (key == NULL) {
		return 0;
	}
	value = yyjson_obj_get(json_root(json), key);
	if (value == NULL || !yyjson_is_arr(value)) {
		return 0;
	}
	return yyjson_arr_size(value);
}

bool tau_json_has_key(const tau_json *json, const char *key) {
	if (key == NULL) {
		return false;
	}
	return yyjson_obj_get(json_root(json), key) != NULL;
}

const char *tau_json_get_array_str(const tau_json *json, const char *key, size_t index) {
	yyjson_val *value;
	yyjson_val *item;

	if (key == NULL) {
		return NULL;
	}
	value = yyjson_obj_get(json_root(json), key);
	if (value == NULL || !yyjson_is_arr(value)) {
		return NULL;
	}
	item = yyjson_arr_get(value, index);
	if (item == NULL || !yyjson_is_str(item)) {
		return NULL;
	}
	return yyjson_get_str(item);
}

static yyjson_val *json_nested_object(const tau_json *json, const char *key) {
	yyjson_val *value;

	if (key == NULL) {
		return NULL;
	}
	value = yyjson_obj_get(json_root(json), key);
	if (value == NULL || !yyjson_is_obj(value)) {
		return NULL;
	}
	return value;
}

bool tau_json_get_nested_str(const tau_json *json, const char *key, const char *subkey,
							 const char **out) {
	yyjson_val *object;
	yyjson_val *value;

	if (subkey == NULL || out == NULL) {
		return false;
	}
	object = json_nested_object(json, key);
	if (object == NULL) {
		return false;
	}
	value = yyjson_obj_get(object, subkey);
	if (value == NULL || !yyjson_is_str(value)) {
		return false;
	}
	*out = yyjson_get_str(value);
	return true;
}

bool tau_json_get_nested_bool(const tau_json *json, const char *key, const char *subkey,
							  bool *out) {
	yyjson_val *object;
	yyjson_val *value;

	if (subkey == NULL || out == NULL) {
		return false;
	}
	object = json_nested_object(json, key);
	if (object == NULL) {
		return false;
	}
	value = yyjson_obj_get(object, subkey);
	if (value == NULL || !yyjson_is_bool(value)) {
		return false;
	}
	*out = yyjson_get_bool(value);
	return true;
}

bool tau_json_get_nested_int(const tau_json *json, const char *key, const char *subkey,
							 int64_t *out) {
	yyjson_val *object;
	yyjson_val *value;

	if (subkey == NULL || out == NULL) {
		return false;
	}
	object = json_nested_object(json, key);
	if (object == NULL) {
		return false;
	}
	value = yyjson_obj_get(object, subkey);
	if (value == NULL || !yyjson_is_int(value)) {
		return false;
	}
	*out = yyjson_get_sint(value);
	return true;
}

int tau_json_write(const tau_json *json, tau_str *out, tau_err *err) {
	yyjson_val *root = json_root(json);
	char *text;
	size_t len = 0;
	int rc;

	if (root == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "json", "empty document");
		return TAU_ERR_INVALID;
	}
	text = yyjson_val_write(root, YYJSON_WRITE_NOFLAG, &len);
	if (text == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "json", "failed to serialize JSON");
		return TAU_ERR_JSON;
	}
	rc = tau_str_set(out, text, len, err);
	free(text);
	return rc;
}
