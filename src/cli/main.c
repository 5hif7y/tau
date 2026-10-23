#include <stdio.h>
#include <string.h>

#include "core/log.h"

#ifndef TAU_VERSION
#define TAU_VERSION "0.0.0"
#endif

static void print_usage(FILE *out) {
	fprintf(out,
			"tau %s - native pi-compatible coding agent (non-interactive)\n"
			"\n"
			"Usage:\n"
			"  tau [options]\n"
			"\n"
			"Options:\n"
			"  --version    Print version and exit\n"
			"  --help       Print this help and exit\n"
			"\n"
			"Milestone M0: CLI and core runtime only.\n",
			TAU_VERSION);
}

int main(int argc, char **argv) {
	int i;

	tau_log_init_from_env();
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--version") == 0) {
			printf("tau %s\n", TAU_VERSION);
			return 0;
		}
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			print_usage(stdout);
			return 0;
		}
	}
	print_usage(stderr);
	return 2;
}
