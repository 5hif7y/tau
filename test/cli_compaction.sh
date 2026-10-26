#!/bin/sh
set -eu

tau=${1:?usage: cli_compaction.sh /path/to/tau}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

agent=$tmp/agent
project=$tmp/project
session=$tmp/session.jsonl
disabled_session=$tmp/disabled.jsonl
mkdir -p "$agent" "$project"

cat >"$agent/settings.json" <<'EOF'
{"defaultProvider":"faux","defaultModel":"faux",
 "compaction":{"enabled":true,"reserveTokens":200000,"keepRecentTokens":1}}
EOF

run_session() {
	(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --print \
		--session "$1" --faux-text ok "$2")
}

run_session "$session" first >/dev/null
run_session "$session" second >/dev/null
run_session "$session" third >/dev/null

grep -q '"type":"compaction"' "$session"
grep -q '"summary":"Compaction summary."' "$session"
grep -q '"firstKeptEntryId"' "$session"

run_session "$session" fourth | grep -q '^ok$'

cat >"$agent/settings.json" <<'EOF'
{"defaultProvider":"faux","defaultModel":"faux",
 "compaction":{"enabled":false,"reserveTokens":200000,"keepRecentTokens":1}}
EOF

run_session "$disabled_session" first >/dev/null
run_session "$disabled_session" second >/dev/null
run_session "$disabled_session" third >/dev/null
if grep -q '"type":"compaction"' "$disabled_session"; then
	echo "compaction ran while disabled" >&2
	exit 1
fi

manual_session=$tmp/manual.jsonl
manual_custom=$tmp/manual-custom.jsonl
manual_json=$tmp/manual-json.jsonl
small_session=$tmp/small.jsonl

run_session "$manual_session" first >/dev/null
run_session "$manual_session" second >/dev/null
if grep -q '"type":"compaction"' "$manual_session"; then
	echo "automatic compaction ran while disabled" >&2
	exit 1
fi
(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --compact \
	--session "$manual_session") | grep -q '^Compaction summary\.$'
grep -q '"type":"compaction"' "$manual_session"
grep -q '"summary":"Compaction summary."' "$manual_session"
grep -q '"firstKeptEntryId"' "$manual_session"
if (cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --compact \
	--session "$manual_session") >/dev/null 2>&1; then
	echo "second manual compaction succeeded" >&2
	exit 1
fi

run_session "$manual_custom" first >/dev/null
run_session "$manual_custom" second >/dev/null
(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --compact \
	--session "$manual_custom" "focus on tests") | grep -q '^Compaction summary\.$'

run_session "$manual_json" first >/dev/null
run_session "$manual_json" second >/dev/null
json_out=$(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --mode json \
	--compact --session "$manual_json")
printf '%s\n' "$json_out" | grep -q '"type":"compaction_start"'
printf '%s\n' "$json_out" | grep -q '"type":"compaction_end"'
printf '%s\n' "$json_out" | grep -q '"summary":"Compaction summary."'
printf '%s\n' "$json_out" | grep -q '"firstKeptEntryId"'

cat >"$agent/settings.json" <<'SETTINGS'
{"defaultProvider":"faux","defaultModel":"faux",
 "compaction":{"enabled":false,"reserveTokens":200000,"keepRecentTokens":20000}}
SETTINGS

run_session "$small_session" first >/dev/null
if (cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --compact \
	--session "$small_session") >/dev/null 2>&1; then
	echo "manual compaction succeeded on a too-small session" >&2
	exit 1
fi
