#!/bin/sh
set -eu

tau=${1:?usage: cli_rpc.sh /path/to/tau}
tmp=$(mktemp -d)
# Canonicalize the temporary root: on macOS /var is a symlink to /private/var,
# while the RPC process reports paths from its physical working directory.
tmp=$(cd "$tmp" && pwd -P)
trap 'rm -rf "$tmp"' EXIT
script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
png_b64=$(base64 <"$script_dir/fixtures/images/1x1.png" | tr -d '\n')
jpg_b64=$(base64 <"$script_dir/fixtures/images/1x1.jpg" | tr -d '\n')
wide_b64=$(base64 <"$script_dir/fixtures/images/wide.png" | tr -d '\n')
webp_b64=$(base64 <"$script_dir/fixtures/images/wide.webp" | tr -d '\n')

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

run_rpc_in() {
	dir=$1
	shift
	(cd "$dir" && TAU_CODING_AGENT_DIR="$agent" "$tau" --mode rpc "$@")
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

expect_line() {
	printf '%s\n' "$out" | grep -F -- "$1" | grep -Fq -- "$2" || fail "missing on $1: $2"
}

expect_line_not() {
	if printf '%s\n' "$out" | grep -F -- "$1" | grep -Fq -- "$2"; then
		fail "unexpected on $1: $2"
	fi
}

expect_order() {
	first=$(printf '%s\n' "$out" | grep -nF -- "$1" | head -1 | cut -d: -f1)
	second=$(printf '%s\n' "$out" | grep -nF -- "$2" | head -1 | cut -d: -f1)
	if [ -z "$first" ] || [ -z "$second" ] || [ "$first" -ge "$second" ]; then
		fail "expected '$1' before '$2'"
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
{"id":"bad","type":"nope"}
not-json
EOF
); then
	fail "basic RPC session failed"
fi
# Read-only commands sent while a prompt is running are deferred until it
# settles, so query the persisted session in a second run instead of batching
# them with the prompt.
if ! out2=$(run_rpc --session "$basic_session" <<'EOF'
{"id":"messages","type":"get_messages"}
{"id":"last","type":"get_last_assistant_text"}
{"id":"stats","type":"get_session_stats"}
{"id":"entries","type":"get_entries"}
{"id":"tree","type":"get_tree"}
{"id":"state2","type":"get_state"}
{"id":"models_q","type":"get_available_models","query":"faux"}
{"id":"models_none","type":"get_available_models","query":"zzz"}
EOF
); then
	fail "basic RPC follow-up failed"
fi
out="$out
$out2"

expect '"id":"state","type":"response","command":"get_state","success":true'
expect '"model":{"provider":"faux","id":"faux"'
expect '"command":"get_available_thinking_levels","success":true,"data":{"levels":["off"]}'
expect '"command":"get_available_models","success":true,"data":{"models":['
expect '"provider":"faux"'
expect_not '"provider":"anthropic"'
expect '"id":"models_q","type":"response","command":"get_available_models","success":true,"data":{"models":[{"provider":"faux"'
expect '"id":"models_none","type":"response","command":"get_available_models","success":true,"data":{"models":[]}'
expect '"id":"cycle","type":"response","command":"cycle_model","success":true,"data":null'
expect '"command":"get_commands","success":true,"data":{"commands":[]}'
expect '"type":"agent_start"'
expect '"type":"agent_end"'
expect '"type":"agent_settled","aborted":false'
expect '"id":"prompt","type":"response","command":"prompt","success":true,"data":{"disposition":"started"}'
expect_order '"id":"prompt","type":"response"' '"type":"agent_start"'
expect_order '"id":"prompt","type":"response"' '"type":"agent_settled"'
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
{"id":"q","type":"steer","message":"/greet Queued"}
{"id":"p3","type":"prompt","message":"after queue"}
{"id":"messages","type":"get_messages"}
EOF
); then
	fail "command discovery RPC session failed"
fi
expect '"name":"greet","description":"Greet someone","source":"prompt"'
expect '"name":"skill:review","description":"Review code","source":"skill"'
expect '"id":"q","type":"response","command":"steer","success":true,"data":{"disposition":"queued"}'
expect 'Hello World from template.'
expect 'Review body.'
expect 'Hello Queued from template.'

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

# Idle steer/follow_up queue input for the next prompt; clear_queue returns and
# empties both queues.
if ! out=$(run_rpc --no-session --faux-text "queued response" <<EOF
{"id":"state0","type":"get_state"}
{"id":"steer","type":"steer","message":"steer one"}
{"id":"follow","type":"follow_up","message":"follow one"}
{"id":"state1","type":"get_state"}
{"id":"clear","type":"clear_queue"}
{"id":"state2","type":"get_state"}
{"id":"steer2","type":"steer","message":"steer two","images":[{"type":"image","data":"$png_b64","mimeType":"image/png"}]}
{"id":"follow2","type":"follow_up","message":"follow two"}
{"id":"empty","type":"steer","message":""}
{"id":"badimg","type":"steer","message":"bad image","images":[{"type":"image","data":"***","mimeType":"image/png"}]}
{"id":"badtype","type":"steer","message":"bad image","images":[{"type":"text","data":"AAAA","mimeType":"image/png"}]}
{"id":"badmime","type":"steer","message":"bad image","images":[{"type":"image","data":"AAAA"}]}
{"id":"prompt","type":"prompt","message":"main","images":[{"type":"image","data":"$jpg_b64","mimeType":"image/jpeg"}]}
{"id":"state3","type":"get_state"}
{"id":"messages","type":"get_messages"}
EOF
); then
	fail "queued input RPC session failed"
fi
expect_line '"id":"state0"' '"pendingMessageCount":0'
expect '"type":"queue_update","steering":["steer one"],"followUp":[]'
expect '"id":"steer","type":"response","command":"steer","success":true,"data":{"disposition":"queued"}'
expect '"id":"follow","type":"response","command":"follow_up","success":true,"data":{"disposition":"queued"}'
expect_line '"id":"state1"' '"pendingMessageCount":2'
expect '"type":"queue_update","steering":[],"followUp":[]'
expect '"id":"clear","type":"response","command":"clear_queue","success":true,"data":{"steering":["steer one"],"followUp":["follow one"]}'
expect_line '"id":"state2"' '"pendingMessageCount":0'
expect '"type":"queue_update","steering":["steer two"],"followUp":[]'
expect '"id":"steer2","type":"response","command":"steer","success":true,"data":{"disposition":"queued"}'
expect '"id":"follow2","type":"response","command":"follow_up","success":true,"data":{"disposition":"queued"}'
expect '"id":"empty","type":"response","command":"steer","success":false'
expect 'Message cannot be empty'
expect '"id":"badimg","type":"response","command":"steer","success":false'
expect 'invalid character at byte 0'
expect '"id":"badtype","type":"response","command":"steer","success":false'
expect "image content must have type 'image'"
expect '"id":"badmime","type":"response","command":"steer","success":false'
expect 'image mimeType is required'
expect '"id":"prompt","type":"response","command":"prompt","success":true,"data":{"disposition":"started"}'
expect_line '"id":"state3"' '"pendingMessageCount":0'
expect_line '"id":"messages"' '"text":"steer two"'
expect_line '"id":"messages"' "\"type\":\"image\",\"data\":\"$png_b64\",\"mimeType\":\"image/png\""
expect_line '"id":"messages"' '"text":"main"'
expect_line '"id":"messages"' "\"type\":\"image\",\"data\":\"$jpg_b64\",\"mimeType\":\"image/jpeg\""
expect_line '"id":"messages"' '"text":"follow two"'
expect_line_not '"id":"messages"' '"text":"steer one"'
expect_line_not '"id":"messages"' '"text":"follow one"'

# Image attachments survive session persistence and a fresh process.
image_session=$tmp/image-session.jsonl
if ! out=$(run_rpc --session "$image_session" --faux-text ok <<EOF
{"id":"p","type":"prompt","message":"persist image","images":[{"type":"image","data":"$jpg_b64","mimeType":"image/jpeg"}]}
EOF
); then
	fail "image persistence RPC session failed"
fi
if ! out=$(run_rpc --session "$image_session" --faux-text ok <<'EOF'
{"id":"messages","type":"get_messages"}
EOF
); then
	fail "image reload RPC session failed"
fi
expect_line '"id":"messages"' '"text":"persist image"'
expect_line '"id":"messages"' "\"type\":\"image\",\"data\":\"$jpg_b64\",\"mimeType\":\"image/jpeg\""

# Oversized images are resized to the model's inline limits and carry a
# dimension hint in the user text.
if ! out=$(run_rpc --no-session --faux-text ok <<EOF
{"id":"p","type":"prompt","message":"wide image","images":[{"type":"image","data":"$wide_b64","mimeType":"image/png"}]}
{"id":"messages","type":"get_messages"}
EOF
); then
	fail "wide image RPC session failed"
fi
expect_line '"id":"messages"' '"type":"image"'
expect_line '"id":"messages"' '[Image: original 2001x1, displayed at 2000x1.'

# Oversized WebP cannot be resized by stb, so it is omitted with a hint while
# the rest of the prompt proceeds.
if ! out=$(run_rpc --no-session --faux-text ok <<EOF
{"id":"p","type":"prompt","message":"wide webp","images":[{"type":"image","data":"$webp_b64","mimeType":"image/webp"}]}
{"id":"messages","type":"get_messages"}
EOF
); then
	fail "wide webp RPC session failed"
fi
expect_line '"id":"messages"' '"text":"wide webp'
expect_line '"id":"messages"' '[Image omitted: WebP image exceeds the inline limits and cannot be resized]'

# Session creation, naming, parentSession, and fork-message discovery.
session_a=$tmp/session-a.jsonl
if ! out=$(run_rpc --session "$session_a" --faux-text ok <<EOF
{"id":"p1","type":"prompt","message":"alpha"}
{"id":"name","type":"set_session_name","name":"  Alpha  "}
{"id":"state","type":"get_state"}
{"id":"new","type":"new_session","parentSession":"$session_a"}
{"id":"state2","type":"get_state"}
{"id":"name2","type":"set_session_name","name":"Beta"}
{"id":"empty","type":"set_session_name","name":"   "}
{"id":"p2","type":"prompt","message":"beta"}
{"id":"state3","type":"get_state"}
{"id":"fm","type":"get_fork_messages"}
EOF
); then
	fail "session creation RPC failed"
fi
expect '"type":"session_info_changed","name":"Alpha"'
expect '"id":"name","type":"response","command":"set_session_name","success":true'
expect '"sessionName":"Alpha"'
expect '"id":"new","type":"response","command":"new_session","success":true,"data":{"cancelled":false}'
expect '"id":"empty","type":"response","command":"set_session_name","success":false'
expect 'Session name cannot be empty'
expect '"sessionName":"Beta"'
expect_line '"id":"fm"' '"text":"beta"'
expect_line_not '"id":"fm"' '"text":"alpha"'
old_file=$(printf '%s\n' "$out" | grep -F '"id":"state"' | sed -n 's/.*"sessionFile":"\([^"]*\)".*/\1/p')
new_file=$(printf '%s\n' "$out" | grep -F '"id":"state3"' | sed -n 's/.*"sessionFile":"\([^"]*\)".*/\1/p')
old_id=$(printf '%s\n' "$out" | grep -F '"id":"state"' | sed -n 's/.*"sessionId":"\([^"]*\)".*/\1/p')
new_id=$(printf '%s\n' "$out" | grep -F '"id":"state3"' | sed -n 's/.*"sessionId":"\([^"]*\)".*/\1/p')
[ -n "$new_file" ] || fail "new_session did not return a sessionFile"
[ "$new_file" != "$session_a" ] || fail "new_session kept the old sessionFile"
[ "$new_id" != "$old_id" ] || fail "new_session kept the old sessionId"
grep -q '"parentSession":"'"$session_a"'"' "$new_file" || fail "new session missing parentSession"
grep -q '"name":"Beta"' "$new_file" || fail "new session missing session_info name"
grep -q '"text":"beta"' "$new_file" || fail "new session missing beta message"
if grep -q '"text":"alpha"' "$new_file"; then
	fail "new session contains the old message"
fi
grep -q '"name":"Alpha"' "$session_a" || fail "old session missing session_info name"

# Session switching, including same-cwd, missing files, and cross-cwd rejection.
switch_a=$tmp/switch-a.jsonl
switch_b=$tmp/switch-b.jsonl
if ! out=$(run_rpc --session "$switch_a" --faux-text ok <<'EOF'
{"id":"p","type":"prompt","message":"switch alpha"}
EOF
); then
	fail "switch source session failed"
fi
if ! out=$(run_rpc --session "$switch_b" --faux-text ok <<'EOF'
{"id":"p","type":"prompt","message":"switch beta"}
{"id":"name","type":"set_session_name","name":"Beta Session"}
EOF
); then
	fail "switch target session failed"
fi
if ! out=$(run_rpc --session "$switch_a" --faux-text ok <<EOF
{"id":"switch","type":"switch_session","sessionPath":"$switch_b"}
{"id":"state","type":"get_state"}
{"id":"messages","type":"get_messages"}
{"id":"missing","type":"switch_session","sessionPath":"$tmp/missing-session.jsonl"}
EOF
); then
	fail "session switch RPC failed"
fi
expect '"id":"switch","type":"response","command":"switch_session","success":true,"data":{"cancelled":false}'
expect '"sessionFile":"'"$switch_b"'"'
expect '"sessionName":"Beta Session"'
expect_line '"id":"messages"' '"text":"switch beta"'
expect_line_not '"id":"messages"' '"text":"switch alpha"'
expect '"id":"missing","type":"response","command":"switch_session","success":false'
expect 'No such file or directory'

other_project=$tmp/other-project
mkdir -p "$other_project"
other_session=$tmp/other-session.jsonl
if ! out=$(run_rpc_in "$other_project" --session "$other_session" --faux-text ok <<'EOF'
{"id":"p","type":"prompt","message":"other cwd"}
EOF
); then
	fail "other-cwd session failed"
fi
if ! out=$(run_rpc --session "$switch_a" --faux-text ok <<EOF
{"id":"other","type":"switch_session","sessionPath":"$other_session"}
EOF
); then
	fail "cross-cwd switch RPC failed"
fi
expect '"id":"other","type":"response","command":"switch_session","success":false'
expect 'different working directory'

# Fork, clone, get_fork_messages, and invalid entry ids.
fork_session=$tmp/fork.jsonl
if ! out=$(run_rpc --session "$fork_session" --faux-text ok <<'EOF'
{"id":"p1","type":"prompt","message":"fork one"}
{"id":"p2","type":"prompt","message":"fork two"}
EOF
); then
	fail "fork source session failed"
fi
fork_id=$(grep '"role":"user"' "$fork_session" | grep '"text":"fork two"' |
	sed -n 's/.*"id":"\([^"]*\)".*/\1/p' | tail -n 1)
[ -n "$fork_id" ] || fail "could not find fork entry id"
if ! out=$(run_rpc --session "$fork_session" --faux-text ok <<EOF
{"id":"fm","type":"get_fork_messages"}
{"id":"fork","type":"fork","entryId":"$fork_id"}
{"id":"state","type":"get_state"}
{"id":"messages","type":"get_messages"}
{"id":"clone","type":"clone"}
{"id":"state2","type":"get_state"}
{"id":"bad","type":"fork","entryId":"missing"}
EOF
); then
	fail "fork/clone RPC failed"
fi
expect_line '"id":"fm"' '"text":"fork one"'
expect_line '"id":"fm"' '"text":"fork two"'
expect '"id":"fork","type":"response","command":"fork","success":true,"data":{"text":"fork two","cancelled":false}'
expect_line '"id":"messages"' '"text":"fork one"'
expect_line_not '"id":"messages"' '"text":"fork two"'
expect '"id":"clone","type":"response","command":"clone","success":true,"data":{"cancelled":false}'
expect '"id":"bad","type":"response","command":"fork","success":false'
expect 'Invalid entry ID for forking'
fork_file=$(printf '%s\n' "$out" | grep -F '"id":"state"' | sed -n 's/.*"sessionFile":"\([^"]*\)".*/\1/p')
clone_file=$(printf '%s\n' "$out" | grep -F '"id":"state2"' | sed -n 's/.*"sessionFile":"\([^"]*\)".*/\1/p')
[ -n "$fork_file" ] && [ "$fork_file" != "$fork_session" ] || fail "fork did not switch sessions"
[ -n "$clone_file" ] && [ "$clone_file" != "$fork_file" ] || fail "clone did not switch sessions"
grep -q '"parentSession":"'"$fork_session"'"' "$fork_file" || fail "fork missing parentSession"
grep -q '"parentSession":"'"$fork_file"'"' "$clone_file" || fail "clone missing parentSession"

# Clone requires a selected entry.
if ! out=$(run_rpc --session "$tmp/empty-clone.jsonl" --faux-text ok <<'EOF'
{"id":"clone","type":"clone"}
EOF
); then
	fail "empty clone RPC failed"
fi
expect '"id":"clone","type":"response","command":"clone","success":false'
expect 'Cannot clone session: no current entry selected'

# --no-session keeps new sessions in memory and rejects switching to a file.
if ! out=$(run_rpc --no-session --faux-text ok <<'EOF'
{"id":"state","type":"get_state"}
{"id":"steer","type":"steer","message":"stale queue"}
{"id":"new","type":"new_session"}
{"id":"state2","type":"get_state"}
{"id":"p","type":"prompt","message":"memory clone"}
{"id":"clone","type":"clone"}
{"id":"state3","type":"get_state"}
{"id":"messages","type":"get_messages"}
{"id":"switch","type":"switch_session","sessionPath":"/tmp/unused.jsonl"}
EOF
); then
	fail "no-session RPC failed"
fi
expect '"sessionFile":null'
expect '"id":"steer","type":"response","command":"steer","success":true,"data":{"disposition":"queued"}'
expect '"id":"new","type":"response","command":"new_session","success":true'
expect_line '"id":"state2"' '"pendingMessageCount":0'
expect '"id":"clone","type":"response","command":"clone","success":true,"data":{"cancelled":false}'
expect_line '"id":"messages"' '"text":"memory clone"'
expect '"id":"switch","type":"response","command":"switch_session","success":false'
expect 'disabled by --no-session'

# bash runs in the session cwd and returns the sanitized result.
if ! out=$(run_rpc --no-session <<'EOF'
{"id":"basic","type":"bash","command":"printf hello"}
{"id":"fail","type":"bash","command":"printf out; printf err >&2; exit 3"}
{"id":"cwd","type":"bash","command":"pwd"}
{"id":"ansi","type":"bash","command":"printf '\\033[31mred\\033[0m\\r\\n'"}
{"id":"empty","type":"bash","command":""}
{"id":"missing","type":"bash"}
{"id":"excluded","type":"bash","command":"printf hidden","excludeFromContext":true}
{"id":"trunc","type":"bash","command":"i=0; while [ $i -lt 2101 ]; do echo line$i; i=$((i+1)); done"}
{"id":"stream","type":"bash","command":"printf first; sleep 0.1; printf second"}
{"id":"messages","type":"get_messages"}
EOF
); then
	fail "bash RPC failed"
fi
expect '"id":"basic","type":"response","command":"bash","success":true,"data":{"output":"hello","exitCode":0,"cancelled":false,"truncated":false}'
expect_line '"id":"fail"' '"exitCode":3'
expect_line '"id":"fail"' 'out'
expect_line '"id":"fail"' 'err'
cwd_line=$(printf '%s\n' "$out" | grep -F '"id":"cwd"')
printf '%s\n' "$cwd_line" | grep -Fq "\"output\":\"$project" || fail "bash cwd mismatch"
expect_line '"id":"ansi"' '"output":"red\n"'
expect_line '"id":"empty"' '"output":""'
expect '"id":"missing","type":"response","command":"bash","success":false,"error":"Missing command"'
expect_line '"id":"excluded"' '"output":"hidden"'
trunc_line=$(printf '%s\n' "$out" | grep -F '"id":"trunc"')
printf '%s\n' "$trunc_line" | grep -Fq '"truncated":true' || fail "bash did not truncate"
printf '%s\n' "$trunc_line" | grep -Fq '"output":"line101\n' || fail "bash truncated head"
printf '%s\n' "$trunc_line" | grep -Fq 'line2100\n' || fail "bash missing truncated tail"
full_path=$(printf '%s\n' "$trunc_line" | sed -n 's/.*"fullOutputPath":"\([^"]*\)".*/\1/p')
[ -n "$full_path" ] || fail "bash missing full output path"
[ -f "$full_path" ] || fail "bash full output file missing"
grep -q 'line0$' "$full_path" || fail "bash full output missing head"
grep -q 'line2100$' "$full_path" || fail "bash full output missing tail"
rm -rf "$(dirname "$full_path")"
expect_line '"type":"bash_execution_update"' '"id":"stream"'
printf '%s\n' "$out" | grep -F '"type":"bash_execution_update"' | grep -Fq '"delta":"first' || fail "bash stream update missing"
expect_line '"id":"messages"' '"role":"bashExecution"'
expect_line '"id":"messages"' '"command":"printf hello"'
expect_line '"id":"messages"' '"command":"printf hidden"'
expect_line '"id":"messages"' '"excludeFromContext":true'

# custom_message and branch_summary entries are projected into get_messages
# with pi's agent-message roles, and messageCount matches that projection.
custom_session=$tmp/custom-branch.jsonl
cat >"$custom_session" <<EOF
{"type":"session","version":3,"id":"custom-branch","timestamp":"2026-01-01T00:00:00.000Z","cwd":"$project"}
{"type":"message","id":"m1","parentId":null,"timestamp":"2026-01-01T00:00:01.000Z","message":{"role":"user","content":[{"type":"text","text":"hello"}],"timestamp":1767225601000}}
{"type":"custom_message","id":"c1","parentId":"m1","timestamp":"2026-01-01T00:00:02.000Z","customType":"note","content":"custom note","display":true}
{"type":"branch_summary","id":"b1","parentId":"c1","timestamp":"2026-01-01T00:00:03.000Z","summary":"branch summary","fromId":"root"}
EOF
if ! out=$(run_rpc --session "$custom_session" <<'EOF'
{"id":"messages","type":"get_messages"}
{"id":"state","type":"get_state"}
EOF
); then
	fail "custom/branch RPC failed"
fi
expect_line '"id":"messages"' '"role":"custom"'
expect_line '"id":"messages"' '"customType":"note"'
expect_line '"id":"messages"' '"content":"custom note"'
expect_line '"id":"messages"' '"role":"branchSummary"'
expect_line '"id":"messages"' '"summary":"branch summary"'
expect_line '"id":"messages"' '"fromId":"root"'
expect_line '"id":"state"' '"messageCount":3'

# export_html writes a standalone HTML transcript and returns its path.
export_session=$tmp/export.jsonl
if ! out=$(run_rpc --session "$export_session" --faux-text "export response" <<EOF
{"id":"p","type":"prompt","message":"export <me>"}
{"id":"export","type":"export_html","outputPath":"$tmp/export.html"}
{"id":"default","type":"export_html"}
{"id":"relative","type":"export_html","outputPath":"relative.html"}
EOF
); then
	fail "export_html RPC failed"
fi
expect '"id":"export","type":"response","command":"export_html","success":true,"data":{"path":"'"$tmp"'/export.html"}'
expect '"id":"default","type":"response","command":"export_html","success":true,"data":{"path":"'"$project"'/tau-session-export.html"}'
expect '"id":"relative","type":"response","command":"export_html","success":true,"data":{"path":"'"$project"'/relative.html"}'
[ -f "$tmp/export.html" ] || fail "export_html output missing"
[ -f "$project/tau-session-export.html" ] || fail "export_html default output missing"
[ -f "$project/relative.html" ] || fail "export_html relative output missing"
grep -q 'export &lt;me&gt;' "$tmp/export.html" || fail "export_html missing escaped user text"
grep -q 'export response' "$tmp/export.html" || fail "export_html missing assistant text"

# export_html rejects in-memory and not-yet-written sessions.
if ! out=$(run_rpc --no-session --faux-text ok <<'EOF'
{"id":"p","type":"prompt","message":"hello"}
{"id":"export","type":"export_html"}
EOF
); then
	fail "in-memory export RPC failed"
fi
expect '"id":"export","type":"response","command":"export_html","success":false'
expect 'Cannot export in-memory session to HTML'
if ! out=$(run_rpc --session "$tmp/empty-export.jsonl" <<'EOF'
{"id":"export","type":"export_html"}
EOF
); then
	fail "empty export RPC failed"
fi
expect '"id":"export","type":"response","command":"export_html","success":false'
expect 'Nothing to export yet'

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

# SIGTERM stops an idle RPC loop cleanly.
sig_in=$tmp/sig.in
sig_out=$tmp/sig.out
sig_err=$tmp/sig.err
mkfifo "$sig_in"
exec 3<>"$sig_in"
(cd "$project" && TAU_CODING_AGENT_DIR="$agent" exec "$tau" --mode rpc --no-session \
	--faux-text ok) <"$sig_in" >"$sig_out" 2>"$sig_err" &
sig_pid=$!
printf '{"id":"sigstate","type":"get_state"}\n' >&3
i=0
while [ "$i" -lt 50 ]; do
	if grep -Fq '"id":"sigstate"' "$sig_out" 2>/dev/null; then
		break
	fi
	sleep 0.1
	i=$((i + 1))
done
if ! grep -Fq '"id":"sigstate"' "$sig_out"; then
	kill "$sig_pid" 2>/dev/null || true
	wait "$sig_pid" 2>/dev/null || true
	exec 3>&-
	fail "signal test RPC did not start"
fi
kill -TERM "$sig_pid"
sig_status=0
wait "$sig_pid" || sig_status=$?
exec 3>&-
[ "$sig_status" -eq 0 ] || fail "SIGTERM exit status $sig_status"

echo "cli_rpc: ok"
