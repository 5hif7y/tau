#!/bin/sh
set -eu

tau=${1:?usage: cli_skills.sh /path/to/tau}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

agent=$tmp/agent
project=$tmp/project
mkdir -p "$agent/skills/review" "$agent/skills/secret" \
	"$project/.pi/skills/deploy" "$tmp/extra/pack"

cat >"$agent/settings.json" <<'JSON'
{"defaultProvider":"faux","defaultModel":"faux","compaction":{"enabled":false},
 "defaultProjectTrust":"always"}
JSON

cat >"$agent/skills/review/SKILL.md" <<'SKILL'
---
name: review
description: Review skill
---
Review body
SKILL

cat >"$agent/skills/secret/SKILL.md" <<'SKILL'
---
name: secret
description: Secret skill
disable-model-invocation: true
---
Secret body
SKILL

cat >"$project/.pi/skills/deploy/SKILL.md" <<'SKILL'
---
name: deploy
description: Deploy skill
---
Deploy body
SKILL

cat >"$tmp/custom.md" <<'SKILL'
---
name: custom
description: Custom skill
---
Custom body
SKILL

cat >"$tmp/extra/pack/SKILL.md" <<'SKILL'
---
name: pack
description: Pack skill
---
Pack body
SKILL

run_session() {
	session=$1
	shift
	(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --print \
		--session "$session" --faux-text ok "$@")
}

run_session "$tmp/review.jsonl" '/skill:review' >/dev/null
grep -q 'Review body' "$tmp/review.jsonl"
grep -q 'References are relative to ' "$tmp/review.jsonl"

run_session "$tmp/deploy.jsonl" '/skill:deploy  one two  ' >/dev/null
grep -q 'Deploy body' "$tmp/deploy.jsonl"
grep -q 'one two' "$tmp/deploy.jsonl"

run_session "$tmp/secret.jsonl" '/skill:secret' >/dev/null
grep -q 'Secret body' "$tmp/secret.jsonl"

run_session "$tmp/disabled.jsonl" -ns '/skill:review' >/dev/null
grep -q '"text":"/skill:review"' "$tmp/disabled.jsonl"

run_session "$tmp/disabled-long.jsonl" --no-skills '/skill:review' >/dev/null
grep -q '"text":"/skill:review"' "$tmp/disabled-long.jsonl"

run_session "$tmp/custom.jsonl" -ns --skill "$tmp/custom.md" '/skill:custom' >/dev/null
grep -q 'Custom body' "$tmp/custom.jsonl"

run_session "$tmp/extra.jsonl" -ns --skill "$tmp/extra" '/skill:pack' >/dev/null
grep -q 'Pack body' "$tmp/extra.jsonl"

run_session "$tmp/multiple.jsonl" -ns --skill "$tmp/custom.md" --skill "$tmp/extra" \
	'/skill:pack' >/dev/null
grep -q 'Pack body' "$tmp/multiple.jsonl"

run_session "$tmp/unknown.jsonl" '/skill:missing value' >/dev/null
grep -q '"text":"/skill:missing value"' "$tmp/unknown.jsonl"

(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --mode json \
	--session "$tmp/json.jsonl" --faux-text ok '/skill:review' >/dev/null)
grep -q 'Review body' "$tmp/json.jsonl"
grep -q '"type":"session"' "$tmp/json.jsonl"
