#!/bin/sh
set -eu

tau=$1
fixture=$2
work=$(mktemp -d "${TMPDIR:-/tmp}/tau-cli-mcp.XXXXXX")
trap 'rm -rf "$work"' EXIT INT TERM
home="$work/home"
mkdir -p "$home/.pi/agent"
config="$home/.pi/agent/mcp.json"

cat >"$config" <<JSON
{
  "mcpServers": {
    "alpha": {
      "command": "$fixture",
      "env": {
        "MCP_FIXTURE_ANNOUNCE": "1"
      }
    }
  }
}
JSON

out=$(HOME="$home" "$tau" --print --no-session --model faux/faux \
	--faux-text "mcp cli" --tools mcp__alpha__echo hi 2>&1)
case "$out" in
	*"mcp fixture ready"*) ;;
	*) echo "cli_mcp: configured MCP server did not start" >&2; exit 1 ;;
esac
case "$out" in
	*"mcp cli"*) ;;
	*) echo "cli_mcp: expected output was not printed" >&2; exit 1 ;;
esac

out=$(HOME="$home" "$tau" --print --no-session --no-mcp --model faux/faux \
	--faux-text "no mcp" --tools mcp__alpha__echo hi 2>&1)
case "$out" in
	*"mcp fixture ready"*)
		echo "cli_mcp: --no-mcp still started the server" >&2
		exit 1
		;;
esac

printf '{bad json' >"$config"
if HOME="$home" "$tau" --print --no-session --model faux/faux \
	--faux-text "bad" hi >"$work/out" 2>"$work/err"; then
	echo "cli_mcp: invalid MCP config should fail" >&2
	exit 1
fi
grep -q "invalid JSON" "$work/err"
