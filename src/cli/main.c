#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "agent/agent.h"
#include "ai/auth.h"
#include "ai/faux.h"
#include "ai/model.h"
#include "ai/provider.h"
#include "coding/events.h"
#include "coding/session.h"
#include "coding/tools.h"
#include "core/log.h"
#include "core/uuid.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "platform/proc.h"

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
			"  --mode <mode>        Output mode: text (default) or json\n"
			"  --session <path>     JSONL session file to open or create (json mode)\n"
			"  -c, --continue       Continue most recent session for cwd (json mode)\n"
			"  --session-id <id>    Open or create an exact session id (json mode)\n"
			"  --fork <path|id>     Fork a session into a new session (json mode)\n"
			"  --session-dir <dir>  Session storage directory (json mode)\n"
			"  --no-session         Keep the session in memory (json mode)\n"
			"  -t, --tools <list>   Comma-separated tool allowlist (json mode)\n"
			"  -xt, --exclude-tools <list>  Comma-separated tool denylist (json mode)\n"
			"  -nt, --no-tools      Disable all built-in tools (json mode)\n"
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
		if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
			i++;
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

typedef struct {
	tau_session *session;
	bool failed;
} json_event_output;

static void json_event_cb(const tau_agent_event *event, void *ctx) {
	json_event_output *out = (json_event_output *)ctx;
	tau_str json;
	tau_err err;
	int rc;

	if (out->failed) {
		return;
	}
	tau_str_init(&json);
	tau_err_clear(&err);
	rc = tau_agent_event_to_json(event, &json, &err);
	if (rc != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		out->failed = true;
		tau_str_free(&json);
		return;
	}
	if (fwrite(json.data, 1, json.len, stdout) != json.len || fputc('\n', stdout) == EOF) {
		out->failed = true;
		tau_str_free(&json);
		return;
	}
	(void)fflush(stdout);
	if (event->type == TAU_AGENT_EVENT_MESSAGE_END && event->message != NULL) {
		rc = tau_session_append_message(out->session, event->message, NULL, &err);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			out->failed = true;
		}
	}
	tau_str_free(&json);
}

static int prepare_session_dir(const char *cwd, const char *override, tau_str *out,
							 tau_err *err) {
	int rc;

	if (override == NULL) {
		return tau_session_default_dir(cwd, out, err);
	}
	rc = tau_path_expand_tilde(override, out, err);
	if (rc == TAU_OK) {
		rc = tau_fs_mkdir_p_mode(out->data, 0700, err);
	}
	return rc;
}

static int new_session_in_dir(const char *cwd, const char *dir, const char *id,
							 tau_session **out, tau_err *err) {
	char generated[37];
	const char *use_id = id;
	tau_str path;
	int rc;

	tau_str_init(&path);
	if (use_id == NULL) {
		rc = tau_uuid_v4_string(generated, err);
		if (rc != TAU_OK) {
			goto done;
		}
		use_id = generated;
	}
	rc = tau_session_default_path(dir, use_id, &path, err);
	if (rc == TAU_OK) {
		rc = tau_session_new_with_id(cwd, path.data, use_id, out, err);
	}
done:
	tau_str_free(&path);
	return rc;
}

static int open_or_create_session(const char *cwd, const char *path, tau_session **out,
								  tau_err *err) {
	if (tau_fs_exists(path)) {
		return tau_session_open(path, out, err);
	}
	return tau_session_new(cwd, path, out, err);
}

static int resolve_fork_source(const char *arg, const char *dir, tau_str *out, tau_err *err) {
	tau_str expanded;
	bool found = false;
	int rc;

	tau_str_init(&expanded);
	rc = tau_path_expand_tilde(arg, &expanded, err);
	if (rc == TAU_OK && tau_fs_exists(expanded.data)) {
		rc = tau_str_set(out, expanded.data, expanded.len, err);
		tau_str_free(&expanded);
		return rc;
	}
	tau_str_free(&expanded);
	if (rc != TAU_OK) {
		return rc;
	}
	rc = tau_session_find_id(dir, arg, out, &found, err);
	if (rc != TAU_OK) {
		return rc;
	}
	if (!found) {
		tau_err_set(err, TAU_ERR_INVALID, "cli", "session '%s' not found", arg);
		return TAU_ERR_INVALID;
	}
	return TAU_OK;
}

static int cmd_json(int argc, char **argv) {
	const char *prompt = NULL;
	const char *model_text = NULL;
	const char *system_prompt = NULL;
	const char *api_key_opt = NULL;
	const char *base_url = NULL;
	const char *faux_text = NULL;
	const char *session_path = NULL;
	const char *session_dir_opt = NULL;
	const char *session_id = NULL;
	const char *fork_arg = NULL;
	const char *tools_opt = NULL;
	const char *exclude_tools_opt = NULL;
	const tau_ai_model *model_info;
	tau_ai_model_spec spec;
	tau_ai_auth auth;
	tau_ai_faux faux;
	tau_ai_provider faux_provider;
	const tau_ai_provider *provider = NULL;
	tau_agent_config config;
	tau_agent *agent = NULL;
	tau_session *session = NULL;
	tau_coding_tools tools;
	tau_agent_tool tool_list[7];
	size_t tool_count = 0;
	tau_str cwd;
	tau_str header;
	tau_str session_dir;
	tau_str source_path;
	tau_str target_path;
	json_event_output out;
	tau_err err;
	char default_model[256];
	const char *api;
	const char *api_key = NULL;
	uint32_t max_tokens = 0;
	bool use_faux = false;
	bool faux_ready = false;
	bool no_session = false;
	bool continue_session = false;
	bool no_tools = false;
	int exit_code = 1;
	int i;
	int rc;

	memset(&out, 0, sizeof(out));
	tau_str_init(&cwd);
	tau_str_init(&header);
	tau_str_init(&session_dir);
	tau_str_init(&source_path);
	tau_str_init(&target_path);
	tau_coding_tools_init(&tools);
	tau_ai_auth_init(&auth);
	tau_err_clear(&err);
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--print") == 0) {
			continue;
		}
		if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
			i++;
			continue;
		}
		if (strcmp(argv[i], "--session") == 0 && i + 1 < argc) {
			session_path = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "--session-dir") == 0 && i + 1 < argc) {
			session_dir_opt = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "--continue") == 0 || strcmp(argv[i], "-c") == 0) {
			continue_session = true;
			continue;
		}
		if (strcmp(argv[i], "--session-id") == 0 && i + 1 < argc) {
			session_id = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "--fork") == 0 && i + 1 < argc) {
			fork_arg = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "--no-session") == 0) {
			no_session = true;
			continue;
		}
		if (strcmp(argv[i], "--no-tools") == 0 || strcmp(argv[i], "-nt") == 0) {
			no_tools = true;
			continue;
		}
		if ((strcmp(argv[i], "--tools") == 0 || strcmp(argv[i], "-t") == 0) &&
			i + 1 < argc) {
			tools_opt = argv[++i];
			continue;
		}
		if ((strcmp(argv[i], "--exclude-tools") == 0 || strcmp(argv[i], "-xt") == 0) &&
			i + 1 < argc) {
			exclude_tools_opt = argv[++i];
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
		fprintf(stderr, "tau: --mode json requires a prompt\n");
		return 2;
	}
	if (no_session && (session_path != NULL || session_dir_opt != NULL ||
					   continue_session || session_id != NULL || fork_arg != NULL)) {
		fprintf(stderr, "tau: --no-session cannot be combined with session options\n");
		return 2;
	}
	if (session_path != NULL && (session_dir_opt != NULL || continue_session ||
							  session_id != NULL || fork_arg != NULL)) {
		fprintf(stderr, "tau: --session cannot be combined with other session options\n");
		return 2;
	}
	if (continue_session && (session_id != NULL || fork_arg != NULL)) {
		fprintf(stderr, "tau: --continue cannot be combined with --session-id or --fork\n");
		return 2;
	}
	if (session_id != NULL && fork_arg != NULL) {
		fprintf(stderr, "tau: --session-id cannot be combined with --fork\n");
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

	rc = tau_proc_cwd(&cwd, &err);
	if (rc != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		goto cleanup;
	}
	if (!no_session && session_path == NULL &&
		(fork_arg != NULL || continue_session || session_id != NULL || session_dir_opt != NULL)) {
		rc = prepare_session_dir(cwd.data, session_dir_opt, &session_dir, &err);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			goto cleanup;
		}
	}
	if (!no_session && fork_arg != NULL) {
		tau_session *source = NULL;
		char fork_id[37];

		rc = resolve_fork_source(fork_arg, session_dir.data, &source_path, &err);
		if (rc == TAU_OK) {
			rc = tau_session_open(source_path.data, &source, &err);
		}
		if (rc == TAU_OK) {
			rc = tau_uuid_v4_string(fork_id, &err);
		}
		if (rc == TAU_OK) {
			rc = tau_session_default_path(session_dir.data, fork_id, &target_path, &err);
		}
		if (rc == TAU_OK) {
			rc = tau_session_fork(source, cwd.data, target_path.data, &session, &err);
		}
		tau_session_free(source);
	} else if (!no_session && continue_session) {
		bool found = false;

		rc = tau_session_find_recent(session_dir.data, cwd.data, &target_path, &found, &err);
		if (rc == TAU_OK) {
			if (found) {
				rc = tau_session_open(target_path.data, &session, &err);
			} else {
				rc = new_session_in_dir(cwd.data, session_dir.data, NULL, &session, &err);
			}
		}
	} else if (!no_session && session_id != NULL) {
		bool found = false;

		rc = tau_session_find_id(session_dir.data, session_id, &target_path, &found, &err);
		if (rc == TAU_OK) {
			if (found) {
				rc = tau_session_open(target_path.data, &session, &err);
			} else {
				rc = new_session_in_dir(cwd.data, session_dir.data, session_id, &session, &err);
			}
		}
	} else if (!no_session && session_path != NULL) {
		rc = open_or_create_session(cwd.data, session_path, &session, &err);
	} else if (!no_session && session_dir_opt != NULL) {
		rc = new_session_in_dir(cwd.data, session_dir.data, NULL, &session, &err);
	} else {
		rc = tau_session_new(cwd.data, NULL, &session, &err);
	}
	if (rc != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		if (rc == TAU_ERR_INVALID) {
			exit_code = 2;
		}
		goto cleanup;
	}
	out.session = session;
	rc = tau_session_header_json(session, &header, &err);
	if (rc != TAU_OK ||
		fwrite(header.data, 1, header.len, stdout) != header.len ||
		fputc('\n', stdout) == EOF) {
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
		}
		goto cleanup;
	}
	(void)fflush(stdout);

	rc = tau_coding_tools_set_cwd(&tools, cwd.data, &err);
	if (rc == TAU_OK) {
		rc = tau_coding_tools_make(&tools, tool_list, 7, &tool_count, &err);
	}
	if (rc == TAU_OK) {
		rc = tau_coding_tools_select(tool_list, &tool_count, tools_opt, exclude_tools_opt,
									 no_tools, &err);
	}
	if (rc != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		goto cleanup;
	}
	memset(&config, 0, sizeof(config));
	config.provider = provider;
	config.base_url = base_url;
	config.api_key = api_key;
	config.model = spec.id;
	config.system_prompt = system_prompt;
	config.tools = tool_list;
	config.tool_len = tool_count;
	config.tool_mode = TAU_AGENT_TOOL_PARALLEL;
	config.max_tokens = max_tokens;
	config.thinking_level = spec.has_thinking ? spec.thinking : NULL;
	config.on_event = json_event_cb;
	config.event_ctx = &out;
	agent = tau_agent_new(&config, &err);
	if (agent == NULL) {
		fprintf(stderr, "tau: %s\n", err.message);
		goto cleanup;
	}
	{
		tau_ai_message *history = NULL;
		size_t history_len = 0;

		rc = tau_session_active_messages(session, &history, &history_len, &err);
		if (rc == TAU_OK && history_len != 0) {
			rc = tau_agent_append_messages(agent, history, history_len, &err);
		}
		tau_session_active_messages_free(history, history_len);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			goto cleanup;
		}
	}
	rc = tau_agent_prompt(agent, prompt, &err);
	if (rc != TAU_OK) {
		if (!out.failed) {
			fprintf(stderr, "tau: %s\n", err.message);
		}
		goto cleanup;
	}
	if (out.failed) {
		goto cleanup;
	}
	{
		const tau_ai_message *last = NULL;
		size_t count = tau_agent_message_count(agent);

		if (count != 0) {
			last = &tau_agent_messages(agent)[count - 1];
		}
		if (last == NULL || last->role != TAU_AI_ROLE_ASSISTANT) {
			exit_code = 1;
		} else if (last->stop_reason == TAU_AI_STOP_ERROR ||
				   last->stop_reason == TAU_AI_STOP_ABORTED ||
				   last->stop_reason == TAU_AI_STOP_LENGTH ||
				   last->stop_reason == TAU_AI_STOP_PENDING) {
			exit_code = 1;
		} else {
			exit_code = 0;
		}
	}

cleanup:
	tau_agent_free(agent);
	tau_session_free(session);
	tau_coding_tools_free(&tools);
	if (faux_ready) {
		tau_ai_faux_free(&faux);
	}
	tau_ai_auth_free(&auth);
	tau_str_free(&header);
	tau_str_free(&target_path);
	tau_str_free(&source_path);
	tau_str_free(&session_dir);
	tau_str_free(&cwd);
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
	const char *mode = "text";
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
		if (strcmp(argv[i], "--mode") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "tau: --mode requires text or json\n");
				return 2;
			}
			mode = argv[++i];
			if (strcmp(mode, "text") != 0 && strcmp(mode, "json") != 0 &&
				strcmp(mode, "rpc") != 0) {
				fprintf(stderr, "tau: invalid mode '%s' (expected text, json, or rpc)\n", mode);
				return 2;
			}
		}
	}
	if (strcmp(mode, "json") == 0) {
		return cmd_json(argc, argv);
	}
	if (strcmp(mode, "rpc") == 0) {
		fprintf(stderr, "tau: rpc mode is not implemented yet\n");
		return 2;
	}
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--print") == 0) {
			return cmd_print(argc, argv);
		}
	}
	print_usage(stderr);
	return 2;
}
