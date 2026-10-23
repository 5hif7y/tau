#ifndef TAU_CORE_SHA256_H
#define TAU_CORE_SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
	uint32_t state[8];
	uint64_t bitlen;
	unsigned char data[64];
	size_t datalen;
} tau_sha256;

void tau_sha256_init(tau_sha256 *ctx);
void tau_sha256_update(tau_sha256 *ctx, const void *data, size_t len);
void tau_sha256_final(tau_sha256 *ctx, unsigned char digest[32]);
void tau_sha256_hex(const unsigned char digest[32], char out[65]);
void tau_sha256_sum(const void *data, size_t len, unsigned char digest[32]);

#endif
