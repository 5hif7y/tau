#!/bin/sh
set -eu

tau=${1:?usage: cli_rpc.sh /path/to/tau}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

agent=$tmp/agent
project=$tmp/project
home=$tmp/home
mkdir -p "$agent" "$project" "$home"
HOME=$home
export HOME
unset ANTHROPIC_API_KEY OPENAI_API_KEY OPENROUTER_API_KEY GOOGLE_API_KEY
unset GROQ_API_KEY MISTRAL_API_KEY DEEPSEEK_API_KEY XAI_API_KEY

write_settings() {
	enabled=$1
	cat >"$agent/settings.json" <<EOF
{"defaultProvider":"faux","defaultModel":"faux",
 "compaction":{"enabled":$enabled,"reserveTokens":200000,"keepRecentTokens":1}}
EOF
}

run_rpc() {
	(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --mode rpc "$@")
}

fail() {
	echo "cli_rpc: $*" >&2
	exit 1
}

expect() {
	printf '%s\n' "$out" | grep -Fq -- "$1" || fail "missing output: $1"
}

expect_not() {
	if printf '%s\n' "$out" | grep -Fq -- "$1"; then
		fail "unexpected output: $1"
	fi
}

write_settings false

basic_session=$tmp/basic.jsonl
if ! out=$(run_rpc --session "$basic_session" --faux-text "rpc response" <<'EOF'
{"id":"state","type":"get_state"}
{"id":"levels","type":"get_available_thinking_levels"}
{"id":"models","type":"get_available_models"}
{"id":"cycle","type":"cycle_model"}
{"id":"commands","type":"get_commands"}
{"id":"prompt","type":"prompt","message":"hello"}
{"id":"messages","type":"get_messages"}
{"id":"last","type":"get_last_assistant_text"}
{"id":"stats","type":"get_session_stats"}
{"id":"entries","type":"get_entries"}
{"id":"tree","type":"get_tree"}
{"id":"bad","type":"nope"}
not-json
{"id":"state2","type":"get_state"}
EOF
); then
	fail "basic RPC session failed"
fi

expect '"id":"state","type":"response","command":"get_state","success":true'
expect '"model":{"provider":"faux","id":"faux"'
expect '"command":"get_available_thinking_levels","success":true,"data":{"levels":["off"]}'
expect '"command":"get_available_models","success":true,"data":{"models":['
expect '"provider":"faux"'
expect_not '"provider":"anthropic"'
expect '"id":"cycle","type":"response","command":"cycle_model","success":true,"data":null'
expect '"command":"get_commands","success":true,"data":{"commands":[]}'
expect '"type":"agent_start"'
expect '"type":"agent_end"'
expect '"type":"agent_settled","aborted":false'
expect '"id":"prompt","type":"response","command":"prompt","success":true,"data":{"disposition":"started"}'
expect '"command":"get_messages","success":true,"data":{"messages":['
expect '"role":"user"'
expect '"role":"assistant"'
expect '"command":"get_last_assistant_text","success":true,"data":{"text":"rpc response"}'
expect '"command":"get_session_stats","success":true,"data":{'
expect '"userMessages":1'
expect '"assistantMessages":1'
expect '"totalMessages":2'
expect '"command":"get_entries","success":true,"data":{"entries":['
expect '"type":"message"'
expect '"leafId":"'
expect '"command":"get_tree","success":true,"data":{"tree":['
expect '"children":[]'
expect '"command":"nope","success":false,"error":"Unknown command: nope"'
expect '"command":"parse","success":false'
expect '"id":"state2","type":"response","command":"get_state","success":true'
expect '"messageCount":2'
grep -q '"type":"session"' "$basic_session"

# get_entries supports a since cursor.
first_id=$(sed -n '2s/.*"id":"\([^"]*\)".*/\1/p' "$basic_session")
if [ -z "$first_id" ]; then
	fail "could not find first session entry id"
fi
if ! out=$(printf '%s\n' "{\"id\":\"since\",\"type\":\"get_entries\",\"since\":\"$first_id\"}" |
	run_rpc --session "$basic_session"); then
	fail "get_entries since failed"
fi
expect '"id":"since","type":"response","command":"get_entries","success":true'

# Manual compaction, custom instructions, and the no-plan error.
manual_session=$tmp/manual.jsonl
if ! out=$(run_rpc --session "$manual_session" --faux-text ok <<'EOF'
{"id":"p1","type":"prompt","message":"first"}
{"id":"p2","type":"prompt","message":"second"}
{"id":"compact1","type":"compact","customInstructions":"focus on tests"}
{"id":"entries","type":"get_entries"}
{"id":"compact2","type":"compact"}
EOF
); then
	fail "manual compaction RPC session failed"
fi
expect '"type":"compaction_start","reason":"manual"'
expect '"type":"compaction_end","reason":"manual"'
expect '"summary":"Compaction summary."'
expect '"firstKeptEntryId"'
expect '"id":"compact1","type":"response","command":"compact","success":true'
expect '"id":"compact2","type":"response","command":"compact","success":false'
expect 'Nothing to compact'
expect '"type":"compaction"'

# Automatic compaction emits threshold events before the next prompt.
write_settings true
auto_session=$tmp/auto.jsonl
if ! out=$(run_rpc --session "$auto_session" --faux-text ok <<'EOF'
{"id":"p1","type":"prompt","message":"first"}
{"id":"p2","type":"prompt","message":"second"}
{"id":"p3","type":"prompt","message":"third"}
EOF
); then
	fail "automatic compaction RPC session failed"
fi
expect '"type":"compaction_start","reason":"threshold"'
expect '"type":"compaction_end","reason":"threshold"'
expect '"id":"p3","type":"response","command":"prompt","success":true'
write_settings false

# Thinking levels are persisted and cycling uses the catalog order.
thinking_session=$tmp/thinking.jsonl
if ! out=$(run_rpc --session "$thinking_session" --model anthropic/claude-sonnet-4-5 \
	--api-key dummy <<'EOF'
{"id":"levels","type":"get_available_thinking_levels"}
{"id":"set","type":"set_thinking_level","level":"high"}
{"id":"state","type":"get_state"}
{"id":"cycle","type":"cycle_thinking_level"}
{"id":"state2","type":"get_state"}
EOF
); then
	fail "thinking level RPC session failed"
fi
expect '"command":"get_available_thinking_levels","success":true,"data":{"levels":["off","minimal","low","medium","high","xhigh","max"]}'
expect '"type":"thinking_level_changed","level":"high"'
expect '"id":"set","type":"response","command":"set_thinking_level","success":true'
expect '"thinkingLevel":"high"'
expect '"id":"cycle","type":"response","command":"cycle_thinking_level","success":true,"data":{"level":"xhigh"}'
expect '"thinkingLevel":"xhigh"'
grep -q '"type":"thinking_level_change"' "$thinking_session"
grep -q '"thinkingLevel":"high"' "$thinking_session"
grep -q '"thinkingLevel":"xhigh"' "$thinking_session"

# Model switching validates availability, persists model_change entries, and
# carries/clamps thinking levels across reasoning and non-reasoning models.
model_session=$tmp/models.jsonl
if ! out=$(run_rpc --session "$model_session" --api-key dummy <<'EOF'
{"id":"models","type":"get_available_models"}
{"id":"set","type":"set_model","provider":"anthropic","modelId":"claude-sonnet-4-5"}
{"id":"state","type":"get_state"}
{"id":"cycle","type":"cycle_model"}
{"id":"state2","type":"get_state"}
{"id":"think","type":"set_thinking_level","level":"high"}
{"id":"state3","type":"get_state"}
{"id":"cycle2","type":"cycle_model"}
{"id":"state4","type":"get_state"}
{"id":"faux","type":"set_model","provider":"faux","modelId":"faux"}
{"id":"state5","type":"get_state"}
{"id":"bad","type":"set_model","provider":"nope","modelId":"x"}
EOF
); then
	fail "model switching RPC session failed"
fi
expect '"provider":"anthropic"'
expect '"provider":"openai"'
expect '"provider":"faux"'
expect '"id":"set","type":"response","command":"set_model","success":true,"data":{"provider":"anthropic","id":"claude-sonnet-4-5"'
expect '"id":"state","type":"response","command":"get_state","success":true,"data":{"model":{"provider":"anthropic","id":"claude-sonnet-4-5"'
expect '"thinkingLevel":"off"'
expect '"id":"cycle","type":"response","command":"cycle_model","success":true,"data":{"model":{"provider":"anthropic","id":"claude-haiku-4-5"'
expect '"isScoped":false'
expect '"id":"state2","type":"response","command":"get_state","success":true,"data":{"model":{"provider":"anthropic","id":"claude-haiku-4-5"'
expect '"type":"thinking_level_changed","level":"high"'
expect '"id":"state3","type":"response","command":"get_state","success":true,"data":{"model":{"provider":"anthropic","id":"claude-haiku-4-5"'
expect '"thinkingLevel":"high"'
expect '"id":"cycle2","type":"response","command":"cycle_model","success":true,"data":{"model":{"provider":"openai","id":"gpt-4.1"'
expect '"id":"state4","type":"response","command":"get_state","success":true,"data":{"model":{"provider":"openai","id":"gpt-4.1"'
expect '"thinkingLevel":"off"'
expect '"id":"faux","type":"response","command":"set_model","success":true,"data":{"provider":"faux","id":"faux"'
expect '"id":"state5","type":"response","command":"get_state","success":true,"data":{"model":{"provider":"faux","id":"faux"'
expect '"id":"bad","type":"response","command":"set_model","success":false,"error":"Model not found: nope/x"'
grep -q '"type":"model_change"' "$model_session"
grep -q '"provider":"anthropic","modelId":"claude-haiku-4-5"' "$model_session"
grep -q '"provider":"openai","modelId":"gpt-4.1"' "$model_session"
grep -q '"provider":"faux","modelId":"faux"' "$model_session"
grep -q '"type":"thinking_level_change"' "$model_session"

# A catalog model without credentials is reported as unavailable.
if ! out=$(run_rpc --no-session <<'EOF'
{"id":"set","type":"set_model","provider":"anthropic","modelId":"claude-sonnet-4-5"}
EOF
); then
	fail "missing-auth model switch RPC session failed"
fi
expect '"id":"set","type":"response","command":"set_model","success":false'
expect 'No API key for anthropic/claude-sonnet-4-5'

# Commands and prompt/skill expansion.
mkdir -p "$tmp/templates" "$tmp/skills/review"
cat >"$tmp/templates/greet.md" <<'EOF'
---
description: Greet someone
argument-hint: <name>
---
Hello $1 from template.
EOF
cat >"$tmp/skills/review/SKILL.md" <<'EOF'
---
name: review
description: Review code
---
Review body.
EOF
if ! out=$(run_rpc --no-session --prompt-template "$tmp/templates/greet.md" \
	--skill "$tmp/skills/review/SKILL.md" --faux-text ok <<'EOF'
{"id":"commands","type":"get_commands"}
{"id":"p1","type":"prompt","message":"/greet World"}
{"id":"p2","type":"prompt","message":"/skill:review"}
{"id":"messages","type":"get_messages"}
EOF
); then
	fail "command discovery RPC session failed"
fi
expect '"name":"greet","description":"Greet someone","source":"prompt"'
expect '"name":"skill:review","description":"Review code","source":"skill"'
expect 'Hello World from template.'
expect 'Review body.'

# Queue modes, auto-compaction toggle, and clear_queue.
if ! out=$(run_rpc --no-session --faux-text ok <<'EOF'
{"id":"steer","type":"set_steering_mode","mode":"all"}
{"id":"follow","type":"set_follow_up_mode","mode":"all"}
{"id":"queue","type":"clear_queue"}
{"id":"auto","type":"set_auto_compaction","enabled":true}
{"id":"state","type":"get_state"}
EOF
); then
	fail "state mutation RPC session failed"
fi
expect '"id":"steer","type":"response","command":"set_steering_mode","success":true'
expect '"id":"follow","type":"response","command":"set_follow_up_mode","success":true'
expect '"id":"queue","type":"response","command":"clear_queue","success":true,"data":{"steering":[],"followUp":[]}'
expect '"id":"auto","type":"response","command":"set_auto_compaction","success":true'
expect '"steeringMode":"all"'
expect '"followUpMode":"all"'
expect '"autoCompactionEnabled":true'

# Unsupported queueing is reported instead of hanging.
if ! out=$(run_rpc --no-session --faux-text ok <<'EOF'
{"id":"steer","type":"steer","message":"later"}
{"id":"follow","type":"follow_up","message":"later"}
EOF
); then
	fail "queue rejection RPC session failed"
fi
expect '"id":"steer","type":"response","command":"steer","success":false'
expect '"id":"follow","type":"response","command":"follow_up","success":false'

# EOF with no commands exits cleanly.
if ! out=$(printf '' | run_rpc --no-session --faux-text ok); then
	fail "empty RPC session failed"
fi
if [ -n "$out" ]; then
	fail "empty RPC session produced output"
fi

# --compact and --mode rpc are mutually exclusive.
if (cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --mode rpc --compact \
	--no-session --faux-text ok) >/dev/null 2>&1; then
	fail "--compact was accepted with --mode rpc"
fi

echo "cli_rpc: ok"
