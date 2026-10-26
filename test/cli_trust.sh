#!/bin/sh
set -eu

tau=${1:?usage: cli_trust.sh /path/to/tau}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

agent=$tmp/agent
project=$tmp/project
mkdir -p "$agent" "$project/.pi"

cat >"$agent/settings.json" <<'JSON'
{"defaultProvider":"faux","defaultModel":"faux","compaction":{"enabled":false}}
JSON

cat >"$project/.pi/settings.json" <<'JSON'
{"defaultThinkingLevel":"nope"}
JSON

run() {
	(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --print \
		--faux-text ok "$@")
}

# No trust decision: project settings are ignored.
out=$(run hello)
printf '%s\n' "$out" | grep -q '^ok$'

# --approve trusts project resources for this run.
if run --approve hello >/dev/null 2>&1; then
	echo "--approve did not load project settings" >&2
	exit 1
fi

# The last trust override wins.
out=$(run --approve --no-approve hello)
printf '%s\n' "$out" | grep -q '^ok$'
if run --no-approve --approve hello >/dev/null 2>&1; then
	echo "last --approve override did not win" >&2
	exit 1
fi

# --no-approve ignores them even when a trust store entry says otherwise.
project_real=$(cd "$project" && pwd -P)
cat >"$agent/trust.json" <<JSON
{"$project_real": true}
JSON
if run hello >/dev/null 2>&1; then
	echo "trust store true was ignored" >&2
	exit 1
fi
out=$(run --no-approve hello)
printf '%s\n' "$out" | grep -q '^ok$'

# A false store entry keeps the project untrusted.
cat >"$agent/trust.json" <<JSON
{"$project_real": false}
JSON
out=$(run hello)
printf '%s\n' "$out" | grep -q '^ok$'

# -a overrides a false store entry.
if run -a hello >/dev/null 2>&1; then
	echo "-a did not override the trust store" >&2
	exit 1
fi

# defaultProjectTrust applies when there is no saved decision.
rm -f "$agent/trust.json"
cat >"$agent/settings.json" <<'JSON'
{"defaultProvider":"faux","defaultModel":"faux","compaction":{"enabled":false},
 "defaultProjectTrust":"always"}
JSON
if run hello >/dev/null 2>&1; then
	echo "defaultProjectTrust=always was ignored" >&2
	exit 1
fi
out=$(run -na hello)
printf '%s\n' "$out" | grep -q '^ok$'

cat >"$agent/settings.json" <<'JSON'
{"defaultProvider":"faux","defaultModel":"faux","compaction":{"enabled":false},
 "defaultProjectTrust":"never"}
JSON
out=$(run hello)
printf '%s\n' "$out" | grep -q '^ok$'

# An invalid trust store is a configuration error.
printf '%s\n' '{' >"$agent/trust.json"
if run hello >/dev/null 2>&1; then
	echo "invalid trust store was ignored" >&2
	exit 1
fi
