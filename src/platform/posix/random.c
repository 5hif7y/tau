#include "platform/random.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

int tau_random_bytes(void *buffer, size_t len, tau_err *err) {
	unsigned char *bytes = (unsigned char *)buffer;
	size_t offset = 0;
	int fd;

	if (buffer == NULL && len != 0) {
		tau_err_set(err, TAU_ERR_INVALID, "random", "null buffer");
		return TAU_ERR_INVALID;
	}
	if (len == 0) {
		return TAU_OK;
	}
	fd = open("/dev/urandom", O_RDONLY);
	if (fd < 0) {
		tau_err_set_errno(err, "random", "open /dev/urandom");
		return TAU_ERR_IO;
	}
	while (offset < len) {
		ssize_t got = read(fd, bytes + offset, len - offset);

		if (got < 0) {
			if (errno == EINTR) {
				continue;
			}
			tau_err_set_errno(err, "random", "read /dev/urandom");
			(void)close(fd);
			return TAU_ERR_IO;
		}
		if (got == 0) {
			tau_err_set(err, TAU_ERR_IO, "random", "unexpected EOF reading /dev/urandom");
			(void)close(fd);
			return TAU_ERR_IO;
		}
		offset += (size_t)got;
	}
	(void)close(fd);
	return TAU_OK;
}
