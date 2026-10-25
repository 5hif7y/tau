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
