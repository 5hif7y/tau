#include "coding/trust.h"

#include <stdlib.h>
#include <string.h>

#include "core/buf.h"
#include "platform/fs.h"
#include "platform/path.h"

#include "yyjson.h"

static const char *const trust_requiring_entries[] = {
	"settings.json",
	"models.json",
	"mcp.json",
	"extensions",
	"skills",
	"prompts",
	"themes",
	"SYSTEM.md",
	"APPEND_SYSTEM.md",
};

static void strip_bom(tau_buf *buf) {
	if (buf->len >= 3 && buf->data[0] == 0xEF && buf->data[1] == 0xBB &&
		buf->data[2] == 0xBF) {
		memmove(buf->data, buf->data + 3, buf->len - 3);
		buf->len -= 3;
	}
}

static int read_trust_doc(const char *path, yyjson_doc **out, bool *exists, tau_err *err) {
	tau_buf buf;
	yyjson_read_err json_err;
	yyjson_doc *doc;
	yyjson_val *root;
	yyjson_obj_iter iter;
	yyjson_val *key;
	int rc;

	*out = NULL;
	*exists = false;
	if (!tau_fs_exists(path) || tau_fs_is_dir(path)) {
		return TAU_OK;
	}
	*exists = true;
	tau_buf_init(&buf);
	rc = tau_fs_read_file(path, &buf, err);
	if (rc != TAU_OK) {
		tau_buf_free(&buf);
		return rc;
	}
	strip_bom(&buf);
	memset(&json_err, 0, sizeof(json_err));
	doc = yyjson_read_opts((char *)buf.data, buf.len, YYJSON_READ_NOFLAG, NULL, &json_err);
	tau_buf_free(&buf);
	if (doc == NULL) {
		tau_err_set(err, TAU_ERR_JSON, "trust", "invalid trust store %s: %s", path,
					json_err.msg != NULL ? json_err.msg : "parse error");
		return TAU_ERR_JSON;
	}
	root = yyjson_doc_get_root(doc);
	if (root == NULL || !yyjson_is_obj(root)) {
		yyjson_doc_free(doc);
		tau_err_set(err, TAU_ERR_JSON, "trust", "invalid trust store %s: expected an object",
					path);
		return TAU_ERR_JSON;
	}
	yyjson_obj_iter_init(root, &iter);
	while ((key = yyjson_obj_iter_next(&iter)) != NULL) {
		yyjson_val *value = yyjson_obj_iter_get_val(key);

		if (!yyjson_is_bool(value) && !yyjson_is_null(value)) {
			yyjson_doc_free(doc);
			tau_err_set(err, TAU_ERR_JSON, "trust",
						"invalid trust store %s: values must be true, false, or null", path);
			return TAU_ERR_JSON;
		}
	}
	*out = doc;
	return TAU_OK;
}

static int find_nearest_trust_entry(yyjson_val *root, const char *cwd, bool *trusted,
									bool *found, tau_err *err) {
	tau_str current;
	tau_str parent;
	int rc;

	*trusted = false;
	*found = false;
	tau_str_init(&current);
	tau_str_init(&parent);
	rc = tau_path_canonical(cwd, &current, err);
	while (rc == TAU_OK) {
		yyjson_val *value = yyjson_obj_get(root, current.data);

		if (value != NULL && yyjson_is_bool(value)) {
			*trusted = yyjson_get_bool(value);
			*found = true;
			break;
		}
		rc = tau_path_dirname(current.data, &parent, err);
		if (rc != TAU_OK || strcmp(parent.data, current.data) == 0) {
			break;
		}
		tau_str_free(&current);
		current = parent;
		tau_str_init(&parent);
	}
	tau_str_free(&parent);
	tau_str_free(&current);
	return rc;
}

int tau_project_trust_required(const char *cwd, bool *required, tau_err *err) {
	tau_str config;
	tau_str path;
	size_t i;
	size_t entry_count = sizeof(trust_requiring_entries) / sizeof(trust_requiring_entries[0]);
	int rc = TAU_OK;

	if (cwd == NULL || required == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "trust", "null cwd or output");
		return TAU_ERR_INVALID;
	}
	*required = false;
	tau_str_init(&config);
	tau_str_init(&path);
	rc = tau_path_join(&config, cwd, ".pi", err);
	for (i = 0; rc == TAU_OK && i < entry_count; i++) {
		rc = tau_path_join(&path, config.data, trust_requiring_entries[i], err);
		if (rc == TAU_OK && tau_fs_exists(path.data)) {
			*required = true;
			break;
		}
	}
	tau_str_free(&path);
	tau_str_free(&config);
	return rc;
}

int tau_trust_store_get(const char *agent_dir, const char *cwd, bool *trusted, bool *found,
						tau_err *err) {
	tau_str path;
	yyjson_doc *doc = NULL;
	bool exists = false;
	int rc;

	if (agent_dir == NULL || cwd == NULL || trusted == NULL || found == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "trust", "null trust store arguments");
		return TAU_ERR_INVALID;
	}
	*trusted = false;
	*found = false;
	tau_str_init(&path);
	rc = tau_path_join(&path, agent_dir, "trust.json", err);
	if (rc == TAU_OK) {
		rc = read_trust_doc(path.data, &doc, &exists, err);
	}
	if (rc == TAU_OK && exists) {
		rc = find_nearest_trust_entry(yyjson_doc_get_root(doc), cwd, trusted, found, err);
	}
	yyjson_doc_free(doc);
	tau_str_free(&path);
	return rc;
}

int tau_project_trust_resolve(const char *cwd, const char *agent_dir, bool has_override,
							  bool override_value, tau_default_project_trust default_trust,
							  bool *trusted, tau_err *err) {
	bool required = false;
	bool found = false;
	int rc;

	if (cwd == NULL || agent_dir == NULL || trusted == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "trust", "null trust arguments");
		return TAU_ERR_INVALID;
	}
	if (has_override) {
		*trusted = override_value;
		return TAU_OK;
	}
	rc = tau_project_trust_required(cwd, &required, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (!required) {
		*trusted = true;
		return TAU_OK;
	}
	rc = tau_trust_store_get(agent_dir, cwd, trusted, &found, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (found) {
		return TAU_OK;
	}
	switch (default_trust) {
	case TAU_PROJECT_TRUST_ALWAYS:
		*trusted = true;
		break;
	case TAU_PROJECT_TRUST_NEVER:
	case TAU_PROJECT_TRUST_ASK:
	default:
		*trusted = false;
		break;
	}
	return TAU_OK;
}
