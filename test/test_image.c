#include "coding/image.h"
#include "support/test_fixture.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

static void test_passthrough_png(void) {
	tau_image_resize_options options;
	tau_image_result result;
	tau_err err;
	char *data = NULL;
	size_t len = 0;

	tau_image_resize_options_init(&options);
	TAU_CHECK_INT_EQ(options.max_width, 2000);
	TAU_CHECK_INT_EQ(options.max_height, 2000);
	TAU_CHECK_INT_EQ(options.max_bytes, 4718592);
	TAU_CHECK_INT_EQ(options.jpeg_quality, 80);

	TAU_CHECK_INT_EQ(tau_test_fixture_load("images/1x1.png", &data, &len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_image_process(data, len, "image/png", NULL, &result, &err), TAU_OK);
	TAU_CHECK_STR_EQ(result.mime_type, "image/png");
	TAU_CHECK_INT_EQ(result.original_width, 1);
	TAU_CHECK_INT_EQ(result.original_height, 1);
	TAU_CHECK_INT_EQ(result.width, 1);
	TAU_CHECK_INT_EQ(result.height, 1);
	TAU_CHECK(result.was_resized == false);
	TAU_CHECK(result.hint == NULL);
	TAU_CHECK_INT_EQ(result.data_len, len);
	TAU_CHECK_MEM_EQ(result.data, data, len);
	tau_image_result_free(&result);
	free(data);
}

static void test_mime_normalization(void) {
	tau_image_result result;
	tau_err err;
	char *data = NULL;
	size_t len = 0;

	TAU_CHECK_INT_EQ(tau_test_fixture_load("images/1x1.jpg", &data, &len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_image_process(data, len, "image/jpg; charset=binary", NULL, &result, &err),
					 TAU_OK);
	TAU_CHECK_STR_EQ(result.mime_type, "image/jpeg");
	TAU_CHECK_INT_EQ(result.data_len, len);
	TAU_CHECK_MEM_EQ(result.data, data, len);
	tau_image_result_free(&result);
	free(data);
}

static void test_resize_wide_png(void) {
	tau_image_result result;
	tau_err err;
	char *data = NULL;
	size_t len = 0;

	TAU_CHECK_INT_EQ(tau_test_fixture_load("images/wide.png", &data, &len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_image_process(data, len, "image/png", NULL, &result, &err), TAU_OK);
	TAU_CHECK_STR_EQ(result.mime_type, "image/png");
	TAU_CHECK_INT_EQ(result.original_width, 2001);
	TAU_CHECK_INT_EQ(result.original_height, 1);
	TAU_CHECK_INT_EQ(result.width, 2000);
	TAU_CHECK_INT_EQ(result.height, 1);
	TAU_CHECK(result.was_resized == true);
	TAU_CHECK(result.hint != NULL);
	TAU_CHECK(strstr(result.hint, "original 2001x1, displayed at 2000x1") != NULL);
	TAU_CHECK(result.data_len >= 8);
	TAU_CHECK_MEM_EQ(result.data, "\x89PNG\r\n\x1a\n", 8);
	tau_image_result_free(&result);
	free(data);
}

static void test_bmp_conversion(void) {
	tau_image_result result;
	tau_err err;
	char *data = NULL;
	size_t len = 0;

	TAU_CHECK_INT_EQ(tau_test_fixture_load("images/2x2.bmp", &data, &len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_image_process(data, len, "image/bmp", NULL, &result, &err), TAU_OK);
	TAU_CHECK_STR_EQ(result.mime_type, "image/png");
	TAU_CHECK_INT_EQ(result.original_width, 2);
	TAU_CHECK_INT_EQ(result.original_height, 2);
	TAU_CHECK_INT_EQ(result.width, 2);
	TAU_CHECK_INT_EQ(result.height, 2);
	TAU_CHECK(result.was_resized == false);
	TAU_CHECK(result.hint != NULL);
	TAU_CHECK(strstr(result.hint, "converted from image/bmp to image/png") != NULL);
	TAU_CHECK_MEM_EQ(result.data, "\x89PNG\r\n\x1a\n", 8);
	tau_image_result_free(&result);
	free(data);
}

static void test_webp_passthrough(void) {
	tau_image_result result;
	tau_err err;
	char *data = NULL;
	size_t len = 0;

	TAU_CHECK_INT_EQ(tau_test_fixture_load("images/1x1.webp", &data, &len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_image_process(data, len, "image/webp", NULL, &result, &err), TAU_OK);
	TAU_CHECK_STR_EQ(result.mime_type, "image/webp");
	TAU_CHECK_INT_EQ(result.original_width, 1);
	TAU_CHECK_INT_EQ(result.original_height, 1);
	TAU_CHECK_INT_EQ(result.width, 1);
	TAU_CHECK_INT_EQ(result.height, 1);
	TAU_CHECK(result.was_resized == false);
	TAU_CHECK(result.hint == NULL);
	TAU_CHECK_INT_EQ(result.data_len, len);
	TAU_CHECK_MEM_EQ(result.data, data, len);
	tau_image_result_free(&result);
	free(data);
}

static void test_webp_oversized(void) {
	tau_image_result result;
	tau_err err;
	char *data = NULL;
	size_t len = 0;

	TAU_CHECK_INT_EQ(tau_test_fixture_load("images/wide.webp", &data, &len, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_image_process(data, len, "image/webp", NULL, &result, &err),
					 TAU_ERR_UNSUPPORTED);
	TAU_CHECK(result.data == NULL);
	TAU_CHECK(result.hint == NULL);
	TAU_CHECK(strstr(err.message, "cannot be resized") != NULL);
	tau_image_result_free(&result);
	free(data);
}

static void test_limits_and_errors(void) {
	tau_image_resize_options options;
	tau_image_result result;
	tau_err err;
	char *data = NULL;
	size_t len = 0;
	const unsigned char invalid[] = {1, 2, 3, 4};

	TAU_CHECK_INT_EQ(tau_test_fixture_load("images/wide.png", &data, &len, &err), TAU_OK);
	tau_image_resize_options_init(&options);
	options.max_bytes = 1;
	TAU_CHECK_INT_EQ(tau_image_process(data, len, "image/png", &options, &result, &err),
					 TAU_ERR_INVALID);
	TAU_CHECK(result.data == NULL);
	TAU_CHECK(strstr(err.message, "inline image size limit") != NULL);
	tau_image_result_free(&result);
	free(data);

	TAU_CHECK_INT_EQ(tau_image_process(invalid, sizeof(invalid), "image/png", NULL, &result, &err),
					 TAU_ERR_INVALID);
	TAU_CHECK(result.data == NULL);
	tau_image_result_free(&result);

	TAU_CHECK_INT_EQ(tau_image_process(invalid, sizeof(invalid), "image/tiff", NULL, &result, &err),
					 TAU_ERR_UNSUPPORTED);
	tau_image_result_free(&result);

	TAU_CHECK_INT_EQ(tau_image_process(NULL, 0, "image/png", NULL, &result, &err), TAU_ERR_INVALID);
	tau_image_result_free(&result);
}

static void test_detect_mime(void) {
	static const struct {
		const char *fixture;
		const char *mime;
	} cases[] = {
		{"images/1x1.png", "image/png"},
		{"images/1x1.jpg", "image/jpeg"},
		{"images/1x1.gif", "image/gif"},
		{"images/1x1.webp", "image/webp"},
		{"images/2x2.bmp", "image/bmp"},
	};
	tau_err err;
	size_t i;

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		char *data = NULL;
		size_t len = 0;

		TAU_CHECK_INT_EQ(tau_test_fixture_load(cases[i].fixture, &data, &len, &err), TAU_OK);
		TAU_CHECK_STR_EQ(tau_image_detect_mime(data, len), cases[i].mime);
		free(data);
	}
	TAU_CHECK(tau_image_detect_mime("plain text", 10) == NULL);
	TAU_CHECK(tau_image_detect_mime(NULL, 0) == NULL);
	{
		const unsigned char jfif[] = {0xff, 0xd8, 0xff, 0xf7, 0x00};
		const unsigned char png_header[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
		unsigned char apng[41];

		memset(apng, 0, sizeof(apng));
		memcpy(apng, png_header, sizeof(png_header));
		apng[11] = 0x0d;
		memcpy(apng + 12, "IHDR", 4);
		memcpy(apng + 37, "acTL", 4);

		TAU_CHECK(tau_image_detect_mime(jfif, sizeof(jfif)) == NULL);
		TAU_CHECK(tau_image_detect_mime(png_header, sizeof(png_header)) == NULL);
		TAU_CHECK(tau_image_detect_mime(apng, sizeof(apng)) == NULL);
	}
}

int main(void) {
	test_passthrough_png();
	test_mime_normalization();
	test_resize_wide_png();
	test_bmp_conversion();
	test_webp_passthrough();
	test_webp_oversized();
	test_limits_and_errors();
	test_detect_mime();
	TAU_TEST_REPORT("test_image");
}
