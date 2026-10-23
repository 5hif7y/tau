#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai/auth.h"
#include "ai/faux.h"
#include "ai/model.h"
#include "ai/provider.h"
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
			"  --version            Print version and exit\n"
			"  --help               Print this help and exit\n"
			"  -p, --print <prompt> Run one prompt and print the assistant text\n"
			"  --model <model>      provider/id[:thinking] (default: catalog default)\n"
			"  --system <text>      System prompt\n"
			"  --max-tokens <n>     Maximum output tokens\n"
			"  --api-key <key>      Explicit API key (otherwise auth.json or env)\n"
			"  --base-url <url>     Override the provider base URL\n"
			"  --faux-text <text>   Response text for the faux provider\n"
			"\n"
			"Commands:\n"
			"  models list          List built-in models\n"
			"\n"
			"Milestone M2: AI adapters, provider registry, auth file, and print mode.\n",
			TAU_VERSION);
}

typedef struct {
	bool failed;
	bool wrote;
	char last;
	tau_ai_stop_reason stop;
} print_output;

static void print_event(const tau_ai_event *event, void *ctx) {
	print_output *out = (print_output *)ctx;

	if (event->type == TAU_AI_EVENT_TEXT_DELTA && event->delta != NULL &&
		event->delta_len != 0) {
		if (fwrite(event->delta, 1, event->delta_len, stdout) != event->delta_len) {
			out->failed = true;
			return;
		}
		out->wrote = true;
		out->last = event->delta[event->delta_len - 1];
	} else if (event->type == TAU_AI_EVENT_ERROR) {
		out->failed = true;
		if (event->error != NULL && event->error->message[0] != '\0') {
			fprintf(stderr, "tau: %s\n", event->error->message);
		} else if (event->message != NULL && event->message->error_message != NULL) {
			fprintf(stderr, "tau: %s\n", event->message->error_message);
		}
	} else if (event->type == TAU_AI_EVENT_DONE) {
		out->stop = event->reason;
		if (event->reason == TAU_AI_STOP_ERROR || event->reason == TAU_AI_STOP_ABORTED) {
			out->failed = true;
		}
	}
}

static int parse_u32(const char *text, uint32_t *out) {
	char *end;
	unsigned long value;

	if (text == NULL || text[0] == '\0') {
		return 0;
	}
	errno = 0;
	value = strtoul(text, &end, 10);
	if (errno != 0 || end == text || *end != '\0' || value == 0 ||
		value > (unsigned long)UINT32_MAX) {
		return 0;
	}
	*out = (uint32_t)value;
	return 1;
}

static int cmd_print(int argc, char **argv) {
	const char *prompt = NULL;
	const char *model_text = NULL;
	const char *system_prompt = NULL;
	const char *api_key_opt = NULL;
	const char *base_url = NULL;
	const char *faux_text = NULL;
	const tau_ai_model *model_info;
	tau_ai_model_spec spec;
	tau_ai_auth auth;
	tau_ai_message user;
	tau_ai_faux faux;
	tau_ai_provider faux_provider;
	const tau_ai_provider *provider = NULL;
	tau_ai_request request;
	print_output out;
	tau_err err;
	char default_model[256];
	const char *api;
	const char *api_key = NULL;
	uint32_t max_tokens = 0;
	bool use_faux = false;
	bool user_ready = false;
	bool faux_ready = false;
	int exit_code = 1;
	int i;
	int rc;

	memset(&out, 0, sizeof(out));
	tau_ai_auth_init(&auth);
	tau_err_clear(&err);
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--print") == 0) {
			continue;
		}
		if (strcmp(argv[i], "--model") == 0 && i + 1 < argc) {
			model_text = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "--system") == 0 && i + 1 < argc) {
			system_prompt = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "--api-key") == 0 && i + 1 < argc) {
			api_key_opt = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "--base-url") == 0 && i + 1 < argc) {
			base_url = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "--faux-text") == 0 && i + 1 < argc) {
			faux_text = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "--max-tokens") == 0 && i + 1 < argc) {
			if (!parse_u32(argv[++i], &max_tokens)) {
				fprintf(stderr, "tau: invalid --max-tokens\n");
				return 2;
			}
			continue;
		}
		if (argv[i][0] == '-') {
			fprintf(stderr, "tau: unknown option '%s'\n", argv[i]);
			return 2;
		}
		if (prompt != NULL) {
			fprintf(stderr, "tau: only one prompt is supported\n");
			return 2;
		}
		prompt = argv[i];
	}
	if (prompt == NULL) {
		fprintf(stderr, "tau: --print requires a prompt\n");
		return 2;
	}
	if (model_text == NULL) {
		model_info = tau_ai_catalog_default();
		if (snprintf(default_model, sizeof(default_model), "%s/%s", model_info->provider,
					 model_info->id) >= (int)sizeof(default_model)) {
			fprintf(stderr, "tau: default model identifier is too long\n");
			return 2;
		}
		model_text = default_model;
	}
	if (tau_ai_model_parse(model_text, &spec, &err) != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		return 2;
	}
	model_info = tau_ai_catalog_find(spec.provider, spec.id);
	if (strcmp(spec.provider, "faux") == 0) {
		api = "faux";
		use_faux = true;
	} else if (model_info != NULL) {
		api = model_info->api;
		if (base_url == NULL) {
			base_url = model_info->base_url;
		}
	} else if (strcmp(spec.provider, "anthropic") == 0) {
		api = "anthropic-messages";
	} else if (strcmp(spec.provider, "openai") == 0) {
		api = "openai-completions";
	} else {
		fprintf(stderr, "tau: unknown provider '%s'\n", spec.provider);
		return 2;
	}
	if (!use_faux) {
		rc = tau_ai_auth_resolve_default(&auth, spec.provider, api_key_opt, &err);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			exit_code = 1;
			goto cleanup;
		}
		api_key = auth.api_key;
		provider = tau_ai_provider_find(api);
		if (provider == NULL) {
			fprintf(stderr, "tau: provider API '%s' is not implemented\n", api);
			exit_code = 2;
			goto cleanup;
		}
	} else {
		tau_ai_faux_init(&faux);
		faux_ready = true;
		rc = tau_ai_faux_set_text(&faux, faux_text != NULL ? faux_text : "faux response",
								  strlen(faux_text != NULL ? faux_text : "faux response"), &err);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			goto cleanup;
		}
		faux_provider = tau_ai_provider_faux(&faux);
		provider = &faux_provider;
	}
	tau_ai_message_init(&user, TAU_AI_ROLE_USER, 0);
	user_ready = true;
	{
		tau_ai_content *content = tau_ai_message_add(&user, TAU_AI_CONTENT_TEXT, &err);
		if (content == NULL ||
			tau_ai_content_set_text(content, prompt, strlen(prompt), &err) != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			goto cleanup;
		}
	}
	memset(&request, 0, sizeof(request));
	request.provider = spec.provider;
	request.model = spec.id;
	request.messages = &user;
	request.message_len = 1;
	request.system_prompt = system_prompt;
	request.api_key = api_key;
	request.max_tokens = max_tokens;
	request.thinking_level = spec.has_thinking ? spec.thinking : NULL;
	rc = tau_ai_provider_stream(provider, &request, base_url, print_event, &out, &err);
	if (rc != TAU_OK) {
		if (!out.failed) {
			fprintf(stderr, "tau: %s\n", err.message);
		}
		exit_code = 1;
		goto cleanup;
	}
	if (out.failed) {
		exit_code = 1;
		goto cleanup;
	}
	if (out.wrote && out.last != '\n') {
		putchar('\n');
	}
	if (out.stop == TAU_AI_STOP_PENDING) {
		fprintf(stderr, "tau: provider stream ended without a done event\n");
		exit_code = 1;
	} else if (out.stop == TAU_AI_STOP_LENGTH) {
		fprintf(stderr, "tau: response stopped at max tokens\n");
		exit_code = 1;
	} else {
		exit_code = 0;
	}

cleanup:
	if (user_ready) {
		tau_ai_message_free(&user);
	}
	if (faux_ready) {
		tau_ai_faux_free(&faux);
	}
	tau_ai_auth_free(&auth);
	return exit_code;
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
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--print") == 0) {
			return cmd_print(argc, argv);
		}
	}
	print_usage(stderr);
	return 2;
}
