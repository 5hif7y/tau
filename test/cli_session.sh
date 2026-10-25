#!/bin/sh
set -eu

tau=$1
tmp=$(mktemp -d "${TMPDIR:-/tmp}/tau-cli-session.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
sessions=$tmp/sessions

out=$("$tau" --mode json --session-dir "$sessions" --session-id alpha \
	--model faux/faux --faux-text one hi)
printf '%s\n' "$out" | grep -q '"id":"alpha"'
[ "$(find "$sessions" -type f -name '*.jsonl' | wc -l | tr -d ' ')" -eq 1 ]

out=$("$tau" --mode json --session-dir "$sessions" --continue \
	--model faux/faux --faux-text two again)
printf '%s\n' "$out" | grep -q '"id":"alpha"'
[ "$(find "$sessions" -type f -name '*.jsonl' | wc -l | tr -d ' ')" -eq 1 ]

out=$("$tau" --mode json --session-dir "$sessions" --fork alpha \
	--model faux/faux --faux-text three forked)
printf '%s\n' "$out" | grep -q '"parentSession"'
[ "$(find "$sessions" -type f -name '*.jsonl' | wc -l | tr -d ' ')" -eq 2 ]

alpha_path=$(find "$sessions" -type f -name '*_alpha.jsonl')
out=$("$tau" --mode json --session-dir "$sessions" --fork "$alpha_path" \
	--model faux/faux --faux-text four forked-again)
printf '%s\n' "$out" | grep -q '"parentSession"'
[ "$(find "$sessions" -type f -name '*.jsonl' | wc -l | tr -d ' ')" -eq 3 ]

out=$("$tau" --mode json --session-dir "$sessions" \
	--model faux/faux --faux-text five new)
printf '%s\n' "$out" | grep -q '"type":"session"'
[ "$(find "$sessions" -type f -name '*.jsonl' | wc -l | tr -d ' ')" -eq 4 ]

empty=$tmp/empty
out=$("$tau" --mode json --session-dir "$empty" --continue \
	--model faux/faux --faux-text six fresh)
printf '%s\n' "$out" | grep -q '"type":"session"'
[ "$(find "$empty" -type f -name '*.jsonl' | wc -l | tr -d ' ')" -eq 1 ]

home=$tmp/agent
TAU_CODING_AGENT_DIR="$home" "$tau" --mode json --model faux/faux \
	--faux-text seven default >/dev/null
[ ! -e "$home/sessions" ]

if "$tau" --mode json --no-session --session-id beta \
	--model faux/faux hi >/dev/null 2>&1; then
	echo "expected --no-session conflict" >&2
	exit 1
fi

if "$tau" --mode json --session-dir "$sessions" --session-id bad/id \
	--model faux/faux hi >/dev/null 2>&1; then
	echo "expected invalid session id" >&2
	exit 1
fi
