#include "coding/attachments.h"

#include <stdlib.h>
#include <string.h>

#include "coding/image.h"
#include "core/buf.h"
#include "core/str.h"
#include "core/utf8.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "platform/time.h"

static void image_options(const tau_ai_model *model, tau_image_resize_options *options) {
	tau_image_resize_options_init(options);
	if (model == NULL) {
		return;
	}
	if (model->image_max_width != 0) {
		options->max_width = model->image_max_width;
	}
	if (model->image_max_height != 0) {
		options->max_height = model->image_max_height;
	}
	if (model->image_max_bytes != 0) {
		options->max_bytes = model->image_max_bytes;
	}
	if (model->image_jpeg_quality != 0) {
		options->jpeg_quality = model->image_jpeg_quality;
	}
}

static int resolve_path(const char *cwd, const char *path, tau_str *out, tau_err *err) {
	tau_str expanded;
	int rc;

	tau_str_init(&expanded);
	rc = tau_path_expand_tilde(path, &expanded, err);
	if (rc == TAU_OK) {
		rc = tau_path_join(out, cwd, tau_str_cstr(&expanded), err);
	}
	tau_str_free(&expanded);
	return rc;
}

static int append_file_start(tau_str *text, const char *path, tau_err *err) {
	int rc = tau_str_append_cstr(text, "<file name=\"", err);

	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(text, path, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(text, "\">", err);
	}
	return rc;
}

static int append_file_end(tau_str *text, tau_err *err) {
	return tau_str_append_cstr(text, "</file>\n", err);
}

static int append_utf8_sanitized(tau_str *text, const unsigned char *data, size_t len,
								 tau_err *err) {
	size_t offset = 0;
	int rc = TAU_OK;

	if (len >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf) {
		offset = 3;
	}
	while (offset < len && rc == TAU_OK) {
		uint32_t codepoint = 0;
		size_t consumed = 0;

		if (tau_utf8_decode((const char *)data + offset, len - offset, &codepoint,
							&consumed) == TAU_OK) {
			rc = tau_str_append(text, (const char *)data + offset, consumed, err);
			offset += consumed;
		} else {
			rc = tau_str_append_cstr(text, "\xef\xbf\xbd", err);
			offset++;
		}
	}
	return rc;
}

static int append_text_file(tau_str *text, const char *path, const unsigned char *data,
							size_t len, tau_err *err) {
	int rc = append_file_start(text, path, err);

	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(text, "\n", err);
	}
	if (rc == TAU_OK) {
		rc = append_utf8_sanitized(text, data, len, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(text, "\n", err);
	}
	if (rc == TAU_OK) {
		rc = append_file_end(text, err);
	}
	return rc;
}

static int append_image_file(tau_str *text, const char *path, const char *hint, tau_err *err) {
	int rc = append_file_start(text, path, err);

	if (rc == TAU_OK && hint != NULL) {
		rc = tau_str_append_cstr(text, hint, err);
	}
	if (rc == TAU_OK) {
		rc = append_file_end(text, err);
	}
	return rc;
}

static int append_omitted_image(tau_str *text, const char *path, const char *message,
								tau_err *err) {
	int rc = append_file_start(text, path, err);

	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(text, "[Image omitted: ", err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(text, message != NULL ? message : "invalid image", err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(text, "]", err);
	}
	if (rc == TAU_OK) {
		rc = append_file_end(text, err);
	}
	return rc;
}

int tau_attachments_build_message(const char *cwd, const char *const *paths, size_t path_count,
								  const tau_ai_model *model, const char *prompt,
								  tau_ai_message *message, tau_err *err) {
	tau_image_resize_options options;
	tau_str text;
	tau_ai_content *text_content;
	size_t i;
	int rc;

	if (cwd == NULL || message == NULL || (paths == NULL && path_count != 0)) {
		tau_err_set(err, TAU_ERR_INVALID, "attachments", "invalid attachment input");
		return TAU_ERR_INVALID;
	}
	tau_ai_message_init(message, TAU_AI_ROLE_USER, (int64_t)tau_wall_ms());
	text_content = tau_ai_message_add(message, TAU_AI_CONTENT_TEXT, err);
	if (text_content == NULL) {
		tau_ai_message_free(message);
		return err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
	}
	rc = tau_ai_content_set_text(text_content, "", 0, err);
	if (rc != TAU_OK) {
		tau_ai_message_free(message);
		return rc;
	}

	tau_str_init(&text);
	image_options(model, &options);
	for (i = 0; i < path_count && rc == TAU_OK; i++) {
		tau_str resolved;
		tau_buf data;
		const char *mime;

		tau_str_init(&resolved);
		tau_buf_init(&data);
		rc = resolve_path(cwd, paths[i], &resolved, err);
		if (rc == TAU_OK && !tau_fs_exists(resolved.data)) {
			tau_err_set(err, TAU_ERR_IO, "attachments", "File not found: %s",
						resolved.data != NULL ? resolved.data : paths[i]);
			rc = TAU_ERR_IO;
		}
		if (rc == TAU_OK && tau_fs_is_dir(resolved.data)) {
			tau_err_set(err, TAU_ERR_IO, "attachments", "File is a directory: %s",
						resolved.data);
			rc = TAU_ERR_IO;
		}
		if (rc == TAU_OK) {
			rc = tau_fs_read_file(resolved.data, &data, err);
		}
		if (rc == TAU_OK && data.len == 0) {
			tau_buf_free(&data);
			tau_str_free(&resolved);
			continue;
		}
		mime = rc == TAU_OK ? tau_image_detect_mime(data.data, data.len) : NULL;
		if (rc == TAU_OK && mime != NULL) {
			tau_image_result processed;
			tau_ai_content *image;

			tau_image_result_init(&processed);
			rc = tau_image_process(data.data, data.len, mime, &options, &processed, err);
			if (rc != TAU_OK) {
				if (rc != TAU_ERR_NOMEM) {
					int append_rc = append_omitted_image(
						&text, resolved.data, err != NULL ? err->message : NULL, err);

					if (append_rc == TAU_OK) {
						tau_err_clear(err);
						rc = TAU_OK;
					} else {
						rc = append_rc;
					}
				}
			} else {
				image = tau_ai_message_add(message, TAU_AI_CONTENT_IMAGE, err);
				if (image == NULL) {
					rc = err != NULL && err->code != TAU_OK ? err->code : TAU_ERR_NOMEM;
				} else {
					rc = tau_ai_content_set_image(image, processed.mime_type, processed.data,
												  processed.data_len, err);
				}
				if (rc == TAU_OK) {
					rc = append_image_file(&text, resolved.data, processed.hint, err);
				}
			}
			tau_image_result_free(&processed);
		} else if (rc == TAU_OK) {
			rc = append_text_file(&text, resolved.data, data.data, data.len, err);
		}
		tau_buf_free(&data);
		tau_str_free(&resolved);
	}
	if (rc == TAU_OK && prompt != NULL) {
		rc = tau_str_append_cstr(&text, prompt, err);
	}
	if (rc == TAU_OK) {
		text_content = &message->content[0];
		rc = tau_ai_content_set_text(text_content, text.data != NULL ? text.data : "", text.len,
									 err);
	}
	tau_str_free(&text);
	if (rc != TAU_OK) {
		tau_ai_message_free(message);
	}
	return rc;
}
