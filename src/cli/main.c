#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "agent/agent.h"
#include "ai/auth.h"
#include "cli/rpc.h"
#include "ai/faux.h"
#include "ai/model.h"
#include "ai/provider.h"
#include "coding/attachments.h"
#include "coding/compaction.h"
#include "coding/events.h"
#include "coding/models_config.h"
#include "coding/prompts.h"
#include "coding/resources.h"
#include "coding/skills.h"
#include "coding/session.h"
#include "coding/settings.h"
#include "coding/tools.h"
#include "coding/trust.h"
#include "core/log.h"
#include "core/uuid.h"
#include "ext/extension.h"
#include "mcp/mcp.h"
#include "platform/fs.h"
#include "platform/path.h"
#include "platform/proc.h"
#include "platform/stdout_writer.h"

#ifndef TAU_VERSION
#define TAU_VERSION "0.0.0"
#endif

static void mcp_warn(const char *message, void *ctx) {
	(void)ctx;
	if (message != NULL) {
		fprintf(stderr, "tau: %s\n", message);
	}
}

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
			"  --compact [instructions]  Compact the selected session and exit\n"
			"  --session <path>     JSONL session file to open or create\n"
			"  -c, --continue       Continue most recent session for cwd\n"
			"  --session-id <id>    Open or create an exact session id\n"
			"  --fork <path|id>     Fork a session into a new session\n"
			"  --session-dir <dir>  Session storage directory\n"
			"  --no-session         Keep the session in memory\n"
			"  -t, --tools <list>   Comma-separated tool allowlist\n"
			"  -xt, --exclude-tools <list>  Comma-separated tool denylist\n"
			"  -nt, --no-tools      Disable all built-in and extension tools\n"
			"  --no-mcp             Do not load or connect MCP servers\n"
			"  --extension <path>   Load a C (.so/.dylib) or Lua (.lua) extension (repeatable)\n"
			"  --model <model>      provider/id[:thinking] (default: settings/catalog)\n"
			"  --system, --system-prompt <text>  System prompt (text or file)\n"
			"  --append-system-prompt <text>  Append to the system prompt\n"
			"  -nc, --no-context-files  Disable AGENTS.md/CLAUDE.md discovery\n"
			"  -a, --approve        Trust project-local files for this run\n"
			"  -na, --no-approve    Ignore project-local files for this run\n"
			"  --skill <path>       Load a skill file or directory (repeatable)\n"
			"  -ns, --no-skills     Disable skill discovery\n"
			"  --prompt-template <path>  Load a prompt template file or directory (repeatable)\n"
			"  -np, --no-prompt-templates  Disable prompt template discovery\n"
			"  --max-tokens <n>     Maximum output tokens\n"
			"  --api-key <key>      Explicit API key (otherwise auth.json or env)\n"
			"  --no-auth            Do not send an auth header (local OpenAI-compatible servers)\n"
			"  --base-url <url>     Override the provider base URL\n"
			"  --faux-text <text>   Response text for the faux provider\n"
			"\n"
			"File arguments:\n"
			"  @path                Attach a text or image file to the first prompt\n"
			"\n"
			"Commands:\n"
			"  models list [query]  List built-in models (fuzzy filter)\n"
			"\n"
			"Milestone M4: coding tools, sessions, skills, prompt templates, and text/json modes.\n",
			TAU_VERSION);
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

static bool path_has_suffix(const char *path, const char *suffix) {
	size_t path_len;
	size_t suffix_len;

	if (path == NULL || suffix == NULL) {
		return false;
	}
	path_len = strlen(path);
	suffix_len = strlen(suffix);
	return path_len >= suffix_len && strcmp(path + path_len - suffix_len, suffix) == 0;
}

typedef struct {
	tau_session *session;
	tau_stdout_writer *writer;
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
	if (tau_stdout_writer_write(out->writer, json.data, json.len, &err) != TAU_OK ||
		tau_stdout_writer_write(out->writer, "\n", 1, &err) != TAU_OK) {
		out->failed = true;
		tau_str_free(&json);
		return;
	}
	if (event->type == TAU_AGENT_EVENT_MESSAGE_END && event->message != NULL) {
		rc = tau_session_append_message(out->session, event->message, NULL, &err);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			out->failed = true;
		}
	}
	tau_str_free(&json);
}

typedef struct {
	tau_session *session;
	tau_stdout_writer *writer;
	bool failed;
	bool wrote;
	char last;
} text_event_output;

static void text_event_cb(const tau_agent_event *event, void *ctx) {
	text_event_output *out = (text_event_output *)ctx;
	tau_err err;
	int rc;

	if (out->failed || event == NULL) {
		return;
	}
	if (event->type == TAU_AGENT_EVENT_MESSAGE_UPDATE && event->ai_event != NULL) {
		const tau_ai_event *ai = event->ai_event;

		if (ai->type == TAU_AI_EVENT_TEXT_DELTA && ai->delta != NULL && ai->delta_len != 0) {
			if (tau_stdout_writer_write(out->writer, ai->delta, ai->delta_len, &err) !=
				TAU_OK) {
				out->failed = true;
				return;
			}
			out->wrote = true;
			out->last = ai->delta[ai->delta_len - 1];
		}
		return;
	}
	if (event->type == TAU_AGENT_EVENT_MESSAGE_END && event->message != NULL) {
		if (event->message->role == TAU_AI_ROLE_ASSISTANT &&
			(event->message->stop_reason == TAU_AI_STOP_ERROR ||
			 event->message->stop_reason == TAU_AI_STOP_ABORTED) &&
			event->message->error_message != NULL &&
			event->message->error_message[0] != '\0') {
			fprintf(stderr, "tau: %s\n", event->message->error_message);
		}
		tau_err_clear(&err);
		rc = tau_session_append_message(out->session, event->message, NULL, &err);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			out->failed = true;
		}
	}
}

static int make_compaction_provider(const tau_ai_provider *provider, bool use_faux,
								   tau_ai_faux *faux, bool *faux_ready,
								   tau_ai_provider *out, tau_err *err) {
	int rc;

	if (provider == NULL || out == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "cli", "null compaction provider");
		return TAU_ERR_INVALID;
	}
	if (use_faux) {
		if (!*faux_ready) {
			tau_ai_faux_init(faux);
			*faux_ready = true;
			rc = tau_ai_faux_set_text(faux, "Compaction summary.",
									  strlen("Compaction summary."), err);
			if (rc != TAU_OK) {
				return rc;
			}
		}
		*out = tau_ai_provider_faux(faux);
	} else {
		*out = *provider;
	}
	return TAU_OK;
}

static int write_stdout(tau_stdout_writer *writer, const char *data, size_t len,
						tau_err *err) {
	return tau_stdout_writer_write(writer, data, len, err);
}

static int emit_compaction_start(tau_stdout_writer *writer, bool json, tau_err *err) {
	const char *line = "{\"type\":\"compaction_start\",\"reason\":\"manual\"}\n";

	if (!json) {
		return TAU_OK;
	}
	return write_stdout(writer, line, strlen(line), err);
}

static int emit_compaction_end(tau_stdout_writer *writer, bool json,
							   const tau_compaction_result *result, tau_err *err) {
	tau_str result_json;
	tau_str event;
	int rc = TAU_OK;

	if (!json) {
		return TAU_OK;
	}
	tau_str_init(&result_json);
	tau_str_init(&event);
	if (result != NULL && result->applied) {
		rc = tau_compaction_result_to_json(result, &result_json, err);
		if (rc == TAU_OK) {
			rc = tau_str_appendf(&event, err,
								 "{\"type\":\"compaction_end\",\"reason\":\"manual\","
								 "\"result\":%s,\"aborted\":false,\"willRetry\":false}",
								 result_json.data);
		}
	} else {
		rc = tau_str_appendf(&event, err,
							 "{\"type\":\"compaction_end\",\"reason\":\"manual\","
							 "\"result\":null,\"aborted\":false,\"willRetry\":false}");
	}
	if (rc == TAU_OK) {
		rc = write_stdout(writer, event.data, event.len, err);
		if (rc == TAU_OK) {
			rc = write_stdout(writer, "\n", 1, err);
		}
	}
	if (rc != TAU_OK && (err == NULL || err->code == TAU_OK)) {
		tau_err_set(err, TAU_ERR_IO, "cli", "failed to write stdout");
	}
	tau_str_free(&event);
	tau_str_free(&result_json);
	return rc;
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

static bool push_path_arg(const char ***paths, size_t *count, size_t *cap,
						  const char *path) {
	if (*count == *cap) {
		size_t next = *cap == 0 ? 4 : *cap * 2;
		const char **grown;

		if (next < *cap || next > SIZE_MAX / sizeof(*grown)) {
			return false;
		}
		grown = (const char **)realloc((void *)*paths, next * sizeof(*grown));
		if (grown == NULL) {
			return false;
		}
		*paths = grown;
		*cap = next;
	}
	(*paths)[(*count)++] = path;
	return true;
}

static int cmd_agent(int argc, char **argv, bool json, bool rpc) {
	const char *prompt = NULL;
	const char *model_text = NULL;
	const char *system_prompt = NULL;
	const char *api_key_opt = NULL;
	const char *base_url = NULL;
	const char *base_url_opt = NULL;
	const char *faux_text = NULL;
	const char *session_path = NULL;
	const char *session_dir_opt = NULL;
	const char *session_id = NULL;
	const char *fork_arg = NULL;
	const char *tools_opt = NULL;
	const char *exclude_tools_opt = NULL;
	const char **skill_paths = NULL;
	size_t skill_count = 0;
	size_t skill_cap = 0;
	const char **prompt_template_paths = NULL;
	size_t prompt_template_count = 0;
	size_t prompt_template_cap = 0;
	const char **file_paths = NULL;
	size_t file_count = 0;
	size_t file_cap = 0;
	const char **extension_paths = NULL;
	size_t extension_count = 0;
	size_t extension_cap = 0;
	const tau_ai_model *model_info;
	tau_ai_model_spec spec;
	tau_ai_auth auth;
	tau_ai_faux faux;
	tau_ai_faux compaction_faux;
	tau_ai_provider faux_provider;
	const tau_ai_provider *provider = NULL;
	tau_agent_config config;
	tau_ai_message prompt_message;
	tau_agent *agent = NULL;
	tau_session *session = NULL;
	tau_coding_tools tools;
	tau_agent_tool *tool_list = NULL;
	size_t tool_count = 0;
	size_t tool_capacity = 0;
	tau_extension_host *extension_host = NULL;
	tau_mcp_manager *mcp_manager = NULL;
	tau_settings settings;
	tau_context_files context;
	tau_str cwd;
	tau_str agent_dir;
	tau_str header;
	tau_str session_dir;
	tau_str source_path;
	tau_str target_path;
	tau_str append_prompt;
	tau_str system_prompt_text;
	tau_str append_prompt_text;
	tau_str settings_tools_csv;
	tau_str built_prompt;
	tau_str expanded_prompt;
	tau_str expanded_skill;
	tau_str command_prompt;
	tau_prompt_templates prompt_templates;
	tau_skills skills;
	json_event_output out;
	text_event_output text_out;
	tau_stdout_writer *stdout_writer = NULL;
	tau_err err;
	char default_model[256];
	const char *api;
	const char *api_key = NULL;
	uint32_t max_tokens = 0;
	uint32_t max_tokens_flag = 0;
	bool use_faux = false;
	bool faux_ready = false;
	bool compaction_faux_ready = false;
	bool no_session = false;
	bool continue_session = false;
	bool compact = false;
	bool no_tools = false;
	bool no_mcp = false;
	bool no_context_files = false;
	bool no_auth = false;
	bool has_trust_override = false;
	bool trust_override = false;
	bool project_trusted = false;
	bool no_skills = false;
	bool no_prompt_templates = false;
	bool skill_expanded = false;
	bool prompt_expanded = false;
	int exit_code = 1;
	int i;
	int rc;

	memset(&out, 0, sizeof(out));
	memset(&text_out, 0, sizeof(text_out));
	memset(&prompt_message, 0, sizeof(prompt_message));
	tau_settings_init(&settings);
	tau_context_files_init(&context);
	tau_str_init(&cwd);
	tau_str_init(&agent_dir);
	tau_str_init(&header);
	tau_str_init(&session_dir);
	tau_str_init(&source_path);
	tau_str_init(&target_path);
	tau_str_init(&append_prompt);
	tau_str_init(&system_prompt_text);
	tau_str_init(&append_prompt_text);
	tau_str_init(&settings_tools_csv);
	tau_str_init(&built_prompt);
	tau_str_init(&expanded_prompt);
	tau_str_init(&expanded_skill);
	tau_str_init(&command_prompt);
	tau_prompt_templates_init(&prompt_templates);
	tau_skills_init(&skills);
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
		if (strcmp(argv[i], "--compact") == 0) {
			compact = true;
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
		if (strcmp(argv[i], "--no-mcp") == 0) {
			no_mcp = true;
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
		if (strcmp(argv[i], "--extension") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "tau: --extension requires a path\n");
				exit_code = 2;
				goto cleanup;
			}
			if (!push_path_arg(&extension_paths, &extension_count, &extension_cap, argv[++i])) {
				fprintf(stderr, "tau: out of memory\n");
				exit_code = 2;
				goto cleanup;
			}
			continue;
		}
		if (strcmp(argv[i], "--model") == 0 && i + 1 < argc) {
			model_text = argv[++i];
			continue;
		}
		if ((strcmp(argv[i], "--system") == 0 ||
			 strcmp(argv[i], "--system-prompt") == 0) &&
			i + 1 < argc) {
			system_prompt = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "--append-system-prompt") == 0 && i + 1 < argc) {
			tau_str part;
			int append_rc;

			tau_str_init(&part);
			append_rc = tau_prompt_resolve_input(argv[++i], &part, &err);
			if (append_rc == TAU_OK && append_prompt.len != 0) {
				append_rc = tau_str_append_cstr(&append_prompt, "\n\n", &err);
			}
			if (append_rc == TAU_OK) {
				append_rc = tau_str_append(&append_prompt, part.data, part.len, &err);
			}
			tau_str_free(&part);
			if (append_rc != TAU_OK) {
				fprintf(stderr, "tau: %s\n", err.message);
				exit_code = 2;
				goto cleanup;
			}
			continue;
		}
		if (strcmp(argv[i], "--no-context-files") == 0 || strcmp(argv[i], "-nc") == 0) {
			no_context_files = true;
			continue;
		}
		if (strcmp(argv[i], "--approve") == 0 || strcmp(argv[i], "-a") == 0) {
			has_trust_override = true;
			trust_override = true;
			continue;
		}
		if (strcmp(argv[i], "--no-approve") == 0 || strcmp(argv[i], "-na") == 0) {
			has_trust_override = true;
			trust_override = false;
			continue;
		}
		if (strcmp(argv[i], "--skill") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "tau: --skill requires a path\n");
				exit_code = 2;
				goto cleanup;
			}
			if (!push_path_arg(&skill_paths, &skill_count, &skill_cap, argv[++i])) {
				fprintf(stderr, "tau: out of memory\n");
				exit_code = 2;
				goto cleanup;
			}
			continue;
		}
		if (strcmp(argv[i], "--no-skills") == 0 || strcmp(argv[i], "-ns") == 0) {
			no_skills = true;
			continue;
		}
		if (strcmp(argv[i], "--prompt-template") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "tau: --prompt-template requires a path\n");
				exit_code = 2;
				goto cleanup;
			}
			if (!push_path_arg(&prompt_template_paths, &prompt_template_count,
							   &prompt_template_cap, argv[++i])) {
				fprintf(stderr, "tau: out of memory\n");
				exit_code = 2;
				goto cleanup;
			}
			continue;
		}
		if (strcmp(argv[i], "--no-prompt-templates") == 0 ||
			strcmp(argv[i], "-np") == 0) {
			no_prompt_templates = true;
			continue;
		}
		if (strcmp(argv[i], "--api-key") == 0 && i + 1 < argc) {
			api_key_opt = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "--no-auth") == 0) {
			no_auth = true;
			continue;
		}
		if (strcmp(argv[i], "--base-url") == 0 && i + 1 < argc) {
			base_url = argv[++i];
			base_url_opt = base_url;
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
		if (argv[i][0] == '@') {
			if (!push_path_arg(&file_paths, &file_count, &file_cap, argv[i] + 1)) {
				fprintf(stderr, "tau: out of memory\n");
				exit_code = 2;
				goto cleanup;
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
	if (rpc && compact) {
		fprintf(stderr, "tau: --compact cannot be combined with --mode rpc\n");
		return 2;
	}
	if (file_count != 0 && (rpc || compact)) {
		fprintf(stderr, "tau: @file is only supported for --print and --mode json\n");
		free(file_paths);
		return 2;
	}
	if (prompt == NULL && file_count == 0 && !compact && !rpc) {
		if (json) {
			fprintf(stderr, "tau: --mode json requires a prompt or @file\n");
		} else {
			fprintf(stderr, "tau: --print requires a prompt or @file\n");
		}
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
	rc = tau_proc_cwd(&cwd, &err);
	if (rc != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		goto cleanup;
	}
	if (extension_count != 0) {
		tau_error extension_error;
		size_t extension_index;

		memset(&extension_error, 0, sizeof(extension_error));
		extension_host = tau_extension_host_new(cwd.data, &extension_error);
		if (extension_host == NULL) {
			fprintf(stderr, "tau: %s\n", extension_error.message);
			exit_code = 2;
			goto cleanup;
		}
		for (extension_index = 0; extension_index < extension_count; extension_index++) {
			const char *extension_path = extension_paths[extension_index];
			tau_status extension_status;

			memset(&extension_error, 0, sizeof(extension_error));
			if (path_has_suffix(extension_path, ".lua")) {
				extension_status =
					tau_extension_host_load_lua(extension_host, extension_path, &extension_error);
			} else {
				extension_status =
					tau_extension_host_load_c(extension_host, extension_path, &extension_error);
			}
			if (extension_status != TAU_STATUS_OK) {
				fprintf(stderr, "tau: %s\n", extension_error.message[0] != '\0'
												 ? extension_error.message
												 : "failed to load extension");
				exit_code = 2;
				goto cleanup;
			}
		}
	}
	if (!compact && !rpc && prompt != NULL && extension_host != NULL) {
		const char *command_args = NULL;
		const tau_extension_command *command =
			tau_extension_host__match_command(extension_host, prompt, &command_args);

		if (command != NULL) {
			tau_extension_command_result *command_result;
			tau_error command_error;
			const char *command_error_text;
			const char *command_prompt_text;

			memset(&command_error, 0, sizeof(command_error));
			command_result = tau_extension_host_execute_command(
				extension_host, command->name, command_args, &command_error);
			if (command_result == NULL) {
				fprintf(stderr, "tau: %s\n",
						command_error.message[0] != '\0' ? command_error.message
														 : "extension command failed");
				exit_code = 2;
				goto cleanup;
			}
			command_error_text = tau_extension_command_result_error(command_result);
			if (command_error_text != NULL && command_error_text[0] != '\0') {
				fprintf(stderr, "tau: %s\n", command_error_text);
				tau_extension_command_result_free(command_result);
				exit_code = 1;
				goto cleanup;
			}
			command_prompt_text = tau_extension_command_result_prompt(command_result);
			if (command_prompt_text == NULL || command_prompt_text[0] == '\0') {
				tau_extension_command_result_free(command_result);
				exit_code = 0;
				goto cleanup;
			}
			rc = tau_str_set(&command_prompt, command_prompt_text,
							 strlen(command_prompt_text), &err);
			tau_extension_command_result_free(command_result);
			if (rc != TAU_OK) {
				fprintf(stderr, "tau: %s\n", err.message);
				goto cleanup;
			}
			prompt = command_prompt.data;
		}
	}
	rc = tau_settings_load_trusted(cwd.data, false, &settings, &err);
	if (rc != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		exit_code = 2;
		goto cleanup;
	}
	rc = tau_settings_agent_dir(&agent_dir, &err);
	if (rc != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		goto cleanup;
	}
	rc = tau_project_trust_resolve(cwd.data, agent_dir.data, has_trust_override, trust_override,
								   settings.default_project_trust, &project_trusted, &err);
	if (rc != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		exit_code = 2;
		goto cleanup;
	}
	if (project_trusted) {
		rc = tau_settings_load_trusted(cwd.data, true, &settings, &err);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			exit_code = 2;
			goto cleanup;
		}
	}
	rc = tau_models_config_load(cwd.data, agent_dir.data, project_trusted, &err);
	if (rc != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		exit_code = 2;
		goto cleanup;
	}
	if (!no_skills || skill_count != 0) {
		rc = tau_skills_load_trusted(cwd.data, agent_dir.data, skill_paths, skill_count,
									 !no_skills, project_trusted, &skills, &err);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			goto cleanup;
		}
	}
	if (!no_prompt_templates || prompt_template_count != 0) {
		rc = tau_prompt_templates_load_trusted(cwd.data, agent_dir.data, prompt_template_paths,
											   prompt_template_count, !no_prompt_templates,
											   project_trusted, &prompt_templates, &err);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			goto cleanup;
		}
	}
	if (model_text == NULL) {
		const char *settings_provider = settings.default_provider;
		const char *model = settings.default_model;
		int written = -1;

		if (model != NULL && model[0] != '\0' &&
			(strchr(model, '/') != NULL ||
			 (settings_provider != NULL && settings_provider[0] != '\0'))) {
			if (strchr(model, '/') == NULL) {
				written = snprintf(default_model, sizeof(default_model), "%s/%s",
								   settings_provider, model);
			} else {
				written = snprintf(default_model, sizeof(default_model), "%s", model);
			}
		} else {
			model_info = tau_ai_catalog_default();
			written = snprintf(default_model, sizeof(default_model), "%s/%s",
							   model_info->provider, model_info->id);
		}
		if (written < 0 || written >= (int)sizeof(default_model)) {
			fprintf(stderr, "tau: default model identifier is too long\n");
			exit_code = 2;
			goto cleanup;
		}
		model_text = default_model;
	}
	if (tau_ai_model_parse(model_text, &spec, &err) != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		return 2;
	}
	model_info = tau_ai_catalog_find(spec.provider, spec.id);
	max_tokens_flag = max_tokens;
	if (max_tokens == 0 && model_info != NULL && model_info->api_key != NULL) {
		/* Custom models declare their output limit in models.json. */
		max_tokens = model_info->max_tokens;
	}
	if (!spec.has_thinking && settings.default_thinking_level != NULL &&
		(model_info == NULL || model_info->reasoning)) {
		if (strlen(settings.default_thinking_level) >= sizeof(spec.thinking)) {
			fprintf(stderr, "tau: default thinking level is too long\n");
			exit_code = 2;
			goto cleanup;
		}
		strcpy(spec.thinking, settings.default_thinking_level);
		spec.has_thinking = true;
	}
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
	} else if (strcmp(spec.provider, "deepseek") == 0) {
		api = "openai-completions";
		if (base_url == NULL) {
			base_url = "https://api.deepseek.com";
		}
	} else {
		fprintf(stderr, "tau: unknown provider '%s'\n", spec.provider);
		return 2;
	}
	if (!use_faux) {
		const char *explicit_key = no_auth ? "" : api_key_opt;

		if (explicit_key == NULL && model_info != NULL && model_info->api_key != NULL) {
			explicit_key = model_info->api_key;
		}
		if (explicit_key != NULL && explicit_key[0] == '\0') {
			/* Keyless endpoint: providers omit their auth header. */
			api_key = "";
		} else {
			rc = tau_ai_auth_resolve_default(&auth, spec.provider, explicit_key, &err);
			if (rc != TAU_OK) {
				fprintf(stderr, "tau: %s\n", err.message);
				goto cleanup;
			}
			api_key = auth.api_key;
		}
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

	rc = tau_mcp_manager_load(cwd.data, agent_dir.data, project_trusted, no_mcp || no_tools,
						  mcp_warn, NULL, &mcp_manager, &err);
	if (rc != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		exit_code = 2;
		goto cleanup;
	}
	{
		size_t extension_tool_count = extension_host != NULL
										  ? tau_extension_host_tool_count(extension_host)
										  : 0;
		size_t mcp_tool_count = tau_mcp_manager_tool_count(mcp_manager);

		if (extension_tool_count > (size_t)-1 - 7 ||
			mcp_tool_count > (size_t)-1 - 7 - extension_tool_count) {
			tau_err_set(&err, TAU_ERR_NOMEM, "cli", "too many tools");
			rc = TAU_ERR_NOMEM;
		} else {
			tool_capacity = 7 + extension_tool_count + mcp_tool_count;
			tool_list = (tau_agent_tool *)calloc(tool_capacity, sizeof(*tool_list));
			if (tool_list == NULL) {
				tau_err_set(&err, TAU_ERR_NOMEM, "cli", "out of memory creating tools");
				rc = TAU_ERR_NOMEM;
			} else {
				rc = tau_coding_tools_set_cwd(&tools, cwd.data, &err);
			}
		}
	}
	if (rc == TAU_OK) {
		rc = tau_coding_tools_make(&tools, tool_list, tool_capacity, &tool_count, &err);
	}
	if (rc == TAU_OK && extension_host != NULL) {
		rc = tau_extension_host_append_agent_tools(extension_host, tool_list, tool_capacity,
												   &tool_count, &err);
	}
	if (rc == TAU_OK && tools_opt == NULL && settings.default_tool_count != 0) {
		size_t tool_index;

		for (tool_index = 0; tool_index < settings.default_tool_count; tool_index++) {
			if (tool_index != 0) {
				rc = tau_str_append_cstr(&settings_tools_csv, ",", &err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(&settings_tools_csv,
										 settings.default_tools[tool_index], &err);
			}
			if (rc != TAU_OK) {
				break;
			}
		}
		if (rc == TAU_OK) {
			rc = tau_coding_tools_select(tool_list, &tool_count, settings_tools_csv.data,
										 exclude_tools_opt, no_tools, &err);
		}
	} else if (rc == TAU_OK) {
		rc = tau_coding_tools_select(tool_list, &tool_count, tools_opt, exclude_tools_opt,
									 no_tools, &err);
	}
	if (rc != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		goto cleanup;
	}
	if (system_prompt != NULL) {
		rc = tau_prompt_resolve_input(system_prompt, &system_prompt_text, &err);
	} else {
		bool found = false;

		rc = tau_prompt_file_load_trusted(cwd.data, agent_dir.data, "SYSTEM.md",
										  project_trusted, &system_prompt_text, &found, &err);
	}
	if (rc == TAU_OK) {
		if (append_prompt.len != 0) {
			rc = tau_str_set(&append_prompt_text, append_prompt.data, append_prompt.len,
							 &err);
		} else {
			bool found = false;

			rc = tau_prompt_file_load_trusted(cwd.data, agent_dir.data, "APPEND_SYSTEM.md",
											  project_trusted, &append_prompt_text, &found,
											  &err);
		}
	}
	if (rc == TAU_OK && !no_context_files) {
		rc = tau_context_files_load(cwd.data, agent_dir.data, &context, &err);
	}
	if (rc == TAU_OK) {
		rc = tau_system_prompt_build(system_prompt_text.data, append_prompt_text.data,
									 &context, &skills, tool_list, tool_count, cwd.data,
									 &built_prompt, &err);
	}
	if (rc != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		goto cleanup;
	}
	if (!compact && !rpc) {
		rc = tau_skill_expand(prompt, &skills, &expanded_skill, &skill_expanded, &err);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			goto cleanup;
		}
		if (skill_expanded) {
			prompt = expanded_skill.data;
		}
		rc = tau_prompt_expand(prompt, &prompt_templates, &expanded_prompt,
							   &prompt_expanded, &err);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			goto cleanup;
		}
		if (prompt_expanded) {
			prompt = expanded_prompt.data;
		}
	}
	if (!compact && !rpc) {
		rc = tau_attachments_build_message(cwd.data, file_paths, file_count, model_info, prompt,
										   &prompt_message, &err);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			exit_code = rc == TAU_ERR_INVALID ? 2 : 1;
			goto cleanup;
		}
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
	text_out.session = session;
	if (json) {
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
	}

	if (!rpc) {
		rc = tau_stdout_writer_new(&stdout_writer, &err);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			goto cleanup;
		}
		out.writer = stdout_writer;
		text_out.writer = stdout_writer;
	}

	if (compact) {
		tau_ai_provider summary_provider;
		tau_compaction_options options;
		tau_compaction_result result;

		rc = make_compaction_provider(provider, use_faux, &compaction_faux,
									  &compaction_faux_ready, &summary_provider, &err);
		if (rc == TAU_OK) {
			rc = emit_compaction_start(stdout_writer, json, &err);
			if (rc != TAU_OK) {
				tau_err_set(&err, rc, "cli", "failed to write stdout");
			}
		}
		if (rc == TAU_OK) {
			memset(&options, 0, sizeof(options));
			options.provider = &summary_provider;
			options.base_url = base_url;
			options.api_key = api_key;
			options.provider_id = spec.provider;
			options.model_id = spec.id;
			options.thinking_level = spec.has_thinking ? spec.thinking : NULL;
			options.custom_instructions = prompt;
			options.keep_recent_tokens = settings.compaction_keep_recent_tokens;
			options.require_plan = true;
			tau_compaction_result_init(&result);
			rc = tau_compaction_run(session, &options, &result, &err);
			{
				int end_rc = emit_compaction_end(stdout_writer, json, &result, &err);

				if (end_rc != TAU_OK && rc == TAU_OK) {
					rc = end_rc;
				}
			}
			if (rc == TAU_OK && !json) {
				rc = write_stdout(stdout_writer, result.summary, strlen(result.summary),
								  &err);
				if (rc == TAU_OK) {
					rc = write_stdout(stdout_writer, "\n", 1, &err);
				}
			}
			if (rc == TAU_OK) {
				exit_code = 0;
			} else {
				if (err.code == TAU_OK) {
					tau_err_set(&err, rc, "cli", "failed to write stdout");
				}
				fprintf(stderr, "tau: %s\n", err.message);
				exit_code = (rc == TAU_ERR_STATE || rc == TAU_ERR_INVALID) ? 2 : 1;
			}
			tau_compaction_result_free(&result);
		} else {
			fprintf(stderr, "tau: %s\n", err.message);
			exit_code = 1;
		}
		goto cleanup;
	}

	if (!rpc && settings.compaction_enabled) {
		tau_compaction_plan plan;
		size_t context_window =
			model_info != NULL && model_info->context_window != 0
				? (size_t)model_info->context_window
				: (size_t)TAU_COMPACTION_DEFAULT_CONTEXT_WINDOW;

		tau_compaction_plan_init(&plan);
		rc = tau_compaction_plan_session(session, settings.compaction_keep_recent_tokens,
										 &plan, &err);
		if (rc == TAU_OK && plan.valid &&
			tau_compaction_should_compact(plan.tokens_before, context_window, &settings)) {
			tau_ai_provider summary_provider;
			tau_compaction_options options;

			rc = make_compaction_provider(provider, use_faux, &compaction_faux,
										  &compaction_faux_ready, &summary_provider, &err);
			if (rc == TAU_OK) {
				memset(&options, 0, sizeof(options));
				options.provider = &summary_provider;
				options.base_url = base_url;
				options.api_key = api_key;
				options.provider_id = spec.provider;
				options.model_id = spec.id;
				options.thinking_level = spec.has_thinking ? spec.thinking : NULL;
				options.keep_recent_tokens = settings.compaction_keep_recent_tokens;
				options.require_plan = false;
				rc = tau_compaction_run(session, &options, NULL, &err);
			}
		}
		tau_compaction_plan_free(&plan);
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			goto cleanup;
		}
	}

	if (rpc && !no_session) {
		const char *current_path = tau_session_path(session);

		if (current_path != NULL) {
			rc = tau_path_dirname(current_path, &session_dir, &err);
		} else if (session_dir.len == 0) {
			rc = prepare_session_dir(cwd.data, session_dir_opt, &session_dir, &err);
		}
		if (rc != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			goto cleanup;
		}
	}

	if (rpc) {
		tau_rpc_runtime rpc_runtime;

		memset(&rpc_runtime, 0, sizeof(rpc_runtime));
		rpc_runtime.session = session;
		rpc_runtime.session_slot = &session;
		rpc_runtime.cwd = cwd.data;
		rpc_runtime.session_dir = &session_dir;
		rpc_runtime.no_session = no_session;
		rpc_runtime.settings = &settings;
		rpc_runtime.skills = &skills;
		rpc_runtime.prompt_templates = &prompt_templates;
		rpc_runtime.tool_list = tool_list;
		rpc_runtime.tool_count = tool_count;
		rpc_runtime.system_prompt = built_prompt.data;
		rpc_runtime.provider = provider;
		rpc_runtime.base_url = base_url;
		rpc_runtime.api_key = api_key;
		rpc_runtime.spec = spec;
		rpc_runtime.model_info = model_info;
		rpc_runtime.max_tokens = max_tokens;
	rpc_runtime.max_tokens_override = max_tokens_flag;
		rpc_runtime.use_faux = use_faux;
		rpc_runtime.extension_host = extension_host;
		rpc_runtime.auth = &auth;
		rpc_runtime.api_key_opt = api_key_opt;
	rpc_runtime.no_auth = no_auth;
		rpc_runtime.base_url_override = base_url_opt;
		rpc_runtime.faux = &faux;
		rpc_runtime.faux_ready = &faux_ready;
		rpc_runtime.faux_text = faux_text;
		rpc_runtime.compaction_faux = &compaction_faux;
		rpc_runtime.compaction_faux_ready = &compaction_faux_ready;
		rc = tau_rpc_loop(&rpc_runtime, &err);
		if (rc == TAU_OK) {
			exit_code = 0;
		} else {
			if (err.code == TAU_OK) {
				tau_err_set(&err, rc, "cli", "RPC loop failed");
			}
			fprintf(stderr, "tau: %s\n", err.message);
			exit_code = 1;
		}
		goto cleanup;
	}

	memset(&config, 0, sizeof(config));
	config.provider = provider;
	config.base_url = base_url;
	config.api_key = api_key;
	config.model = spec.id;
	config.system_prompt = built_prompt.data;
	config.tools = tool_list;
	config.tool_len = tool_count;
	config.tool_mode = TAU_AGENT_TOOL_PARALLEL;
	config.max_tokens = max_tokens;
	config.thinking_level = spec.has_thinking ? spec.thinking : NULL;
	if (json) {
		config.on_event = json_event_cb;
		config.event_ctx = &out;
	} else {
		config.on_event = text_event_cb;
		config.event_ctx = &text_out;
	}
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
	rc = tau_agent_prompt_message(agent, &prompt_message, &err);
	if (rc != TAU_OK) {
		if (!(json ? out.failed : text_out.failed)) {
			fprintf(stderr, "tau: %s\n", err.message);
		}
		goto cleanup;
	}
	if (json ? out.failed : text_out.failed) {
		goto cleanup;
	}
	if (!json && text_out.wrote && text_out.last != '\n') {
		if (tau_stdout_writer_write(stdout_writer, "\n", 1, &err) != TAU_OK) {
			fprintf(stderr, "tau: %s\n", err.message);
			goto cleanup;
		}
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
	free(tool_list);
	tau_mcp_manager_free(mcp_manager);
	tau_extension_host_free(extension_host);
	tau_ai_message_free(&prompt_message);
	tau_session_free(session);
	tau_coding_tools_free(&tools);
	if (faux_ready) {
		tau_ai_faux_free(&faux);
	}
	if (compaction_faux_ready) {
		tau_ai_faux_free(&compaction_faux);
	}
	tau_ai_auth_free(&auth);
	tau_skills_free(&skills);
	tau_prompt_templates_free(&prompt_templates);
	tau_str_free(&expanded_skill);
	tau_str_free(&expanded_prompt);
	tau_str_free(&command_prompt);
	free(skill_paths);
	free(prompt_template_paths);
	free(file_paths);
	free(extension_paths);
	tau_str_free(&built_prompt);
	tau_str_free(&settings_tools_csv);
	tau_str_free(&append_prompt_text);
	tau_str_free(&system_prompt_text);
	tau_str_free(&append_prompt);
	tau_str_free(&agent_dir);
	tau_context_files_free(&context);
	tau_settings_free(&settings);
	tau_str_free(&header);
	tau_str_free(&target_path);
	tau_str_free(&source_path);
	tau_str_free(&session_dir);
	tau_str_free(&cwd);
	if (stdout_writer != NULL) {
		tau_err close_err;

		tau_err_clear(&close_err);
		if (tau_stdout_writer_close(stdout_writer, &close_err) != TAU_OK) {
			fprintf(stderr, "tau: %s\n", close_err.message);
			if (exit_code == 0) {
				exit_code = 1;
			}
		}
	}
	return exit_code;
}

static int cmd_models(int argc, char **argv) {
	const tau_ai_model *matches[128];
	const char *query = NULL;
	tau_settings settings;
	tau_str cwd;
	tau_str agent_dir;
	tau_err err;
	bool project_trusted = false;
	size_t count;
	size_t i;
	int rc;
	int exit_code = 0;

	if (argc < 3 || strcmp(argv[2], "list") != 0 || argc > 4) {
		fprintf(stderr, "usage: tau models list [query]\n");
		return 2;
	}
	if (argc == 4) {
		query = argv[3];
	}
	tau_str_init(&cwd);
	tau_str_init(&agent_dir);
	tau_settings_init(&settings);
	tau_err_clear(&err);
	rc = tau_proc_cwd(&cwd, &err);
	if (rc == TAU_OK) {
		rc = tau_settings_load_trusted(cwd.data, false, &settings, &err);
	}
	if (rc == TAU_OK) {
		rc = tau_settings_agent_dir(&agent_dir, &err);
	}
	if (rc == TAU_OK) {
		rc = tau_project_trust_resolve(cwd.data, agent_dir.data, false, false,
									   settings.default_project_trust, &project_trusted,
									   &err);
	}
	if (rc == TAU_OK && project_trusted) {
		rc = tau_settings_load_trusted(cwd.data, true, &settings, &err);
	}
	if (rc == TAU_OK) {
		rc = tau_models_config_load(cwd.data, agent_dir.data, project_trusted, &err);
	}
	if (rc != TAU_OK) {
		fprintf(stderr, "tau: %s\n", err.message);
		exit_code = 2;
	} else {
		count = tau_ai_catalog_search(query, matches,
									  sizeof(matches) / sizeof(matches[0]));
		for (i = 0; i < count; i++) {
			const tau_ai_model *model = matches[i];
			printf("%s/%s\t%s\tcontext=%u\tmax=%u\treasoning=%s\n", model->provider,
				   model->id, model->name, (unsigned)model->context_window,
				   (unsigned)model->max_tokens, model->reasoning ? "yes" : "no");
		}
	}
	tau_settings_free(&settings);
	tau_str_free(&agent_dir);
	tau_str_free(&cwd);
	return exit_code;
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
		return cmd_agent(argc, argv, true, false);
	}
	if (strcmp(mode, "rpc") == 0) {
		return cmd_agent(argc, argv, false, true);
	}
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--print") == 0 ||
			strcmp(argv[i], "--compact") == 0) {
			return cmd_agent(argc, argv, false, false);
		}
	}
	print_usage(stderr);
	return 2;
}
