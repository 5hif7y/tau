#include "coding/export_html.h"

#include "platform/fs.h"
#include "platform/path.h"

#include <stdlib.h>
#include <string.h>

static int append_escaped(tau_str *out, const char *text, size_t len, tau_err *err) {
	size_t i;

	if (text == NULL) {
		return TAU_OK;
	}
	for (i = 0; i < len; i++) {
		unsigned char byte = (unsigned char)text[i];
		const char *replacement = NULL;

		switch (byte) {
		case '&':
			replacement = "&amp;";
			break;
		case '<':
			replacement = "&lt;";
			break;
		case '>':
			replacement = "&gt;";
			break;
		case '"':
			replacement = "&quot;";
			break;
		case '\'':
			replacement = "&#39;";
			break;
		default:
			break;
		}
		if (replacement != NULL) {
			if (tau_str_append_cstr(out, replacement, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
		} else if (byte == '\0' || (byte < 0x20 && byte != '\n' && byte != '\r' && byte != '\t')) {
			continue;
		} else {
			char value = (char)byte;

			if (tau_str_append(out, &value, 1, err) != TAU_OK) {
				return err != NULL ? err->code : TAU_ERR_NOMEM;
			}
		}
	}
	return TAU_OK;
}

static int append_escaped_cstr(tau_str *out, const char *text, tau_err *err) {
	return append_escaped(out, text, text != NULL ? strlen(text) : 0, err);
}

static const char *role_label(tau_ai_role role) {
	switch (role) {
	case TAU_AI_ROLE_USER:
		return "User";
	case TAU_AI_ROLE_ASSISTANT:
		return "Assistant";
	case TAU_AI_ROLE_TOOL_RESULT:
		return "Tool result";
	case TAU_AI_ROLE_SYSTEM:
		return "System";
	default:
		return "Message";
	}
}

static const char *role_class(tau_ai_role role) {
	switch (role) {
	case TAU_AI_ROLE_USER:
		return "user";
	case TAU_AI_ROLE_ASSISTANT:
		return "assistant";
	case TAU_AI_ROLE_TOOL_RESULT:
		return "tool";
	case TAU_AI_ROLE_SYSTEM:
		return "system";
	default:
		return "message";
	}
}

static int render_content(tau_str *html, const tau_ai_content *content, tau_err *err) {
	size_t i;
	int rc = TAU_OK;

	if (content == NULL) {
		return TAU_OK;
	}
	switch (content->type) {
	case TAU_AI_CONTENT_TEXT:
		rc = tau_str_append_cstr(html, "<div class=\"text\">", err);
		if (rc == TAU_OK) {
			rc = append_escaped(html, content->text, content->text_len, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n", err);
		}
		break;
	case TAU_AI_CONTENT_THINKING:
		rc = tau_str_append_cstr(html, "<details class=\"thinking\"><summary>Thinking</summary><pre>",
								 err);
		if (rc == TAU_OK) {
			rc = append_escaped(html, content->text, content->text_len, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</pre></details>\n", err);
		}
		break;
	case TAU_AI_CONTENT_IMAGE:
		rc = tau_str_append_cstr(html, "<div class=\"image\">[image", err);
		if (rc == TAU_OK && content->mime_type != NULL) {
			rc = tau_str_append_cstr(html, ": ", err);
		}
		if (rc == TAU_OK && content->mime_type != NULL) {
			rc = append_escaped_cstr(html, content->mime_type, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "]</div>\n", err);
		}
		break;
	case TAU_AI_CONTENT_TOOL_CALL:
		rc = tau_str_append_cstr(html, "<div class=\"tool-call\"><div class=\"tool-name\">Tool: ",
								 err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, content->tool_name, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div><pre>", err);
		}
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, content->arguments_json, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</pre></div>\n", err);
		}
		break;
	case TAU_AI_CONTENT_TOOL_RESULT:
		rc = tau_str_append_cstr(html,
								 content->is_error ? "<div class=\"tool-result error\">"
												   : "<div class=\"tool-result\">",
								 err);
		if (rc == TAU_OK && content->tool_name != NULL) {
			rc = tau_str_append_cstr(html, "<div class=\"tool-name\">Tool: ", err);
			if (rc == TAU_OK) {
				rc = append_escaped_cstr(html, content->tool_name, err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(html, "</div>", err);
			}
		}
		for (i = 0; rc == TAU_OK && i < content->part_len; i++) {
			rc = render_content(html, &content->parts[i], err);
		}
		if (rc == TAU_OK && content->part_len == 0 && content->text != NULL) {
			rc = tau_str_append_cstr(html, "<pre>", err);
			if (rc == TAU_OK) {
				rc = append_escaped(html, content->text, content->text_len, err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(html, "</pre>", err);
			}
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n", err);
		}
		break;
	}
	return rc;
}

static int render_message(tau_str *html, const tau_ai_message *message, const char *timestamp,
						  tau_err *err) {
	size_t i;
	int rc;

	rc = tau_str_appendf(html, err, "<article class=\"message %s\">\n<header><span class=\"role\">%s</span>",
						 role_class(message->role), role_label(message->role));
	if (rc == TAU_OK && timestamp != NULL && timestamp[0] != '\0') {
		rc = tau_str_append_cstr(html, "<time>", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, timestamp, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</time>", err);
		}
	}
	if (rc == TAU_OK && message->provider != NULL && message->model != NULL) {
		rc = tau_str_append_cstr(html, "<span class=\"meta\">", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, message->provider, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "/", err);
		}
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, message->model, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</span>", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</header>\n", err);
	}
	for (i = 0; rc == TAU_OK && i < message->content_len; i++) {
		rc = render_content(html, &message->content[i], err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</article>\n", err);
	}
	return rc;
}

static int render_compaction(tau_str *html, const tau_session_entry_view *view, tau_err *err) {
	int rc;

	rc = tau_str_append_cstr(html, "<article class=\"message compaction\">\n"
								   "<header><span class=\"role\">Compaction</span></header>\n<pre>",
							 err);
	if (rc == TAU_OK) {
		rc = append_escaped_cstr(html, view->summary, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</pre>\n</article>\n", err);
	}
	return rc;
}

static int render_branch(tau_str *html, const tau_session *session, tau_err *err) {
	size_t *indices = NULL;
	size_t count = 0;
	size_t i;
	int rc;

	rc = tau_session_branch_indices(session, &indices, &count, err);
	if (rc != TAU_OK) {
		return rc;
	}
	for (i = 0; rc == TAU_OK && i < count; i++) {
		tau_session_entry_view view;

		rc = tau_session_entry_at(session, indices[i], &view);
		if (rc != TAU_OK) {
			break;
		}
		if (view.type == NULL) {
			continue;
		}
		if (strcmp(view.type, "message") == 0 && view.message != NULL) {
			rc = render_message(html, view.message, view.timestamp, err);
		} else if (strcmp(view.type, "compaction") == 0 && view.summary != NULL) {
			rc = render_compaction(html, &view, err);
		}
	}
	free(indices);
	return rc;
}

static int resolve_output_path(const tau_session *session, const char *output_path,
							   const char *cwd, tau_str *out, tau_err *err) {
	tau_str expanded;
	tau_str base;
	tau_str name;
	int rc;

	tau_str_init(&expanded);
	tau_str_init(&base);
	tau_str_init(&name);
	if (output_path != NULL && output_path[0] != '\0') {
		rc = tau_path_expand_tilde(output_path, &expanded, err);
		if (rc == TAU_OK) {
			if (tau_path_is_absolute(tau_str_cstr(&expanded))) {
				rc = tau_str_set(out, expanded.data, expanded.len, err);
			} else {
				rc = tau_path_join(out, cwd, tau_str_cstr(&expanded), err);
			}
		}
	} else {
		const char *session_path = tau_session_path(session);
		size_t stem_len;

		rc = tau_path_basename(session_path, &base, err);
		if (rc == TAU_OK) {
			stem_len = base.len;
			if (stem_len > 6 && strcmp(base.data + stem_len - 6, ".jsonl") == 0) {
				stem_len -= 6;
			}
			if (stem_len == 0) {
				rc = tau_str_appendf(&name, err, "tau-session-%s.html",
									 tau_session_id(session));
			} else {
				rc = tau_str_appendf(&name, err, "tau-session-%.*s.html", (int)stem_len,
									 base.data);
			}
		}
		if (rc == TAU_OK) {
			rc = tau_path_join(out, cwd, tau_str_cstr(&name), err);
		}
	}
	tau_str_free(&expanded);
	tau_str_free(&base);
	tau_str_free(&name);
	return rc;
}

static int append_html_header(tau_str *html, const tau_session *session, tau_err *err) {
	const char *name = tau_session_name(session);
	int rc;

	rc = tau_str_append_cstr(html,
							 "<!doctype html>\n<html lang=\"en\">\n<head>\n"
							 "<meta charset=\"utf-8\">\n"
							 "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
							 "<meta name=\"generator\" content=\"tau\">\n<title>Tau session ",
							 err);
	if (rc == TAU_OK) {
		rc = append_escaped_cstr(html, tau_session_id(session), err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html,
								 "</title>\n<style>\n"
								 ":root{color-scheme:dark}body{margin:0;background:#111;color:#e6e6e6;"
								 "font-family:ui-sans-serif,system-ui,-apple-system,'Segoe UI',sans-serif;"
								 "line-height:1.5}header.top{padding:2rem 1rem;border-bottom:1px solid #333;"
								 "max-width:900px;margin:0 auto}h1{margin:0 0 .5rem;font-size:1.5rem}"
								 ".meta{color:#9a9a9a;font-size:.9rem;margin-right:1rem}"
								 "main{max-width:900px;margin:0 auto;padding:1rem}"
								 ".message{border:1px solid #333;border-radius:8px;padding:1rem;"
								 "margin:1rem 0;background:#181818}.message.user{border-color:#2d4f7c}"
								 ".message.assistant{border-color:#3f5f3f}.message.tool{border-color:#5a4a2a}"
								 ".message.compaction{border-color:#5b4a66}.message header{display:flex;"
								 "gap:.75rem;align-items:baseline;margin-bottom:.5rem;flex-wrap:wrap}"
								 ".role{font-weight:600;text-transform:uppercase;font-size:.75rem;"
								 "letter-spacing:.08em;color:#aaa}.text{white-space:pre-wrap;overflow-wrap:anywhere}"
								 "pre{white-space:pre-wrap;overflow-wrap:anywhere;background:#0b0b0b;"
								 "padding:.75rem;border-radius:6px;margin:.5rem 0}.thinking{margin:.5rem 0}"
								 ".tool-call,.tool-result{margin:.75rem 0;padding:.75rem;border-radius:6px;"
								 "background:#0f0f0f}.tool-name{font-weight:600;color:#c9b37e}"
								 ".tool-result.error{border-left:3px solid #b44}.image{color:#9a9a9a}"
								 "time{color:#777;font-size:.8rem}details summary{cursor:pointer;color:#aaa}"
								 "</style>\n</head>\n<body>\n<header class=\"top\">\n<h1>Tau session</h1>\n",
								 err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "<div class=\"meta\">id: ", err);
	}
	if (rc == TAU_OK) {
		rc = append_escaped_cstr(html, tau_session_id(session), err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</div>\n", err);
	}
	if (rc == TAU_OK && name != NULL && name[0] != '\0') {
		rc = tau_str_append_cstr(html, "<div class=\"meta\">name: ", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, name, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "<div class=\"meta\">cwd: ", err);
	}
	if (rc == TAU_OK) {
		rc = append_escaped_cstr(html, tau_session_cwd(session), err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</div>\n</header>\n<main>\n", err);
	}
	return rc;
}

int tau_export_html(const tau_session *session, const char *output_path, const char *cwd,
					char **out_path, tau_err *err) {
	const char *session_path;
	tau_str path;
	tau_str html;
	int rc;

	if (out_path == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "export_html", "null output path");
		return TAU_ERR_INVALID;
	}
	*out_path = NULL;
	if (session == NULL || cwd == NULL || cwd[0] == '\0') {
		tau_err_set(err, TAU_ERR_INVALID, "export_html", "null session or cwd");
		return TAU_ERR_INVALID;
	}
	session_path = tau_session_path(session);
	if (session_path == NULL || session_path[0] == '\0') {
		tau_err_set(err, TAU_ERR_INVALID, "export_html",
					"Cannot export in-memory session to HTML");
		return TAU_ERR_INVALID;
	}
	if (!tau_fs_exists(session_path)) {
		tau_err_set(err, TAU_ERR_INVALID, "export_html",
					"Nothing to export yet - start a conversation first");
		return TAU_ERR_INVALID;
	}
	tau_str_init(&path);
	tau_str_init(&html);
	rc = resolve_output_path(session, output_path, cwd, &path, err);
	if (rc == TAU_OK) {
		rc = append_html_header(&html, session, err);
	}
	if (rc == TAU_OK) {
		rc = render_branch(&html, session, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&html, "</main>\n</body>\n</html>\n", err);
	}
	if (rc == TAU_OK) {
		rc = tau_fs_write_file_mode(path.data, html.data, html.len, 0600, err);
	}
	if (rc == TAU_OK) {
		*out_path = strdup(path.data);
		if (*out_path == NULL) {
			tau_err_set(err, TAU_ERR_NOMEM, "export_html",
						"out of memory storing output path");
			rc = TAU_ERR_NOMEM;
		}
	}
	tau_str_free(&path);
	tau_str_free(&html);
	return rc;
}
