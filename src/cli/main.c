#include <stdio.h>
#include <string.h>

#include "ai/model.h"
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
			"Commands:\n"
			"  models list  List built-in models\n"
			"\n"
			"Milestone M2: AI types, catalog, auth, and faux provider.\n",
			TAU_VERSION);
}

static int cmd_models(int argc, char **argv) {
	size_t i;

	if (argc != 3 || strcmp(argv[2], "list") != 0) {
		fprintf(stderr, "usage: tau models list\n");
		return 2;
	}
	for (i = 0; i < tau_ai_catalog_count(); i++) {
		const tau_ai_model *model = tau_ai_catalog_at(i);
		printf("%s/%s\t%s\tcontext=%u\tmax=%u\treasoning=%s\n", model->provider, model->id,
			   model->name, (unsigned)model->context_window, (unsigned)model->max_tokens,
			   model->reasoning ? "yes" : "no");
	}
	return 0;
}

int main(int argc, char **argv) {
	int i;

	tau_log_init_from_env();
	if (argc >= 2 && strcmp(argv[1], "models") == 0) {
		return cmd_models(argc, argv);
	}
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
