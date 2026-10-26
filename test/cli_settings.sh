#!/bin/sh
set -eu

tau=${1:?usage: cli_settings.sh /path/to/tau}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

agent=$tmp/agent
project=$tmp/project
mkdir -p "$agent" "$project/.pi"

cat >"$agent/settings.json" <<'EOF'
{"defaultProvider":"faux","defaultModel":"faux","defaultThinkingLevel":"low",
 "defaultTools":["read","bash"],"compaction":{"enabled":false,"reserveTokens":100},
 "defaultProjectTrust":"always"}
EOF
printf '%s\n' 'Project rules.' >"$project/AGENTS.md"
printf '%s\n' 'Project system.' >"$project/.pi/SYSTEM.md"
printf '%s\n' 'Project append.' >"$project/.pi/APPEND_SYSTEM.md"

out=$(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --print \
	--faux-text "settings ok" hello)
printf '%s\n' "$out" | grep -q 'settings ok'

out=$(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --print \
	--no-context-files --append-system-prompt extra --faux-text "extra ok" hello)
printf '%s\n' "$out" | grep -q 'extra ok'

out=$(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --print \
	--system-prompt "custom" --faux-text "custom ok" hello)
printf '%s\n' "$out" | grep -q 'custom ok'

cat >"$project/.pi/settings.json" <<'EOF'
{"defaultThinkingLevel":"nope"}
EOF
if (cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --print \
	--faux-text "should fail" hello >/dev/null 2>&1); then
	echo "invalid settings unexpectedly succeeded" >&2
	exit 1
fi
