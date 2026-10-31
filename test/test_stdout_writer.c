#include "platform/stdout_writer.h"

#include "test.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void) {
	char path[] = "/tmp/tau-stdout-writer-XXXXXX";
	char content[64];
	tau_stdout_writer *writer = NULL;
	tau_err err;
	FILE *file;
	int fd;
	int saved;
	int rc;

	tau_err_clear(&err);
	fd = mkstemp(path);
	TAU_CHECK(fd >= 0);
	saved = dup(STDOUT_FILENO);
	TAU_CHECK(saved >= 0);
	(void)fflush(stdout);
	TAU_CHECK_INT_EQ(dup2(fd, STDOUT_FILENO), STDOUT_FILENO);

	rc = tau_stdout_writer_new(&writer, &err);
	TAU_CHECK_INT_EQ(rc, TAU_OK);
	if (rc == TAU_OK) {
		TAU_CHECK_INT_EQ(tau_stdout_writer_write(writer, "hello", 5, &err), TAU_OK);
		TAU_CHECK_INT_EQ(tau_stdout_writer_write(writer, " world\n", 7, &err), TAU_OK);
		TAU_CHECK_INT_EQ(tau_stdout_writer_close(writer, &err), TAU_OK);
	}

	(void)fflush(stdout);
	TAU_CHECK_INT_EQ(dup2(saved, STDOUT_FILENO), STDOUT_FILENO);
	close(saved);
	close(fd);

	file = fopen(path, "rb");
	TAU_CHECK(file != NULL);
	if (file != NULL) {
		size_t len = fread(content, 1, sizeof(content) - 1, file);

		content[len] = '\0';
		TAU_CHECK_STR_EQ(content, "hello world\n");
		(void)fclose(file);
	}
	(void)unlink(path);

	TAU_CHECK_INT_EQ(tau_stdout_writer_new(NULL, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_stdout_writer_write(NULL, "x", 1, &err), TAU_ERR_INVALID);
	TAU_CHECK_INT_EQ(tau_stdout_writer_close(NULL, &err), TAU_OK);
	TAU_TEST_REPORT("test_stdout_writer");
}
