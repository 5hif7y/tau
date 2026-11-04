#!/bin/sh
set -eu

tau=${1:?usage: cli_models_local.sh /path/to/tau}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

agent=$tmp/agent
project=$tmp/project
mkdir -p "$agent" "$project/.pi"

cat >"$agent/models.json" <<'EOF'
{
  "providers": {
    "ollama": {
      "baseUrl": "http://127.0.0.1:1/v1",
      "api": "openai-completions",
      "models": [
        {"id": "llama3.1", "name": "Llama 3.1",
         "contextWindow": 131072, "maxTokens": 8192}
      ]
    },
    "llamacpp": {
      "baseUrl": "http://127.0.0.1:1/v1",
      "api": "openai-completions",
      "models": [{"id": "local-model", "maxTokens": 4096}]
    }
  }
}
EOF

out=$(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" models list ollama)
printf '%s\n' "$out" | grep -q 'ollama/llama3.1'
printf '%s\n' "$out" | grep -q 'context=131072'

out=$(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" models list local-model)
printf '%s\n' "$out" | grep -q 'llamacpp/local-model'

# Project models are loaded only with trust.
cat >"$project/.pi/models.json" <<'EOF'
{"providers": {"project": {"baseUrl": "http://127.0.0.1:1/v1",
 "api": "openai-completions", "models": [{"id": "proj"}]}}}
EOF
cat >"$agent/settings.json" <<'EOF'
{"defaultProjectTrust": "always"}
EOF
out=$(cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" models list project)
printf '%s\n' "$out" | grep -q 'project/proj'

cat >"$agent/settings.json" <<'EOF'
{"defaultProjectTrust": "never"}
EOF
if (cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" models list project |
	grep -q 'project/proj'); then
	echo "untrusted project models were loaded" >&2
	exit 1
fi

# Keyless custom model: no auth error, the connection failure is the expected
# outcome. --no-auth does the same for an ad-hoc base URL.
if (cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --print \
	--model ollama/llama3.1 --max-tokens 8 hi >/dev/null 2>"$tmp/err"); then
	echo "keyless model unexpectedly reached a server" >&2
	exit 1
fi
if grep -q 'missing API key' "$tmp/err"; then
	cat "$tmp/err" >&2
	exit 1
fi

if (cd "$project" && TAU_CODING_AGENT_DIR="$agent" "$tau" --print --no-auth \
	--model openai/adhoc --base-url http://127.0.0.1:1/v1 --max-tokens 8 \
	hi >/dev/null 2>"$tmp/err2"); then
	echo "--no-auth unexpectedly reached a server" >&2
	exit 1
fi
if grep -q 'missing API key' "$tmp/err2"; then
	cat "$tmp/err2" >&2
	exit 1
fi
