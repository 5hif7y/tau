#include "core/sha256.h"

#include <string.h>

static const uint32_t sha256_k[64] = {
	0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
	0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
	0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
	0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
	0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
	0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
	0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
	0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
	0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
	0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
	0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static uint32_t rotr(uint32_t value, unsigned count) {
	return (value >> count) | (value << (32u - count));
}

static void sha256_transform(tau_sha256 *ctx, const unsigned char block[64]) {
	uint32_t words[64];
	uint32_t a;
	uint32_t b;
	uint32_t c;
	uint32_t d;
	uint32_t e;
	uint32_t f;
	uint32_t g;
	uint32_t h;
	size_t i;

	for (i = 0; i < 16; i++) {
		words[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
				   ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
	}
	for (i = 16; i < 64; i++) {
		uint32_t s0 = rotr(words[i - 15], 7) ^ rotr(words[i - 15], 18) ^ (words[i - 15] >> 3);
		uint32_t s1 = rotr(words[i - 2], 17) ^ rotr(words[i - 2], 19) ^ (words[i - 2] >> 10);

		words[i] = words[i - 16] + s0 + words[i - 7] + s1;
	}
	a = ctx->state[0];
	b = ctx->state[1];
	c = ctx->state[2];
	d = ctx->state[3];
	e = ctx->state[4];
	f = ctx->state[5];
	g = ctx->state[6];
	h = ctx->state[7];
	for (i = 0; i < 64; i++) {
		uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
		uint32_t ch = (e & f) ^ ((~e) & g);
		uint32_t temp1 = h + s1 + ch + sha256_k[i] + words[i];
		uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
		uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
		uint32_t temp2 = s0 + maj;

		h = g;
		g = f;
		f = e;
		e = d + temp1;
		d = c;
		c = b;
		b = a;
		a = temp1 + temp2;
	}
	ctx->state[0] += a;
	ctx->state[1] += b;
	ctx->state[2] += c;
	ctx->state[3] += d;
	ctx->state[4] += e;
	ctx->state[5] += f;
	ctx->state[6] += g;
	ctx->state[7] += h;
}

void tau_sha256_init(tau_sha256 *ctx) {
	static const uint32_t initial[8] = {
		0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
		0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
	};

	if (ctx == NULL) {
		return;
	}
	memcpy(ctx->state, initial, sizeof(initial));
	ctx->bitlen = 0;
	ctx->datalen = 0;
	memset(ctx->data, 0, sizeof(ctx->data));
}

void tau_sha256_update(tau_sha256 *ctx, const void *data, size_t len) {
	const unsigned char *bytes = (const unsigned char *)data;

	if (ctx == NULL || (data == NULL && len != 0)) {
		return;
	}
	ctx->bitlen += (uint64_t)len * 8u;
	while (len != 0) {
		size_t take = 64 - ctx->datalen;

		if (take > len) {
			take = len;
		}
		memcpy(ctx->data + ctx->datalen, bytes, take);
		ctx->datalen += take;
		bytes += take;
		len -= take;
		if (ctx->datalen == 64) {
			sha256_transform(ctx, ctx->data);
			ctx->datalen = 0;
		}
	}
}

void tau_sha256_final(tau_sha256 *ctx, unsigned char digest[32]) {
	uint64_t bitlen;
	size_t i;

	if (ctx == NULL || digest == NULL) {
		return;
	}
	bitlen = ctx->bitlen;
	ctx->data[ctx->datalen++] = 0x80u;
	if (ctx->datalen > 56) {
		while (ctx->datalen < 64) {
			ctx->data[ctx->datalen++] = 0;
		}
		sha256_transform(ctx, ctx->data);
		ctx->datalen = 0;
	}
	while (ctx->datalen < 56) {
		ctx->data[ctx->datalen++] = 0;
	}
	for (i = 0; i < 8; i++) {
		ctx->data[63 - i] = (unsigned char)(bitlen & 0xffu);
		bitlen >>= 8;
	}
	sha256_transform(ctx, ctx->data);
	for (i = 0; i < 8; i++) {
		digest[i * 4] = (unsigned char)((ctx->state[i] >> 24) & 0xffu);
		digest[i * 4 + 1] = (unsigned char)((ctx->state[i] >> 16) & 0xffu);
		digest[i * 4 + 2] = (unsigned char)((ctx->state[i] >> 8) & 0xffu);
		digest[i * 4 + 3] = (unsigned char)(ctx->state[i] & 0xffu);
	}
}

void tau_sha256_hex(const unsigned char digest[32], char out[65]) {
	static const char hex[] = "0123456789abcdef";
	size_t i;

	if (digest == NULL || out == NULL) {
		return;
	}
	for (i = 0; i < 32; i++) {
		out[i * 2] = hex[digest[i] >> 4];
		out[i * 2 + 1] = hex[digest[i] & 0x0fu];
	}
	out[64] = '\0';
}

void tau_sha256_sum(const void *data, size_t len, unsigned char digest[32]) {
	tau_sha256 ctx;

	tau_sha256_init(&ctx);
	tau_sha256_update(&ctx, data, len);
	tau_sha256_final(&ctx, digest);
}
