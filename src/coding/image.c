#include "coding/image.h"

#include "stb_image.h"
#include "stb_image_resize2.h"
#include "stb_image_write.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAU_IMAGE_DEFAULT_MAX_WIDTH 2000u
#define TAU_IMAGE_DEFAULT_MAX_HEIGHT 2000u
#define TAU_IMAGE_DEFAULT_MAX_BYTES ((size_t)4718592)
#define TAU_IMAGE_DEFAULT_JPEG_QUALITY 80u
#define TAU_IMAGE_MAX_PIXELS ((uint64_t)25000000)

typedef struct {
	unsigned char *data;
	size_t len;
	size_t cap;
	bool failed;
} encode_buffer;

void tau_image_resize_options_init(tau_image_resize_options *options) {
	if (options == NULL) {
		return;
	}
	options->max_width = TAU_IMAGE_DEFAULT_MAX_WIDTH;
	options->max_height = TAU_IMAGE_DEFAULT_MAX_HEIGHT;
	options->max_bytes = TAU_IMAGE_DEFAULT_MAX_BYTES;
	options->jpeg_quality = TAU_IMAGE_DEFAULT_JPEG_QUALITY;
}

void tau_image_result_init(tau_image_result *result) {
	if (result == NULL) {
		return;
	}
	memset(result, 0, sizeof(*result));
}

void tau_image_result_free(tau_image_result *result) {
	if (result == NULL) {
		return;
	}
	free(result->data);
	free(result->mime_type);
	free(result->hint);
	memset(result, 0, sizeof(*result));
}

static char *dup_string(const char *text, tau_err *err) {
	size_t len;
	char *copy;

	if (text == NULL) {
		return NULL;
	}
	len = strlen(text);
	copy = (char *)malloc(len + 1);
	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "image", "out of memory");
		return NULL;
	}
	memcpy(copy, text, len + 1);
	return copy;
}

static size_t base64_size(size_t len) {
	size_t groups;

	if (len > SIZE_MAX - 2) {
		return SIZE_MAX;
	}
	groups = (len + 2) / 3;
	if (groups > SIZE_MAX / 4) {
		return SIZE_MAX;
	}
	return groups * 4;
}

static bool normalize_mime(const char *mime, char *out, size_t cap) {
	size_t len = 0;
	size_t start = 0;
	size_t i;

	if (mime == NULL || cap == 0) {
		return false;
	}
	while (mime[len] != '\0' && mime[len] != ';') {
		if (len + 1 >= cap) {
			return false;
		}
		out[len] = (char)tolower((unsigned char)mime[len]);
		len++;
	}
	out[len] = '\0';
	while (start < len && isspace((unsigned char)out[start])) {
		start++;
	}
	while (len > start && isspace((unsigned char)out[len - 1])) {
		len--;
	}
	if (start != 0) {
		for (i = 0; i < len - start; i++) {
			out[i] = out[start + i];
		}
		len -= start;
		out[len] = '\0';
	} else {
		out[len] = '\0';
	}
	if (strcmp(out, "image/jpg") == 0) {
		memcpy(out, "image/jpeg", sizeof("image/jpeg"));
	}
	return out[0] != '\0';
}

static bool mime_supported(const char *mime) {
	return strcmp(mime, "image/png") == 0 || strcmp(mime, "image/jpeg") == 0 ||
		   strcmp(mime, "image/gif") == 0 || strcmp(mime, "image/webp") == 0 ||
		   strcmp(mime, "image/bmp") == 0 || strcmp(mime, "image/x-ms-bmp") == 0;
}

static uint32_t read_le24(const unsigned char *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
}

static uint32_t read_le32(const unsigned char *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
		   ((uint32_t)p[3] << 24);
}

static uint16_t read_le16(const unsigned char *p) {
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_be32(const unsigned char *p) {
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) |
		   (uint32_t)p[3];
}

static bool starts_with(const unsigned char *data, size_t len, const unsigned char *prefix,
						size_t prefix_len) {
	return len >= prefix_len && memcmp(data, prefix, prefix_len) == 0;
}

static bool starts_with_ascii(const unsigned char *data, size_t len, size_t offset,
							  const char *text) {
	size_t text_len = strlen(text);

	return len >= offset + text_len && memcmp(data + offset, text, text_len) == 0;
}

static bool png_animated(const unsigned char *data, size_t len) {
	size_t offset = 8;

	while (offset + 8 <= len) {
		uint32_t chunk_len = read_be32(data + offset);

		if (starts_with_ascii(data, len, offset + 4, "acTL")) {
			return true;
		}
		if (starts_with_ascii(data, len, offset + 4, "IDAT")) {
			return false;
		}
		if (chunk_len > len - offset - 8 || chunk_len > SIZE_MAX - offset - 12) {
			return false;
		}
		offset += 8 + chunk_len + 4;
	}
	return false;
}

static bool bmp_valid(const unsigned char *data, size_t len) {
	uint32_t declared_file_size;
	uint32_t pixel_offset;
	uint32_t dib_size;
	uint16_t planes;
	uint16_t bits;

	if (len < 26) {
		return false;
	}
	declared_file_size = read_le32(data + 2);
	pixel_offset = read_le32(data + 10);
	dib_size = read_le32(data + 14);
	if (declared_file_size != 0 && declared_file_size < 26) {
		return false;
	}
	if (pixel_offset < 14 + dib_size) {
		return false;
	}
	if (declared_file_size != 0 && pixel_offset >= declared_file_size) {
		return false;
	}
	if (dib_size == 12) {
		planes = read_le16(data + 22);
		bits = read_le16(data + 24);
	} else if (dib_size >= 40 && dib_size <= 124) {
		if (len < 30) {
			return false;
		}
		planes = read_le16(data + 26);
		bits = read_le16(data + 28);
	} else {
		return false;
	}
	return planes == 1 && (bits == 1 || bits == 4 || bits == 8 || bits == 16 || bits == 24 ||
						   bits == 32);
}

const char *tau_image_detect_mime(const void *data, size_t len) {
	const unsigned char *bytes = (const unsigned char *)data;
	static const unsigned char png_signature[8] = {0x89, 0x50, 0x4e, 0x47,
												   0x0d, 0x0a, 0x1a, 0x0a};

	if (bytes == NULL || len == 0) {
		return NULL;
	}
	if (starts_with(bytes, len, (const unsigned char *)"\xff\xd8\xff", 3)) {
		return len >= 4 && bytes[3] == 0xf7 ? NULL : "image/jpeg";
	}
	if (starts_with(bytes, len, png_signature, sizeof(png_signature))) {
		if (len >= 16 && read_be32(bytes + 8) == 13 && starts_with_ascii(bytes, len, 12, "IHDR") &&
			!png_animated(bytes, len)) {
			return "image/png";
		}
		return NULL;
	}
	if (starts_with_ascii(bytes, len, 0, "GIF87a") || starts_with_ascii(bytes, len, 0, "GIF89a")) {
		return "image/gif";
	}
	if (starts_with_ascii(bytes, len, 0, "RIFF") && starts_with_ascii(bytes, len, 8, "WEBP")) {
		return "image/webp";
	}
	if (starts_with_ascii(bytes, len, 0, "BM") && bmp_valid(bytes, len)) {
		return "image/bmp";
	}
	return NULL;
}

static bool webp_dimensions(const unsigned char *data, size_t len, uint32_t *width,
							uint32_t *height) {
	const unsigned char *chunk;
	const unsigned char *end;

	if (len < 12 || memcmp(data, "RIFF", 4) != 0 || memcmp(data + 8, "WEBP", 4) != 0) {
		return false;
	}
	chunk = data + 12;
	end = data + len;
	while ((size_t)(end - chunk) >= 8) {
		uint32_t size = read_le32(chunk + 4);
		const unsigned char *payload = chunk + 8;

		if ((size_t)(end - payload) < (size_t)size) {
			return false;
		}
		if (memcmp(chunk, "VP8X", 4) == 0 && size >= 10) {
			*width = 1u + read_le24(payload + 4);
			*height = 1u + read_le24(payload + 7);
			return *width != 0 && *height != 0;
		}
		if (memcmp(chunk, "VP8 ", 4) == 0 && size >= 10) {
			if (payload[3] == 0x9d && payload[4] == 0x01 && payload[5] == 0x2a) {
				*width = ((uint32_t)payload[6] | ((uint32_t)payload[7] << 8)) & 0x3fffu;
				*height = ((uint32_t)payload[8] | ((uint32_t)payload[9] << 8)) & 0x3fffu;
				return *width != 0 && *height != 0;
			}
		}
		if (memcmp(chunk, "VP8L", 4) == 0 && size >= 5) {
			uint32_t bits;
			if (payload[0] != 0x2f) {
				return false;
			}
			bits = read_le32(payload + 1);
			*width = (bits & 0x3fffu) + 1u;
			*height = ((bits >> 14) & 0x3fffu) + 1u;
			return true;
		}
		{
			size_t next = (size_t)(payload - data) + (size_t)size;
			if ((size & 1u) != 0) {
				if (next >= len) {
					break;
				}
				next++;
			}
			chunk = data + next;
		}
	}
	return false;
}

static void encode_write(void *context, void *data, int size) {
	encode_buffer *buffer = (encode_buffer *)context;
	size_t need;
	size_t cap;
	unsigned char *grown;

	if (buffer->failed || size <= 0) {
		return;
	}
	if ((size_t)size > SIZE_MAX - buffer->len) {
		buffer->failed = true;
		return;
	}
	need = buffer->len + (size_t)size;
	if (need > buffer->cap) {
		cap = buffer->cap != 0 ? buffer->cap : 4096;
		while (cap < need) {
			if (cap > SIZE_MAX / 2) {
				cap = need;
				break;
			}
			cap *= 2;
		}
		grown = (unsigned char *)realloc(buffer->data, cap);
		if (grown == NULL) {
			buffer->failed = true;
			return;
		}
		buffer->data = grown;
		buffer->cap = cap;
	}
	memcpy(buffer->data + buffer->len, data, (size_t)size);
	buffer->len = need;
}

static void encode_buffer_free(encode_buffer *buffer) {
	free(buffer->data);
	memset(buffer, 0, sizeof(*buffer));
}

static bool encoded_fits(const encode_buffer *buffer, size_t max_bytes) {
	size_t encoded;

	if (buffer->failed || buffer->data == NULL || buffer->len == 0) {
		return false;
	}
	encoded = base64_size(buffer->len);
	return encoded < max_bytes;
}

static char *make_hint(bool converted, const char *from_mime, const char *to_mime,
					   bool resized, uint32_t original_width, uint32_t original_height,
					   uint32_t width, uint32_t height, tau_err *err) {
	char buffer[512];
	size_t used = 0;

	if (converted && from_mime != NULL && to_mime != NULL && strcmp(from_mime, to_mime) != 0) {
		int written = snprintf(buffer, sizeof(buffer), "[Image converted from %s to %s.]",
							   from_mime, to_mime);
		if (written < 0) {
			return NULL;
		}
		used = (size_t)written < sizeof(buffer) ? (size_t)written : sizeof(buffer) - 1;
	}
	if (resized) {
		double scale = (double)original_width / (double)width;
		int written;
		if (used != 0 && used + 1 < sizeof(buffer)) {
			buffer[used++] = '\n';
			buffer[used] = '\0';
		}
		written = snprintf(buffer + used, sizeof(buffer) - used,
						   "[Image: original %ux%u, displayed at %ux%u. Multiply coordinates by "
						   "%.2f to map to original image.]",
						   (unsigned)original_width, (unsigned)original_height, (unsigned)width,
						   (unsigned)height, scale);
		if (written < 0) {
			return NULL;
		}
		used += (size_t)written < sizeof(buffer) - used ? (size_t)written : sizeof(buffer) - used - 1;
	}
	if (used == 0) {
		return NULL;
	}
	buffer[sizeof(buffer) - 1] = '\0';
	return dup_string(buffer, err);
}

static int set_result(tau_image_result *result, encode_buffer *encoded, const char *mime,
					  uint32_t original_width, uint32_t original_height, uint32_t width,
					  uint32_t height, bool resized, bool converted, const char *from_mime,
					  tau_err *err) {
	char *mime_copy = dup_string(mime, err);
	char *hint;

	if (mime_copy == NULL) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	hint = make_hint(converted, from_mime, mime, resized, original_width, original_height,
					 width, height, err);
	if (err != NULL && err->code != TAU_OK) {
		free(mime_copy);
		return err->code;
	}
	result->data = encoded->data;
	result->data_len = encoded->len;
	encoded->data = NULL;
	encoded->len = 0;
	encoded->cap = 0;
	result->mime_type = mime_copy;
	result->original_width = original_width;
	result->original_height = original_height;
	result->width = width;
	result->height = height;
	result->was_resized = resized;
	result->hint = hint;
	return TAU_OK;
}

static int copy_passthrough(const void *data, size_t len, const char *mime, uint32_t width,
							uint32_t height, tau_image_result *result, tau_err *err) {
	unsigned char *copy = (unsigned char *)malloc(len != 0 ? len : 1);

	if (copy == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "image", "out of memory");
		return TAU_ERR_NOMEM;
	}
	if (len != 0) {
		memcpy(copy, data, len);
	}
	result->data = copy;
	result->data_len = len;
	result->mime_type = dup_string(mime, err);
	if (result->mime_type == NULL) {
		tau_image_result_free(result);
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	result->original_width = width;
	result->original_height = height;
	result->width = width;
	result->height = height;
	result->was_resized = false;
	result->hint = NULL;
	return TAU_OK;
}

static int resize_and_encode(const unsigned char *pixels, uint32_t original_width,
							 uint32_t original_height, const char *from_mime,
							 const tau_image_resize_options *options,
							 tau_image_result *result, tau_err *err) {
	uint32_t width = original_width;
	uint32_t height = original_height;
	unsigned char *resized;
	int qualities[5];
	size_t quality_count = 0;
	unsigned quality;
	bool converted = strcmp(from_mime, "image/bmp") == 0 ||
					 strcmp(from_mime, "image/x-ms-bmp") == 0;

	if (width > options->max_width) {
		height = (uint32_t)(((uint64_t)height * options->max_width + width / 2) / width);
		width = options->max_width;
	}
	if (height > options->max_height) {
		width = (uint32_t)(((uint64_t)width * options->max_height + height / 2) / height);
		height = options->max_height;
	}
	if (width == 0) {
		width = 1;
	}
	if (height == 0) {
		height = 1;
	}

	qualities[quality_count++] = (int)options->jpeg_quality;
	for (quality = 85; quality >= 40 && quality_count < sizeof(qualities) / sizeof(qualities[0]);
		 quality -= 15) {
		size_t i;
		bool seen = false;
		for (i = 0; i < quality_count; i++) {
			if (qualities[i] == (int)quality) {
				seen = true;
				break;
			}
		}
		if (!seen) {
			qualities[quality_count++] = (int)quality;
		}
	}

	resized = (unsigned char *)malloc((size_t)width * height * 4u);
	if (resized == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "image", "out of memory");
		return TAU_ERR_NOMEM;
	}

	for (;;) {
		encode_buffer encoded;
		size_t q;
		bool ok;

		if (stbir_resize_uint8_srgb(pixels, (int)original_width, (int)original_height, 0, resized,
									(int)width, (int)height, 0, STBIR_RGBA) == NULL) {
			free(resized);
			tau_err_set(err, TAU_ERR_INVALID, "image", "failed to resize image");
			return TAU_ERR_INVALID;
		}

		memset(&encoded, 0, sizeof(encoded));
		ok = stbi_write_png_to_func(encode_write, &encoded, (int)width, (int)height, 4, resized,
									(int)width * 4) != 0;
		if (ok && encoded_fits(&encoded, options->max_bytes)) {
			int rc = set_result(result, &encoded, "image/png", original_width, original_height,
								width, height, width != original_width || height != original_height,
								converted, from_mime, err);
			encode_buffer_free(&encoded);
			free(resized);
			return rc;
		}
		encode_buffer_free(&encoded);

		for (q = 0; q < quality_count; q++) {
			memset(&encoded, 0, sizeof(encoded));
			ok = stbi_write_jpg_to_func(encode_write, &encoded, (int)width, (int)height, 4, resized,
										qualities[q]) != 0;
			if (ok && encoded_fits(&encoded, options->max_bytes)) {
				int rc = set_result(result, &encoded, "image/jpeg", original_width, original_height,
									width, height,
									width != original_width || height != original_height, converted,
									from_mime, err);
				encode_buffer_free(&encoded);
				free(resized);
				return rc;
			}
			encode_buffer_free(&encoded);
		}

		if (width == 1 && height == 1) {
			break;
		}
		if (width >= height) {
			uint32_t next_width = width > 1 ? width * 3u / 4u : 1u;
			if (next_width == 0) {
				next_width = 1;
			}
			height = (uint32_t)(((uint64_t)height * next_width + width / 2) / width);
			if (height == 0) {
				height = 1;
			}
			width = next_width;
		} else {
			uint32_t next_height = height > 1 ? height * 3u / 4u : 1u;
			if (next_height == 0) {
				next_height = 1;
			}
			width = (uint32_t)(((uint64_t)width * next_height + height / 2) / height);
			if (width == 0) {
				width = 1;
			}
			height = next_height;
		}
		{
			unsigned char *next = (unsigned char *)realloc(resized, (size_t)width * height * 4u);
			if (next == NULL) {
				free(resized);
				tau_err_set(err, TAU_ERR_NOMEM, "image", "out of memory");
				return TAU_ERR_NOMEM;
			}
			resized = next;
		}
	}

	free(resized);
	tau_err_set(err, TAU_ERR_INVALID, "image",
				"image could not be resized below the inline image size limit");
	return TAU_ERR_INVALID;
}

int tau_image_process(const void *data, size_t len, const char *mime_type,
					  const tau_image_resize_options *options, tau_image_result *result,
					  tau_err *err) {
	tau_image_resize_options defaults;
	char mime[64];
	uint32_t width = 0;
	uint32_t height = 0;
	bool is_bmp;
	bool is_webp;
	unsigned char *pixels;
	int info_width = 0;
	int info_height = 0;
	int components = 0;
	int rc;

	tau_err_clear(err);
	if (result == NULL || data == NULL || len == 0 || mime_type == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "image", "null or empty image input");
		return TAU_ERR_INVALID;
	}
	tau_image_result_init(result);
	if (!normalize_mime(mime_type, mime, sizeof(mime)) || !mime_supported(mime)) {
		tau_err_set(err, TAU_ERR_UNSUPPORTED, "image", "unsupported image mime type '%s'",
					mime_type);
		return TAU_ERR_UNSUPPORTED;
	}
	if (options != NULL) {
		defaults = *options;
	} else {
		tau_image_resize_options_init(&defaults);
	}
	if (defaults.max_width == 0) {
		defaults.max_width = TAU_IMAGE_DEFAULT_MAX_WIDTH;
	}
	if (defaults.max_height == 0) {
		defaults.max_height = TAU_IMAGE_DEFAULT_MAX_HEIGHT;
	}
	if (defaults.max_bytes == 0) {
		defaults.max_bytes = TAU_IMAGE_DEFAULT_MAX_BYTES;
	}
	if (defaults.jpeg_quality == 0 || defaults.jpeg_quality > 100) {
		defaults.jpeg_quality = TAU_IMAGE_DEFAULT_JPEG_QUALITY;
	}

	is_bmp = strcmp(mime, "image/bmp") == 0 || strcmp(mime, "image/x-ms-bmp") == 0;
	is_webp = strcmp(mime, "image/webp") == 0;
	if (len > (size_t)INT_MAX) {
		tau_err_set(err, TAU_ERR_INVALID, "image", "image is too large");
		return TAU_ERR_INVALID;
	}

	if (is_webp) {
		if (!webp_dimensions((const unsigned char *)data, len, &width, &height)) {
			tau_err_set(err, TAU_ERR_INVALID, "image", "invalid WebP image");
			return TAU_ERR_INVALID;
		}
	} else if (!stbi_info_from_memory((const unsigned char *)data, (int)len, &info_width,
									 &info_height, &components)) {
		tau_err_set(err, TAU_ERR_INVALID, "image", "invalid or unsupported image data");
		return TAU_ERR_INVALID;
	} else {
		width = (uint32_t)info_width;
		height = (uint32_t)info_height;
	}
	if (width == 0 || height == 0) {
		tau_err_set(err, TAU_ERR_INVALID, "image", "image has invalid dimensions");
		return TAU_ERR_INVALID;
	}
	if ((uint64_t)width * (uint64_t)height > TAU_IMAGE_MAX_PIXELS) {
		tau_err_set(err, TAU_ERR_INVALID, "image", "image dimensions are too large");
		return TAU_ERR_INVALID;
	}

	if (!is_bmp && width <= defaults.max_width && height <= defaults.max_height &&
		base64_size(len) < defaults.max_bytes) {
		return copy_passthrough(data, len, mime, width, height, result, err);
	}
	if (is_webp) {
		tau_err_set(err, TAU_ERR_UNSUPPORTED, "image",
					"WebP image exceeds the inline limits and cannot be resized");
		return TAU_ERR_UNSUPPORTED;
	}

	info_width = 0;
	info_height = 0;
	pixels = stbi_load_from_memory((const unsigned char *)data, (int)len, &info_width,
								   &info_height, &components, 4);
	if (pixels == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "image", "could not decode image");
		return TAU_ERR_INVALID;
	}
	width = (uint32_t)info_width;
	height = (uint32_t)info_height;
	rc = resize_and_encode(pixels, width, height, mime, &defaults, result, err);
	free(pixels);
	return rc;
}
