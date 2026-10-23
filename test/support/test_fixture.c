#include "support/test_fixture.h"

#include <stdio.h>
#include <stdlib.h>

#ifndef TAU_TEST_FIXTURE_DIR
#error "TAU_TEST_FIXTURE_DIR must be defined by the build"
#endif

int tau_test_fixture_load(const char *name, char **data, size_t *len, tau_err *err) {
	char path[1024];
	FILE *file;
	long size;
	size_t read_len;
	char *buffer;

	if (name == NULL || data == NULL || len == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "test-fixture", "invalid parameters");
		return TAU_ERR_INVALID;
	}
	*data = NULL;
	*len = 0;
	if (snprintf(path, sizeof(path), "%s/%s", TAU_TEST_FIXTURE_DIR, name) < 0) {
		tau_err_set(err, TAU_ERR_INVALID, "test-fixture", "fixture path is too long");
		return TAU_ERR_INVALID;
	}
	file = fopen(path, "rb");
	if (file == NULL) {
		tau_err_set_errno(err, "test-fixture", path);
		return TAU_ERR_IO;
	}
	if (fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 ||
		fseek(file, 0, SEEK_SET) != 0) {
		tau_err_set_errno(err, "test-fixture", "failed to seek fixture");
		(void)fclose(file);
		return TAU_ERR_IO;
	}
	buffer = (char *)malloc((size_t)size + 1);
	if (buffer == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "test-fixture", "out of memory");
		(void)fclose(file);
		return TAU_ERR_NOMEM;
	}
	read_len = fread(buffer, 1, (size_t)size, file);
	if (read_len != (size_t)size) {
		tau_err_set(err, TAU_ERR_IO, "test-fixture", "short read");
		free(buffer);
		(void)fclose(file);
		return TAU_ERR_IO;
	}
	(void)fclose(file);
	buffer[size] = '\0';
	*data = buffer;
	*len = (size_t)size;
	return TAU_OK;
}
