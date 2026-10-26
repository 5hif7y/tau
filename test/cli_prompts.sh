#!/bin/sh
set -eu

tau=${1:?usage: cli_prompts.sh /path/to/tau}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

agent=$tmp/agent
project=$tmp/project
mkdir -p "$agent/prompts" "$project/.pi/prompts" "$tmp/extra"

cat >"$agent/settings.json" <<'EOF'
{"defaultProvider":"faux","defaultModel":"faux","compaction":{"enabled":false},
 "defaultProjectTrust":"always"}
EOF

cat >"$agent/prompts/global.md" <<'EOF'
---
description: Global template
argument-hint: <name>
---
Global $1
EOF

cat >"$project/.pi/prompts/project.md" <<'EOF'
Project $@
EOF

cat >"$tmp/custom.md" <<'EOF'
Custom $1
EOF

cat >"$tmp/extra/dir.md" <<'EOF'
Dir $1
EOF

run_session() {
	session=$1
	shift
	(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --print \
		--session "$session" --faux-text ok "$@")
}

run_session "$tmp/default.jsonl" '/global hi' >/dev/null
grep -q '"text":"Global hi"' "$tmp/default.jsonl"

run_session "$tmp/quoted.jsonl" '/project one "two three"' >/dev/null
grep -q '"text":"Project one two three"' "$tmp/quoted.jsonl"

run_session "$tmp/disabled.jsonl" -np '/global hi' >/dev/null
grep -q '"text":"/global hi"' "$tmp/disabled.jsonl"

run_session "$tmp/disabled-long.jsonl" --no-prompt-templates '/global hi' >/dev/null
grep -q '"text":"/global hi"' "$tmp/disabled-long.jsonl"

run_session "$tmp/custom.jsonl" -np --prompt-template "$tmp/custom.md" '/custom yes' >/dev/null
grep -q '"text":"Custom yes"' "$tmp/custom.jsonl"

run_session "$tmp/extra.jsonl" -np --prompt-template "$tmp/extra" '/dir yes' >/dev/null
grep -q '"text":"Dir yes"' "$tmp/extra.jsonl"

run_session "$tmp/multiple.jsonl" -np --prompt-template "$tmp/custom.md" \
	--prompt-template "$tmp/extra" '/dir yes' >/dev/null
grep -q '"text":"Dir yes"' "$tmp/multiple.jsonl"

run_session "$tmp/unknown.jsonl" '/missing value' >/dev/null
grep -q '"text":"/missing value"' "$tmp/unknown.jsonl"

(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --mode json \
	--session "$tmp/json.jsonl" --faux-text ok '/global json' >/dev/null)
grep -q '"text":"Global json"' "$tmp/json.jsonl"
grep -q '"type":"session"' "$tmp/json.jsonl"
