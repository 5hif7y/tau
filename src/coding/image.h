#ifndef TAU_CODING_IMAGE_H
#define TAU_CODING_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

/*
 * pi applies a cache-safe resize profile before an image enters conversation
 * history. The defaults below match pi's conservative fallback profile.
 */
typedef struct {
	uint32_t max_width;
	uint32_t max_height;
	/* Maximum base64-encoded payload size in bytes. */
	size_t max_bytes;
	unsigned jpeg_quality;
} tau_image_resize_options;

typedef struct {
	/* Owned encoded image bytes. */
	unsigned char *data;
	size_t data_len;
	/* Owned MIME type of the encoded image. */
	char *mime_type;
	uint32_t original_width;
	uint32_t original_height;
	uint32_t width;
	uint32_t height;
	bool was_resized;
	/* Owned newline-separated hints for the model, or NULL. */
	char *hint;
} tau_image_result;

void tau_image_resize_options_init(tau_image_resize_options *options);
void tau_image_result_init(tau_image_result *result);
void tau_image_result_free(tau_image_result *result);

/*
 * Sniff the supported image MIME type from the leading bytes of a file.
 * Returns a static MIME string, or NULL when the bytes are not a supported
 * PNG, JPEG, GIF, WebP or BMP image. Animated PNG files are rejected, matching
 * pi's file attachment behavior.
 */
const char *tau_image_detect_mime(const void *data, size_t len);

/*
 * Normalize one image for a provider request. PNG, JPEG, GIF, WebP and BMP are
 * accepted. Images already within the dimensions and encoded size limits are
 * returned byte-for-byte with their MIME type normalized. BMP is converted to
 * PNG. Oversized PNG, JPEG, GIF and BMP images are resized and re-encoded,
 * trying PNG first and then JPEG qualities. WebP cannot be resized by the
 * vendored codec and is rejected when it exceeds the limits.
 *
 * The returned data and hint are owned by result and must be released with
 * tau_image_result_free(). On failure result is left initialized and err is
 * filled.
 */
int tau_image_process(const void *data, size_t len, const char *mime_type,
					  const tau_image_resize_options *options, tau_image_result *result,
					  tau_err *err);

#endif
