#include "coding/export_html.h"

#include "platform/fs.h"
#include "platform/path.h"
#include "platform/time.h"

#include "yyjson.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/*
 * The exporter is deliberately self-contained: CSS, JavaScript, Markdown
 * rendering, and tool renderers are all emitted into one HTML file. No
 * external stylesheet, script, font, or image is referenced.
 */

typedef struct {
	tau_str models;
	tau_str tools;
	size_t message_count;
	size_t tool_call_count;
	size_t bash_count;
	size_t compaction_count;
	size_t event_count;
} export_meta;

static const char *const EXPORT_DARK_VARS =
	"--bg:#0d1117;--panel:#161b22;--panel-2:#21262d;--text:#e6edf3;"
	"--muted:#8b949e;--border:#30363d;--accent:#58a6ff;--user:#172b45;"
	"--assistant:#161b22;--tool:#2d2500;--bash:#321b0b;--danger:#ff7b72;"
	"--code:#0d1117;--shadow:none;color-scheme:dark;";

static const char *const EXPORT_CSS_A =
	":root{color-scheme:light;--bg:#f6f8fa;--panel:#ffffff;--panel-2:#eef1f4;"
	"--text:#1f2328;--muted:#656d76;--border:#d0d7de;--accent:#0969da;"
	"--user:#ddf4ff;--assistant:#f6f8fa;--tool:#fff8c5;--bash:#fff1e5;"
	"--danger:#cf222e;--code:#f6f8fa;--shadow:0 1px 3px rgba(0,0,0,.08)}\n"
	"*{box-sizing:border-box}html,body{margin:0;padding:0}"
	"body{background:var(--bg);color:var(--text);font:15px/1.55 "
	"ui-sans-serif,system-ui,-apple-system,'Segoe UI',sans-serif}"
	"a{color:var(--accent)}code,pre{font-family:ui-monospace,SFMono-Regular,"
	"Menlo,Consolas,monospace}code{background:var(--code);padding:.1em .3em;"
	"border-radius:4px;font-size:.92em}pre{margin:.5rem 0;padding:.75rem;"
	"background:var(--code);border:1px solid var(--border);border-radius:8px;"
	"overflow:auto;white-space:pre-wrap;overflow-wrap:anywhere}"
	".layout{display:flex;min-height:100vh}"
	".sidebar{width:280px;flex:0 0 280px;background:var(--panel);"
	"border-right:1px solid var(--border);padding:1.25rem;position:sticky;"
	"top:0;height:100vh;overflow:auto}"
	".brand{font-size:1.1rem;font-weight:750;letter-spacing:.02em;"
	"margin:0 0 1.25rem;color:var(--text)}.brand-mark{color:var(--accent)}"
	".sidebar-section{margin:0 0 1.2rem}.sidebar-title{font-size:.72rem;"
	"text-transform:uppercase;letter-spacing:.1em;color:var(--muted);"
	"font-weight:700;margin:0 0 .45rem}.stat{display:flex;justify-content:"
	"space-between;gap:.75rem;padding:.18rem 0;color:var(--muted);"
	"font-size:.9rem}.stat strong{color:var(--text);font-weight:650}"
	".chips{display:flex;flex-wrap:wrap;gap:.3rem}.chip{display:inline-block;"
	"padding:.1rem .45rem;border:1px solid var(--border);border-radius:999px;"
	"font-size:.8rem;background:var(--panel-2);color:var(--text)}"
	".content{flex:1;min-width:0;max-width:1000px;margin:0 auto;"
	"padding:2rem 1.25rem 4rem}.top{padding:0 0 1.25rem;"
	"border-bottom:1px solid var(--border);margin-bottom:1rem}"
	"h1{margin:0 0 .6rem;font-size:1.45rem;line-height:1.25}"
	".meta{color:var(--muted);font-size:.9rem;margin:.12rem 0;"
	"overflow-wrap:anywhere}.messages{display:block}"
	".message{border:1px solid var(--border);border-radius:12px;"
	"padding:1rem 1.1rem;margin:1rem 0;background:var(--panel);"
	"box-shadow:var(--shadow)}.message.user{background:var(--user);"
	"border-left:4px solid var(--accent)}.message.assistant{"
	"background:var(--assistant);border-left:4px solid #2da44e}"
	".message.tool{background:var(--tool);border-left:4px solid #bf8700}"
	".message.bash-execution{background:var(--bash);"
	"border-left:4px solid #bc4c00}.message.compaction,"
	".message.branch-summary{border-left:4px solid #8250df}"
	".message.custom{background:var(--panel-2);border-left:4px solid #1f883d}"
	".custom-image img{max-width:100%;border-radius:8px;"
	"border:1px solid var(--border)}"
	".message header{display:flex;gap:.65rem;align-items:baseline;"
	"flex-wrap:wrap;margin-bottom:.5rem}.role{font-weight:700;"
	"text-transform:uppercase;font-size:.72rem;letter-spacing:.09em;"
	"color:var(--muted)}.badge{display:inline-block;padding:.05rem .4rem;"
	"border:1px solid var(--border);border-radius:999px;font-size:.72rem;"
	"color:var(--muted)}.badge.excluded{border-color:#bf8700;color:#9a6700}"
	"time{color:var(--muted);font-size:.8rem}";

static const char *const EXPORT_CSS_B =
	".markdown p{margin:.45rem 0}.markdown h1,.markdown h2,.markdown h3,"
	".markdown h4,.markdown h5,.markdown h6{margin:.8rem 0 .4rem;"
	"line-height:1.25}.markdown h1{font-size:1.35rem}.markdown h2{"
	"font-size:1.2rem}.markdown h3{font-size:1.08rem}.markdown ul,"
	".markdown ol{margin:.5rem 0;padding-left:1.5rem}.markdown li{"
	"margin:.18rem 0}.markdown blockquote{margin:.6rem 0;padding:.3rem .8rem;"
	"border-left:3px solid var(--border);color:var(--muted)}"
	".markdown hr{border:0;border-top:1px solid var(--border);margin:1rem 0}"
	".markdown a{text-decoration:underline}.markdown table{border-collapse:"
	"collapse;margin:.6rem 0}.markdown th,.markdown td{border:1px solid "
	"var(--border);padding:.3rem .55rem;text-align:left}"
	".thinking{margin:.5rem 0}.thinking summary{cursor:pointer;"
	"color:var(--muted);font-size:.9rem}.thinking .markdown{"
	"border-left:2px solid var(--border);padding-left:.75rem;margin-top:.5rem}"
	".tool-call,.tool-result{margin:.75rem 0;padding:.75rem;"
	"border:1px solid var(--border);border-radius:8px;background:var(--panel-2)}"
	".tool-call{border-left:3px solid #bf8700}.tool-result{"
	"border-left:3px solid #2da44e}.tool-result.error{"
	"border-left-color:var(--danger)}.tool-head{display:flex;gap:.5rem;"
	"align-items:baseline;flex-wrap:wrap;margin-bottom:.35rem}"
	".tool-name{font-weight:650;color:var(--text)}.tool-id,.muted{"
	"color:var(--muted);font-size:.85rem}.tool-summary{color:var(--muted);"
	"font-size:.9rem;margin:.25rem 0;overflow-wrap:anywhere}"
	".tool-command,.tool-output,.tool-content,.tool-args{"
	"background:var(--panel);border-color:var(--border)}"
	".bash-command{display:flex;gap:.45rem;align-items:flex-start;"
	"font-family:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;"
	"overflow-wrap:anywhere}.bash-prompt{color:#bc4c00;font-weight:750}"
	".bash-command code{background:transparent;padding:0;font-size:.95em}"
	".bash-status{color:var(--muted);font-size:.85rem;margin-top:.5rem;"
	"overflow-wrap:anywhere}.event{display:flex;gap:.55rem;align-items:baseline;"
	"flex-wrap:wrap;color:var(--muted);font-size:.88rem;margin:.6rem 0;"
	"padding:.35rem .6rem;border:1px dashed var(--border);border-radius:8px}"
	".event-kind{font-weight:700;text-transform:uppercase;font-size:.7rem;"
	"letter-spacing:.08em;color:var(--text)}.message-error{color:var(--danger);"
	"font-weight:600;margin:.35rem 0}.image{color:var(--muted)}"
	"#theme-toggle{position:fixed;top:1rem;right:1rem;z-index:10;"
	"background:var(--panel);color:var(--text);border:1px solid var(--border);"
	"border-radius:999px;padding:.35rem .7rem;font:inherit;font-size:.82rem;"
	"cursor:pointer;box-shadow:var(--shadow)}#theme-toggle:hover{"
	"border-color:var(--accent);color:var(--accent)}"
	"@media(max-width:800px){.layout{display:block}.sidebar{position:static;"
	"width:auto;height:auto;border-right:0;border-bottom:1px solid "
	"var(--border)}.content{padding:1rem 1rem 3rem}#theme-toggle{top:.75rem;"
	"right:.75rem}}";

static const char *const EXPORT_JS =
	"(function(){var root=document.documentElement;var key='tau-theme';"
	"var saved=null;try{saved=localStorage.getItem(key)}catch(e){}"
	"if(saved==='dark'||saved==='light'){root.dataset.theme=saved}"
	"var btn=document.getElementById('theme-toggle');"
	"function dark(){if(root.dataset.theme){return root.dataset.theme==='dark'}"
	"return window.matchMedia&&window.matchMedia('(prefers-color-scheme: dark)')"
	".matches}function update(){if(!btn){return}btn.textContent=dark()?"
	"'Light':'Dark';btn.setAttribute('aria-label',dark()?"
	"'Switch to light theme':'Switch to dark theme')}"
	"if(btn){btn.addEventListener('click',function(){var next=dark()?"
	"'light':'dark';root.dataset.theme=next;try{localStorage.setItem(key,next)}"
	"catch(e){}update()})}update()})();";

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

static void meta_init(export_meta *meta) {
	memset(meta, 0, sizeof(*meta));
	tau_str_init(&meta->models);
	tau_str_init(&meta->tools);
}

static void meta_free(export_meta *meta) {
	tau_str_free(&meta->models);
	tau_str_free(&meta->tools);
}

static bool list_contains(const tau_str *list, const char *value) {
	size_t pos = 0;
	size_t value_len = strlen(value);

	while (pos < list->len) {
		const char *start = list->data + pos;
		const char *newline = memchr(start, '\n', list->len - pos);
		size_t len = newline != NULL ? (size_t)(newline - start) : list->len - pos;

		if (len == value_len && memcmp(start, value, len) == 0) {
			return true;
		}
		if (newline == NULL) {
			break;
		}
		pos += len + 1;
	}
	return false;
}

static int meta_add_unique(tau_str *list, const char *value, tau_err *err) {
	int rc;

	if (value == NULL || value[0] == '\0' || list_contains(list, value)) {
		return TAU_OK;
	}
	rc = tau_str_append_cstr(list, value, err);
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(list, "\n", err);
	}
	return rc;
}

static int append_chips(tau_str *html, const tau_str *list, const char *empty, tau_err *err) {
	size_t pos = 0;
	int rc = TAU_OK;

	if (list->len == 0) {
		return tau_str_appendf(html, err, "<span class=\"muted\">%s</span>", empty);
	}
	while (rc == TAU_OK && pos < list->len) {
		const char *start = list->data + pos;
		const char *newline = memchr(start, '\n', list->len - pos);
		size_t len = newline != NULL ? (size_t)(newline - start) : list->len - pos;

		rc = tau_str_append_cstr(html, "<span class=\"chip\">", err);
		if (rc == TAU_OK) {
			rc = append_escaped(html, start, len, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</span>", err);
		}
		if (newline == NULL) {
			break;
		}
		pos += len + 1;
	}
	return rc;
}

static void format_time_ms(int64_t ms, char *out, size_t cap) {
	time_t seconds;
	struct tm tm_value;

	if (cap == 0) {
		return;
	}
	if (ms <= 0 || (seconds = (time_t)(ms / 1000), gmtime_r(&seconds, &tm_value) == NULL) ||
		strftime(out, cap, "%Y-%m-%d %H:%M:%S UTC", &tm_value) == 0) {
		(void)snprintf(out, cap, "unknown");
	}
}

static bool is_md_punctuation(char ch) {
	return strchr("\\`*_{}[]()#+-.!>~|", ch) != NULL;
}

static size_t find_sequence(const char *text, size_t start, size_t len, const char *needle,
							size_t needle_len) {
	size_t i;

	if (needle_len == 0) {
		return SIZE_MAX;
	}
	for (i = start; i + needle_len <= len; i++) {
		if (text[i] == '\\') {
			i++;
			continue;
		}
		if (memcmp(text + i, needle, needle_len) == 0) {
			return i;
		}
	}
	return SIZE_MAX;
}

static bool safe_url(const char *url, size_t len) {
	size_t i = 0;

	while (i < len && isspace((unsigned char)url[i])) {
		i++;
	}
	if (i + 11 <= len && strncasecmp(url + i, "javascript:", 11) == 0) {
		return false;
	}
	if (i + 5 <= len && strncasecmp(url + i, "data:", 5) == 0) {
		return false;
	}
	if (i + 9 <= len && strncasecmp(url + i, "vbscript:", 9) == 0) {
		return false;
	}
	return true;
}

static int append_inline_md_depth(tau_str *out, const char *text, size_t len, unsigned depth,
								  tau_err *err);

static int try_append_inline_link(tau_str *out, const char *text, size_t start, size_t len,
								  unsigned depth, size_t *consumed, tau_err *err) {
	size_t close;
	size_t end;
	size_t url_start;
	size_t url_len;
	int rc;

	*consumed = 0;
	close = find_sequence(text, start + 1, len, "]", 1);
	if (close == SIZE_MAX || close + 1 >= len || text[close + 1] != '(') {
		return TAU_OK;
	}
	end = find_sequence(text, close + 2, len, ")", 1);
	if (end == SIZE_MAX) {
		return TAU_OK;
	}
	url_start = close + 2;
	url_len = end - url_start;
	if (!safe_url(text + url_start, url_len)) {
		return TAU_OK;
	}
	rc = tau_str_append_cstr(out, "<a href=\"", err);
	if (rc == TAU_OK) {
		rc = append_escaped(out, text + url_start, url_len, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(out, "\" rel=\"noreferrer noopener\">", err);
	}
	if (rc == TAU_OK) {
		rc = append_inline_md_depth(out, text + start + 1, close - start - 1, depth + 1, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(out, "</a>", err);
	}
	if (rc == TAU_OK) {
		*consumed = end + 1;
	}
	return rc;
}

static int append_inline_md_depth(tau_str *out, const char *text, size_t len, unsigned depth,
								  tau_err *err) {
	size_t i = 0;
	int rc = TAU_OK;

	if (depth > 8) {
		return append_escaped(out, text, len, err);
	}
	while (rc == TAU_OK && i < len) {
		char ch = text[i];

		if (ch == '\\' && i + 1 < len && is_md_punctuation(text[i + 1])) {
			rc = append_escaped(out, text + i + 1, 1, err);
			i += 2;
			continue;
		}
		if (ch == '`') {
			size_t close = find_sequence(text, i + 1, len, "`", 1);

			if (close != SIZE_MAX) {
				rc = tau_str_append_cstr(out, "<code>", err);
				if (rc == TAU_OK) {
					rc = append_escaped(out, text + i + 1, close - i - 1, err);
				}
				if (rc == TAU_OK) {
					rc = tau_str_append_cstr(out, "</code>", err);
				}
				i = close + 1;
				continue;
			}
		}
		if (ch == '~' && i + 1 < len && text[i + 1] == '~') {
			size_t close = find_sequence(text, i + 2, len, "~~", 2);

			if (close != SIZE_MAX) {
				rc = tau_str_append_cstr(out, "<del>", err);
				if (rc == TAU_OK) {
					rc = append_inline_md_depth(out, text + i + 2, close - i - 2, depth + 1,
												err);
				}
				if (rc == TAU_OK) {
					rc = tau_str_append_cstr(out, "</del>", err);
				}
				i = close + 2;
				continue;
			}
		}
		if ((ch == '*' || ch == '_') && i + 1 < len && text[i + 1] == ch) {
			size_t close = find_sequence(text, i + 2, len, ch == '*' ? "**" : "__", 2);

			if (close != SIZE_MAX && close > i + 2) {
				rc = tau_str_append_cstr(out, "<strong>", err);
				if (rc == TAU_OK) {
					rc = append_inline_md_depth(out, text + i + 2, close - i - 2, depth + 1,
												err);
				}
				if (rc == TAU_OK) {
					rc = tau_str_append_cstr(out, "</strong>", err);
				}
				i = close + 2;
				continue;
			}
		}
		if (ch == '*' || ch == '_') {
			size_t close = find_sequence(text, i + 1, len, ch == '*' ? "*" : "_", 1);

			if (close != SIZE_MAX && close > i + 1) {
				rc = tau_str_append_cstr(out, "<em>", err);
				if (rc == TAU_OK) {
					rc = append_inline_md_depth(out, text + i + 1, close - i - 1, depth + 1,
												err);
				}
				if (rc == TAU_OK) {
					rc = tau_str_append_cstr(out, "</em>", err);
				}
				i = close + 1;
				continue;
			}
		}
		if (ch == '[') {
			size_t consumed = 0;

			rc = try_append_inline_link(out, text, i, len, depth, &consumed, err);
			if (rc != TAU_OK) {
				break;
			}
			if (consumed > i) {
				i = consumed;
				continue;
			}
		}
		rc = append_escaped(out, text + i, 1, err);
		i++;
	}
	return rc;
}

static int append_inline_md(tau_str *out, const char *text, size_t len, tau_err *err) {
	return append_inline_md_depth(out, text, len, 0, err);
}

static bool next_line(const char *text, size_t len, size_t *pos, const char **line,
					  size_t *line_len, size_t *next_pos) {
	const char *start;
	const char *newline;

	if (*pos >= len) {
		return false;
	}
	start = text + *pos;
	newline = memchr(start, '\n', len - *pos);
	if (newline != NULL) {
		*line = start;
		*line_len = (size_t)(newline - start);
		*next_pos = (size_t)(newline - text) + 1;
	} else {
		*line = start;
		*line_len = len - *pos;
		*next_pos = len;
	}
	if (*line_len > 0 && (*line)[*line_len - 1] == '\r') {
		(*line_len)--;
	}
	*pos = *next_pos;
	return true;
}

static void trim_range(const char *line, size_t len, size_t *start, size_t *out_len) {
	size_t begin = 0;
	size_t end = len;

	while (begin < end && isspace((unsigned char)line[begin])) {
		begin++;
	}
	while (end > begin && isspace((unsigned char)line[end - 1])) {
		end--;
	}
	*start = begin;
	*out_len = end - begin;
}

static bool is_fence_start(const char *line, size_t start, size_t len, char *fence_char,
						   size_t *fence_len) {
	size_t count = 0;
	char ch;

	if (start >= len || (line[start] != '`' && line[start] != '~')) {
		return false;
	}
	ch = line[start];
	while (start + count < len && line[start + count] == ch) {
		count++;
	}
	if (count < 3) {
		return false;
	}
	*fence_char = ch;
	*fence_len = count;
	return true;
}

static bool is_heading(const char *line, size_t start, size_t len, size_t *level,
					   size_t *content_start) {
	size_t count = 0;

	while (start + count < len && line[start + count] == '#' && count < 6) {
		count++;
	}
	if (count == 0 || (start + count < len && line[start + count] != ' ')) {
		return false;
	}
	*level = count;
	*content_start = start + count;
	while (*content_start < len && line[*content_start] == ' ') {
		(*content_start)++;
	}
	return true;
}

static bool is_horizontal_rule(const char *line, size_t start, size_t len) {
	char ch;
	size_t count = 0;
	size_t i;

	if (start >= len) {
		return false;
	}
	ch = line[start];
	if (ch != '-' && ch != '*' && ch != '_') {
		return false;
	}
	for (i = start; i < len; i++) {
		if (line[i] == ch) {
			count++;
		} else if (!isspace((unsigned char)line[i])) {
			return false;
		}
	}
	return count >= 3;
}

static bool is_list_item(const char *line, size_t start, size_t len, bool *ordered,
						 size_t *content_start) {
	size_t i;

	if (start >= len) {
		return false;
	}
	if ((line[start] == '-' || line[start] == '*' || line[start] == '+') &&
		start + 1 < len && isspace((unsigned char)line[start + 1])) {
		*ordered = false;
		*content_start = start + 1;
		while (*content_start < len && isspace((unsigned char)line[*content_start])) {
			(*content_start)++;
		}
		return true;
	}
	i = start;
	while (i < len && isdigit((unsigned char)line[i])) {
		i++;
	}
	if (i > start && i + 1 < len && (line[i] == '.' || line[i] == ')') &&
		isspace((unsigned char)line[i + 1])) {
		*ordered = true;
		*content_start = i + 1;
		while (*content_start < len && isspace((unsigned char)line[*content_start])) {
			(*content_start)++;
		}
		return true;
	}
	return false;
}

static int render_fence(tau_str *html, const char *text, size_t len, size_t *pos,
						const char *line, size_t start, size_t line_len, char fence_char,
						size_t fence_len, tau_err *err) {
	const char *scan_line;
	size_t scan_len;
	size_t next_pos;
	size_t lang_start;
	size_t lang_len;
	int rc;

	lang_start = start + fence_len;
	lang_len = line_len > lang_start ? line_len - lang_start : 0;
	while (lang_len > 0 && isspace((unsigned char)line[lang_start])) {
		lang_start++;
		lang_len--;
	}
	while (lang_len > 0 && isspace((unsigned char)line[lang_start + lang_len - 1])) {
		lang_len--;
	}
	rc = tau_str_append_cstr(html, "<pre><code", err);
	if (rc == TAU_OK && lang_len > 0) {
		rc = tau_str_append_cstr(html, " class=\"language-", err);
		if (rc == TAU_OK) {
			rc = append_escaped(html, line + lang_start, lang_len, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "\"", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, ">", err);
	}
	while (rc == TAU_OK && next_line(text, len, pos, &scan_line, &scan_len, &next_pos)) {
		size_t trimmed_start;
		size_t trimmed_len;
		size_t count = 0;

		trim_range(scan_line, scan_len, &trimmed_start, &trimmed_len);
		if (trimmed_len >= fence_len && scan_line[trimmed_start] == fence_char) {
			while (count < trimmed_len && scan_line[trimmed_start + count] == fence_char) {
				count++;
			}
			if (count >= fence_len) {
				break;
			}
		}
		rc = append_escaped(html, scan_line, scan_len, err);
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "\n", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</code></pre>\n", err);
	}
	return rc;
}

static int markdown_to_html(tau_str *out, const char *text, size_t len, tau_err *err) {
	size_t pos = 0;
	bool paragraph_open = false;
	int rc = TAU_OK;

	if (text == NULL || len == 0) {
		return TAU_OK;
	}
	while (rc == TAU_OK && pos < len) {
		const char *line;
		size_t line_len;
		size_t next_pos;
		size_t start;
		size_t trimmed_len;
		size_t end;

		if (!next_line(text, len, &pos, &line, &line_len, &next_pos)) {
			break;
		}
		(void)next_pos;
		trim_range(line, line_len, &start, &trimmed_len);
		end = start + trimmed_len;
		if (trimmed_len == 0) {
			if (paragraph_open) {
				rc = tau_str_append_cstr(out, "</p>\n", err);
				paragraph_open = false;
			}
			continue;
		}
		{
			char fence_char;
			size_t fence_len;

			if (is_fence_start(line, start, end, &fence_char, &fence_len)) {
				if (paragraph_open) {
					rc = tau_str_append_cstr(out, "</p>\n", err);
					paragraph_open = false;
				}
				if (rc == TAU_OK) {
					rc = render_fence(out, text, len, &pos, line, start, end,
									  fence_char, fence_len, err);
				}
				continue;
			}
		}
		{
			size_t level;
			size_t content_start;

			if (is_heading(line, start, end, &level, &content_start)) {
				if (paragraph_open) {
					rc = tau_str_append_cstr(out, "</p>\n", err);
					paragraph_open = false;
				}
				if (rc == TAU_OK) {
					rc = tau_str_appendf(out, err, "<h%u>", (unsigned)level);
				}
				if (rc == TAU_OK) {
					rc = append_inline_md(out, line + content_start,
										  end - content_start, err);
				}
				if (rc == TAU_OK) {
					rc = tau_str_appendf(out, err, "</h%u>\n", (unsigned)level);
				}
				continue;
			}
		}
		if (is_horizontal_rule(line, start, end)) {
			if (paragraph_open) {
				rc = tau_str_append_cstr(out, "</p>\n", err);
				paragraph_open = false;
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(out, "<hr>\n", err);
			}
			continue;
		}
		if (line[start] == '>') {
			size_t scan_pos = pos;

			if (paragraph_open) {
				rc = tau_str_append_cstr(out, "</p>\n", err);
				paragraph_open = false;
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(out, "<blockquote>\n", err);
			}
			while (rc == TAU_OK) {
				size_t quote_start = start + 1;
				size_t quote_len = end > quote_start ? end - quote_start : 0;

				while (quote_len > 0 && isspace((unsigned char)line[quote_start])) {
					quote_start++;
					quote_len--;
				}
				rc = tau_str_append_cstr(out, "<p>", err);
				if (rc == TAU_OK) {
					rc = append_inline_md(out, line + quote_start, quote_len, err);
				}
				if (rc == TAU_OK) {
					rc = tau_str_append_cstr(out, "</p>\n", err);
				}
				if (rc != TAU_OK) {
					break;
				}
				{
					size_t line_start;

					if (!next_line(text, len, &scan_pos, &line, &line_len, &next_pos)) {
						break;
					}
					line_start = (size_t)(line - text);
					trim_range(line, line_len, &start, &trimmed_len);
					end = start + trimmed_len;
					if (trimmed_len == 0 || line[start] != '>') {
						scan_pos = line_start;
						break;
					}
				}
			}
			pos = scan_pos;
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(out, "</blockquote>\n", err);
			}
			continue;
		}
		{
			bool ordered;
			size_t content_start;

			if (is_list_item(line, start, end, &ordered, &content_start)) {
				size_t scan_pos = pos;
				bool first_ordered = ordered;

				if (paragraph_open) {
					rc = tau_str_append_cstr(out, "</p>\n", err);
					paragraph_open = false;
				}
				if (rc == TAU_OK) {
					rc = tau_str_append_cstr(out, ordered ? "<ol>\n" : "<ul>\n", err);
				}
				while (rc == TAU_OK) {
					bool item_ordered;
					size_t item_start;
					size_t line_start = (size_t)(line - text);

					if (!is_list_item(line, start, end, &item_ordered, &item_start) ||
						item_ordered != first_ordered) {
						scan_pos = line_start;
						break;
					}
					rc = tau_str_append_cstr(out, "<li>", err);
					if (rc == TAU_OK) {
						rc = append_inline_md(out, line + item_start, end - item_start,
											  err);
					}
					if (rc == TAU_OK) {
						rc = tau_str_append_cstr(out, "</li>\n", err);
					}
					if (rc != TAU_OK) {
						break;
					}
					{
						if (!next_line(text, len, &scan_pos, &line, &line_len,
									   &next_pos)) {
							break;
						}
						line_start = (size_t)(line - text);
						trim_range(line, line_len, &start, &trimmed_len);
						end = start + trimmed_len;
						if (trimmed_len == 0) {
							scan_pos = line_start;
							break;
						}
					}
				}
				pos = scan_pos;
				if (rc == TAU_OK) {
					rc = tau_str_append_cstr(out, first_ordered ? "</ol>\n" : "</ul>\n", err);
				}
				continue;
			}
		}
		if (start >= 4 || (line_len > 0 && line[0] == '\t')) {
			size_t scan_pos = pos;

			if (paragraph_open) {
				rc = tau_str_append_cstr(out, "</p>\n", err);
				paragraph_open = false;
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(out, "<pre><code>", err);
			}
			while (rc == TAU_OK) {
				size_t line_start = (size_t)(line - text);

				rc = append_escaped(out, line + start, end - start, err);
				if (rc == TAU_OK) {
					rc = tau_str_append_cstr(out, "\n", err);
				}
				if (rc != TAU_OK) {
					break;
				}
				{
					if (!next_line(text, len, &scan_pos, &line, &line_len, &next_pos)) {
						break;
					}
					line_start = (size_t)(line - text);
					trim_range(line, line_len, &start, &trimmed_len);
					end = start + trimmed_len;
					if (trimmed_len == 0 ||
						(start < 4 && !(line_len > 0 && line[0] == '\t'))) {
						scan_pos = line_start;
						break;
					}
				}
			}
			pos = scan_pos;
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(out, "</code></pre>\n", err);
			}
			continue;
		}
		if (!paragraph_open) {
			rc = tau_str_append_cstr(out, "<p>", err);
			paragraph_open = true;
		} else {
			rc = tau_str_append_cstr(out, "\n", err);
		}
		if (rc == TAU_OK) {
			rc = append_inline_md(out, line + start, end - start, err);
		}
	}
	if (rc == TAU_OK && paragraph_open) {
		rc = tau_str_append_cstr(out, "</p>\n", err);
	}
	return rc;
}

static yyjson_doc *parse_json_doc(const char *json) {
	if (json == NULL || json[0] == '\0') {
		return NULL;
	}
	return yyjson_read(json, strlen(json), 0);
}

static const char *json_string(yyjson_val *object, const char *key) {
	yyjson_val *value = object != NULL ? yyjson_obj_get(object, key) : NULL;

	return value != NULL && yyjson_is_str(value) ? yyjson_get_str(value) : NULL;
}

static bool json_int(yyjson_val *object, const char *key, int *out) {
	yyjson_val *value = object != NULL ? yyjson_obj_get(object, key) : NULL;

	if (value == NULL || !yyjson_is_int(value)) {
		return false;
	}
	*out = (int)yyjson_get_sint(value);
	return true;
}

static int render_tool_call(tau_str *html, const tau_ai_content *content, tau_err *err) {
	const char *name = content->tool_name != NULL ? content->tool_name : "tool";
	yyjson_doc *doc = parse_json_doc(content->arguments_json);
	yyjson_val *root = doc != NULL ? yyjson_doc_get_root(doc) : NULL;
	int rc;

	rc = tau_str_append_cstr(html, "<div class=\"tool-call\">\n<div class=\"tool-head\">"
								   "<span class=\"tool-name\">Tool: ",
							  err);
	if (rc == TAU_OK) {
		rc = append_escaped_cstr(html, name, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</span>", err);
	}
	if (rc == TAU_OK && content->tool_call_id != NULL) {
		rc = tau_str_append_cstr(html, "<span class=\"tool-id\">", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, content->tool_call_id, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</span>", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</div>\n", err);
	}
	if (rc == TAU_OK && strcmp(name, "bash") == 0) {
		const char *command = json_string(root, "command");

		rc = tau_str_append_cstr(html, "<pre class=\"tool-command\">", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, command != NULL ? command : "", err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</pre>\n", err);
		}
	} else if (rc == TAU_OK && strcmp(name, "read") == 0) {
		const char *path = json_string(root, "path");
		int offset = 0;
		int limit = 0;

		rc = tau_str_append_cstr(html, "<div class=\"tool-summary\">path: ", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, path != NULL ? path : "(unknown)", err);
		}
		if (rc == TAU_OK && json_int(root, "offset", &offset)) {
			rc = tau_str_appendf(html, err, " &middot; offset: %d", offset);
		}
		if (rc == TAU_OK && json_int(root, "limit", &limit)) {
			rc = tau_str_appendf(html, err, " &middot; limit: %d", limit);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n", err);
		}
	} else if (rc == TAU_OK && strcmp(name, "write") == 0) {
		const char *path = json_string(root, "path");
		const char *body = json_string(root, "content");

		rc = tau_str_append_cstr(html, "<div class=\"tool-summary\">path: ", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, path != NULL ? path : "(unknown)", err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n<pre class=\"tool-content\">", err);
		}
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, body != NULL ? body : "", err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</pre>\n", err);
		}
	} else if (rc == TAU_OK && strcmp(name, "edit") == 0) {
		const char *path = json_string(root, "path");
		yyjson_val *edits = root != NULL ? yyjson_obj_get(root, "edits") : NULL;
		yyjson_arr_iter iter;
		yyjson_val *edit;

		rc = tau_str_append_cstr(html, "<div class=\"tool-summary\">path: ", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, path != NULL ? path : "(unknown)", err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n", err);
		}
		if (edits != NULL && yyjson_is_arr(edits)) {
			yyjson_arr_iter_init(edits, &iter);
			while (rc == TAU_OK && (edit = yyjson_arr_iter_next(&iter)) != NULL) {
				const char *old_text = json_string(edit, "oldText");
				const char *new_text = json_string(edit, "newText");

				rc = tau_str_append_cstr(html, "<div class=\"tool-summary\">- old</div>"
											   "<pre class=\"tool-content\">",
										  err);
				if (rc == TAU_OK) {
					rc = append_escaped_cstr(html, old_text != NULL ? old_text : "", err);
				}
				if (rc == TAU_OK) {
					rc = tau_str_append_cstr(html, "</pre><div class=\"tool-summary\">+ new</div>"
												   "<pre class=\"tool-content\">",
											  err);
				}
				if (rc == TAU_OK) {
					rc = append_escaped_cstr(html, new_text != NULL ? new_text : "", err);
				}
				if (rc == TAU_OK) {
					rc = tau_str_append_cstr(html, "</pre>\n", err);
				}
			}
		}
	} else if (rc == TAU_OK && strcmp(name, "ls") == 0) {
		const char *path = json_string(root, "path");
		int limit = 0;

		rc = tau_str_append_cstr(html, "<div class=\"tool-summary\">path: ", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, path != NULL ? path : ".", err);
		}
		if (rc == TAU_OK && json_int(root, "limit", &limit)) {
			rc = tau_str_appendf(html, err, " &middot; limit: %d", limit);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n", err);
		}
	} else if (rc == TAU_OK && strcmp(name, "find") == 0) {
		const char *pattern = json_string(root, "pattern");
		const char *path = json_string(root, "path");

		rc = tau_str_append_cstr(html, "<div class=\"tool-summary\">pattern: ", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, pattern != NULL ? pattern : "", err);
		}
		if (rc == TAU_OK && path != NULL) {
			rc = tau_str_append_cstr(html, " &middot; path: ", err);
			if (rc == TAU_OK) {
				rc = append_escaped_cstr(html, path, err);
			}
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n", err);
		}
	} else if (rc == TAU_OK && strcmp(name, "grep") == 0) {
		const char *pattern = json_string(root, "pattern");
		const char *path = json_string(root, "path");
		const char *glob = json_string(root, "glob");

		rc = tau_str_append_cstr(html, "<div class=\"tool-summary\">pattern: ", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, pattern != NULL ? pattern : "", err);
		}
		if (rc == TAU_OK && path != NULL) {
			rc = tau_str_append_cstr(html, " &middot; path: ", err);
			if (rc == TAU_OK) {
				rc = append_escaped_cstr(html, path, err);
			}
		}
		if (rc == TAU_OK && glob != NULL) {
			rc = tau_str_append_cstr(html, " &middot; glob: ", err);
			if (rc == TAU_OK) {
				rc = append_escaped_cstr(html, glob, err);
			}
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n", err);
		}
	} else if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "<pre class=\"tool-args\">", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, content->arguments_json != NULL
												 ? content->arguments_json
												 : "{}",
									 err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</pre>\n", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</div>\n", err);
	}
	if (doc != NULL) {
		yyjson_doc_free(doc);
	}
	return rc;
}

static int render_tool_result_part(tau_str *html, const tau_ai_content *part, tau_err *err) {
	int rc = TAU_OK;

	switch (part->type) {
	case TAU_AI_CONTENT_TEXT:
		rc = tau_str_append_cstr(html, "<pre class=\"tool-output\">", err);
		if (rc == TAU_OK) {
			rc = append_escaped(html, part->text, part->text_len, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</pre>\n", err);
		}
		break;
	case TAU_AI_CONTENT_IMAGE:
		rc = tau_str_append_cstr(html, "<div class=\"image\">[image", err);
		if (rc == TAU_OK && part->mime_type != NULL) {
			rc = tau_str_append_cstr(html, ": ", err);
		}
		if (rc == TAU_OK && part->mime_type != NULL) {
			rc = append_escaped_cstr(html, part->mime_type, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "]</div>\n", err);
		}
		break;
	default:
		break;
	}
	return rc;
}

static int render_tool_result(tau_str *html, const tau_ai_content *content, tau_err *err) {
	size_t i;
	int rc;

	rc = tau_str_append_cstr(html, content->is_error ? "<div class=\"tool-result error\">"
													 : "<div class=\"tool-result\">",
							 err);
	if (rc == TAU_OK && content->tool_name != NULL) {
		rc = tau_str_append_cstr(html, "<div class=\"tool-head\"><span class=\"tool-name\">Tool: ",
								 err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, content->tool_name, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</span>", err);
		}
		if (rc == TAU_OK && content->is_error) {
			rc = tau_str_append_cstr(html, "<span class=\"badge\">error</span>", err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n", err);
		}
	}
	for (i = 0; rc == TAU_OK && i < content->part_len; i++) {
		rc = render_tool_result_part(html, &content->parts[i], err);
	}
	if (rc == TAU_OK && content->part_len == 0 && content->text != NULL) {
		rc = tau_str_append_cstr(html, "<pre class=\"tool-output\">", err);
		if (rc == TAU_OK) {
			rc = append_escaped(html, content->text, content->text_len, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</pre>\n", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</div>\n", err);
	}
	return rc;
}

static int render_content(tau_str *html, const tau_ai_content *content, tau_err *err) {
	int rc = TAU_OK;

	if (content == NULL) {
		return TAU_OK;
	}
	switch (content->type) {
	case TAU_AI_CONTENT_TEXT:
		rc = tau_str_append_cstr(html, "<div class=\"text markdown\">", err);
		if (rc == TAU_OK) {
			rc = markdown_to_html(html, content->text, content->text_len, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n", err);
		}
		break;
	case TAU_AI_CONTENT_THINKING:
		rc = tau_str_append_cstr(html, "<details class=\"thinking\"><summary>Thinking</summary>"
									   "<div class=\"markdown\">",
								  err);
		if (rc == TAU_OK) {
			rc = markdown_to_html(html, content->text, content->text_len, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div></details>\n", err);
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
		rc = render_tool_call(html, content, err);
		break;
	case TAU_AI_CONTENT_TOOL_RESULT:
		rc = render_tool_result(html, content, err);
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
	if (rc == TAU_OK && message->error_message != NULL) {
		rc = tau_str_append_cstr(html, "<div class=\"message-error\">", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, message->error_message, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n", err);
		}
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
								   "<header><span class=\"role\">Compaction</span></header>\n"
								   "<div class=\"markdown\">",
							 err);
	if (rc == TAU_OK) {
		rc = markdown_to_html(html, view->summary, view->summary != NULL ? strlen(view->summary) : 0,
							  err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</div>\n</article>\n", err);
	}
	return rc;
}

static int render_custom_content_value(tau_str *html, yyjson_val *value, tau_err *err) {
	int rc = TAU_OK;

	if (value == NULL) {
		return TAU_OK;
	}
	if (yyjson_is_str(value)) {
		return markdown_to_html(html, yyjson_get_str(value), yyjson_get_len(value), err);
	}
	if (yyjson_is_arr(value)) {
		size_t i;
		size_t len = yyjson_arr_size(value);

		for (i = 0; rc == TAU_OK && i < len; i++) {
			yyjson_val *item = yyjson_arr_get(value, i);
			const char *type = item != NULL && yyjson_is_obj(item)
								   ? json_string(item, "type")
								   : NULL;

			if (yyjson_is_str(item)) {
				rc = markdown_to_html(html, yyjson_get_str(item), yyjson_get_len(item), err);
			} else if (type != NULL && strcmp(type, "text") == 0) {
				const char *text = json_string(item, "text");

				rc = markdown_to_html(html, text != NULL ? text : "",
									  text != NULL ? strlen(text) : 0, err);
			} else if (type != NULL && strcmp(type, "image") == 0) {
				const char *data = json_string(item, "data");
				const char *mime = json_string(item, "mimeType");

				if (data != NULL) {
					rc = tau_str_append_cstr(html, "<div class=\"custom-image\"><img alt=\"custom "
												   "image\" src=\"data:",
											  err);
					if (rc == TAU_OK) {
						rc = append_escaped_cstr(html, mime != NULL ? mime : "image/png", err);
					}
					if (rc == TAU_OK) {
						rc = tau_str_append_cstr(html, ";base64,", err);
					}
					if (rc == TAU_OK) {
						rc = append_escaped_cstr(html, data, err);
					}
					if (rc == TAU_OK) {
						rc = tau_str_append_cstr(html, "\"></div>\n", err);
					}
				}
			}
		}
	}
	return rc;
}

static int render_custom_message(tau_str *html, const tau_session_entry_view *view,
								 tau_err *err) {
	char time_buffer[64];
	yyjson_doc *doc = NULL;
	yyjson_val *content = NULL;
	int rc;

	format_time_ms(view->timestamp_ms, time_buffer, sizeof(time_buffer));
	rc = tau_str_append_cstr(html, "<article class=\"message custom\">\n"
								   "<header><span class=\"role\">Custom</span>",
							 err);
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "<span class=\"badge\">", err);
	}
	if (rc == TAU_OK) {
		rc = append_escaped_cstr(html, view->custom_type != NULL ? view->custom_type : "custom",
								 err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</span>", err);
	}
	if (rc == TAU_OK && !view->custom_display) {
		rc = tau_str_append_cstr(html, "<span class=\"badge excluded\">hidden</span>", err);
	}
	if (rc == TAU_OK && view->timestamp_ms > 0) {
		rc = tau_str_append_cstr(html, "<time>", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, time_buffer, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</time>", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</header>\n<div class=\"markdown\">", err);
	}
	if (rc == TAU_OK && view->custom_content_json != NULL) {
		doc = yyjson_read(view->custom_content_json, strlen(view->custom_content_json), 0);
		if (doc == NULL) {
			tau_err_set(err, TAU_ERR_PARSE, "export", "invalid custom message content");
			rc = TAU_ERR_PARSE;
		} else {
			content = yyjson_doc_get_root(doc);
		}
	}
	if (rc == TAU_OK) {
		rc = render_custom_content_value(html, content, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</div>\n</article>\n", err);
	}
	if (doc != NULL) {
		yyjson_doc_free(doc);
	}
	return rc;
}

static int render_bash_execution(tau_str *html, const tau_session_entry_view *view,
								 tau_err *err) {
	char time_buffer[64];
	int rc;

	format_time_ms(view->bash_timestamp_ms, time_buffer, sizeof(time_buffer));
	rc = tau_str_append_cstr(html, "<article class=\"message bash-execution\">\n"
								   "<header><span class=\"role\">Bash</span>",
							 err);
	if (rc == TAU_OK && view->bash_exclude_from_context) {
		rc = tau_str_append_cstr(html, "<span class=\"badge excluded\">excluded from context</span>",
								 err);
	}
	if (rc == TAU_OK && view->bash_timestamp_ms > 0) {
		rc = tau_str_append_cstr(html, "<time>", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, time_buffer, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</time>", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</header>\n<div class=\"bash-command\">"
									   "<span class=\"bash-prompt\">$</span><code>",
								  err);
	}
	if (rc == TAU_OK) {
		rc = append_escaped_cstr(html, view->bash_command != NULL ? view->bash_command : "", err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</code></div>\n<pre class=\"bash-output\">", err);
	}
	if (rc == TAU_OK) {
		rc = append_escaped_cstr(html, view->bash_output != NULL ? view->bash_output : "", err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</pre>\n<div class=\"bash-status\">", err);
	}
	if (rc == TAU_OK) {
		if (view->bash_cancelled) {
			rc = tau_str_append_cstr(html, "cancelled", err);
		} else if (view->bash_has_exit_code) {
			rc = tau_str_appendf(html, err, "exit %d", view->bash_exit_code);
		} else {
			rc = tau_str_append_cstr(html, "finished", err);
		}
	}
	if (rc == TAU_OK && view->bash_truncated) {
		rc = tau_str_append_cstr(html, " &middot; truncated", err);
	}
	if (rc == TAU_OK && view->bash_full_output_path != NULL) {
		rc = tau_str_append_cstr(html, " &middot; full output: <code>", err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, view->bash_full_output_path, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</code>", err);
		}
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</div>\n</article>\n", err);
	}
	return rc;
}

static int render_event(tau_str *html, const tau_session *session, size_t index,
						const tau_session_entry_view *view, tau_err *err) {
	tau_str json;
	yyjson_doc *doc = NULL;
	yyjson_val *root;
	const char *type = view->type;
	int rc;

	tau_str_init(&json);
	if (type == NULL) {
		return TAU_OK;
	}
	if (strcmp(type, "model_change") != 0 && strcmp(type, "thinking_level_change") != 0 &&
		strcmp(type, "branch_summary") != 0) {
		return TAU_OK;
	}
	rc = tau_session_entry_json(session, index, &json, err);
	if (rc == TAU_OK) {
		doc = yyjson_read(json.data, json.len, 0);
	}
	root = doc != NULL ? yyjson_doc_get_root(doc) : NULL;
	if (rc == TAU_OK && strcmp(type, "model_change") == 0) {
		const char *provider = json_string(root, "provider");
		const char *model = json_string(root, "modelId");

		rc = tau_str_append_cstr(html, "<div class=\"event\"><span class=\"event-kind\">Model</span>",
								 err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, provider != NULL ? provider : "unknown", err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "/", err);
		}
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, model != NULL ? model : "unknown", err);
		}
		if (rc == TAU_OK && view->timestamp != NULL) {
			rc = tau_str_append_cstr(html, " <time>", err);
			if (rc == TAU_OK) {
				rc = append_escaped_cstr(html, view->timestamp, err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(html, "</time>", err);
			}
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n", err);
		}
	} else if (rc == TAU_OK && strcmp(type, "thinking_level_change") == 0) {
		const char *level = json_string(root, "thinkingLevel");

		rc = tau_str_append_cstr(html, "<div class=\"event\"><span class=\"event-kind\">"
									   "Thinking</span><code>",
								  err);
		if (rc == TAU_OK) {
			rc = append_escaped_cstr(html, level != NULL ? level : "unknown", err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</code>", err);
		}
		if (rc == TAU_OK && view->timestamp != NULL) {
			rc = tau_str_append_cstr(html, " <time>", err);
			if (rc == TAU_OK) {
				rc = append_escaped_cstr(html, view->timestamp, err);
			}
			if (rc == TAU_OK) {
				rc = tau_str_append_cstr(html, "</time>", err);
			}
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n", err);
		}
	} else if (rc == TAU_OK && strcmp(type, "branch_summary") == 0) {
		const char *summary = json_string(root, "summary");

		rc = tau_str_append_cstr(html, "<article class=\"message branch-summary\">\n"
									   "<header><span class=\"role\">Branch summary</span></header>\n"
									   "<div class=\"markdown\">",
								  err);
		if (rc == TAU_OK) {
			rc = markdown_to_html(html, summary, summary != NULL ? strlen(summary) : 0, err);
		}
		if (rc == TAU_OK) {
			rc = tau_str_append_cstr(html, "</div>\n</article>\n", err);
		}
	}
	if (doc != NULL) {
		yyjson_doc_free(doc);
	}
	tau_str_free(&json);
	return rc;
}

static int scan_message_meta(export_meta *meta, const tau_ai_message *message, tau_err *err) {
	size_t i;
	int rc = TAU_OK;

	meta->message_count++;
	if (message->provider != NULL && message->model != NULL) {
		tau_str full;

		tau_str_init(&full);
		rc = tau_str_appendf(&full, err, "%s/%s", message->provider, message->model);
		if (rc == TAU_OK) {
			rc = meta_add_unique(&meta->models, full.data, err);
		}
		tau_str_free(&full);
	}
	for (i = 0; rc == TAU_OK && i < message->content_len; i++) {
		const tau_ai_content *content = &message->content[i];

		if (content->type == TAU_AI_CONTENT_TOOL_CALL) {
			meta->tool_call_count++;
			if (content->tool_name != NULL) {
				rc = meta_add_unique(&meta->tools, content->tool_name, err);
			}
		} else if (content->type == TAU_AI_CONTENT_TOOL_RESULT && content->tool_name != NULL) {
			rc = meta_add_unique(&meta->tools, content->tool_name, err);
		}
	}
	return rc;
}

static int scan_branch_meta(const tau_session *session, export_meta *meta, tau_err *err) {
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
		meta->event_count++;
		if (view.has_bash_execution) {
			meta->message_count++;
			meta->bash_count++;
			rc = meta_add_unique(&meta->tools, "bash", err);
		} else if (view.message != NULL) {
			rc = scan_message_meta(meta, view.message, err);
		} else if (view.type != NULL && strcmp(view.type, "compaction") == 0) {
			meta->compaction_count++;
		} else if (view.type != NULL && strcmp(view.type, "custom_message") == 0) {
			meta->message_count++;
		} else if (view.type != NULL && strcmp(view.type, "branch_summary") == 0 &&
				   view.summary != NULL && view.summary[0] != '\0') {
			meta->message_count++;
		}
	}
	free(indices);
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
		if (view.has_bash_execution) {
			rc = render_bash_execution(html, &view, err);
		} else if (view.type == NULL) {
			continue;
		} else if (strcmp(view.type, "message") == 0 && view.message != NULL) {
			rc = render_message(html, view.message, view.timestamp, err);
		} else if (strcmp(view.type, "compaction") == 0 && view.summary != NULL) {
			rc = render_compaction(html, &view, err);
		} else if (strcmp(view.type, "custom_message") == 0) {
			rc = render_custom_message(html, &view, err);
		} else {
			rc = render_event(html, session, indices[i], &view, err);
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

static int append_html_header(tau_str *html, const tau_session *session,
							  const export_meta *meta, tau_err *err) {
	const char *name = tau_session_name(session);
	char exported[64];
	int rc;

	format_time_ms((int64_t)tau_wall_ms(), exported, sizeof(exported));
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
		rc = tau_str_append_cstr(html, "</title>\n<style>\n", err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, EXPORT_CSS_A, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, EXPORT_CSS_B, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "\nhtml[data-theme=\"dark\"]{", err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, EXPORT_DARK_VARS, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "}\n@media (prefers-color-scheme:dark){"
									   "html:not([data-theme]){",
								  err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, EXPORT_DARK_VARS, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "}}\n</style>\n</head>\n<body>\n"
									   "<button id=\"theme-toggle\" type=\"button\">Dark</button>\n"
									   "<div class=\"layout\">\n<aside class=\"sidebar\">\n"
									   "<div class=\"brand\"><span class=\"brand-mark\">tau</span>"
									   " session</div>\n",
								  err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "<div class=\"sidebar-section\">"
									   "<div class=\"sidebar-title\">Overview</div>\n",
								  err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_appendf(html, err,
							 "<div class=\"stat\"><span>messages</span><strong>%zu</strong></div>\n"
							 "<div class=\"stat\"><span>tool calls</span><strong>%zu</strong></div>\n"
							 "<div class=\"stat\"><span>bash executions</span><strong>%zu</strong></div>\n"
							 "<div class=\"stat\"><span>compactions</span><strong>%zu</strong></div>\n"
							 "<div class=\"stat\"><span>entries</span><strong>%zu</strong></div>\n"
							 "</div>\n",
							 meta->message_count, meta->tool_call_count, meta->bash_count,
							 meta->compaction_count, meta->event_count);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "<div class=\"sidebar-section\">"
									   "<div class=\"sidebar-title\">Models</div>"
									   "<div class=\"chips\">",
								  err);
	}
	if (rc == TAU_OK) {
		rc = append_chips(html, &meta->models, "none", err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</div></div>\n<div class=\"sidebar-section\">"
									   "<div class=\"sidebar-title\">Tools used</div>"
									   "<div class=\"chips\">",
								  err);
	}
	if (rc == TAU_OK) {
		rc = append_chips(html, &meta->tools, "none", err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</div></div>\n</aside>\n"
									   "<main class=\"content\" id=\"top\">\n"
									   "<header class=\"top\">\n<h1>Session transcript</h1>\n",
								  err);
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
		rc = tau_str_append_cstr(html, "<div class=\"meta\">id: ", err);
	}
	if (rc == TAU_OK) {
		rc = append_escaped_cstr(html, tau_session_id(session), err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</div>\n<div class=\"meta\">cwd: ", err);
	}
	if (rc == TAU_OK) {
		rc = append_escaped_cstr(html, tau_session_cwd(session), err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</div>\n<div class=\"meta\">Exported: ", err);
	}
	if (rc == TAU_OK) {
		rc = append_escaped_cstr(html, exported, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(html, "</div>\n</header>\n<div class=\"messages\">\n", err);
	}
	return rc;
}

int tau_export_html(const tau_session *session, const char *output_path, const char *cwd,
					char **out_path, tau_err *err) {
	const char *session_path;
	tau_str path;
	tau_str body;
	tau_str html;
	export_meta meta;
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
	tau_str_init(&body);
	tau_str_init(&html);
	meta_init(&meta);
	rc = resolve_output_path(session, output_path, cwd, &path, err);
	if (rc == TAU_OK) {
		rc = scan_branch_meta(session, &meta, err);
	}
	if (rc == TAU_OK) {
		rc = render_branch(&body, session, err);
	}
	if (rc == TAU_OK) {
		rc = append_html_header(&html, session, &meta, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append(&html, body.data, body.len, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&html, "</div>\n</main>\n</div>\n<script>\n", err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&html, EXPORT_JS, err);
	}
	if (rc == TAU_OK) {
		rc = tau_str_append_cstr(&html, "\n</script>\n</body>\n</html>\n", err);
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
	tau_str_free(&body);
	tau_str_free(&html);
	meta_free(&meta);
	return rc;
}
