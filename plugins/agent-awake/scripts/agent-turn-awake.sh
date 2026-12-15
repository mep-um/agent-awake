#!/bin/sh
set -eu
action=${1:-}
harness=${2:-}
case "$harness" in claude|codex) ;; *) exit 64 ;; esac
case "$action" in start|stop) ;; *) exit 64 ;; esac

# The login listener and short-lived writer share one root-owned binary.
# A plugin installed before the listener (or left after removal) stays inert.
helper='/private/var/db/local.agent-awake.lid-guard/Agent Awake'
[ -x "$helper" ] || exit 0
payload=$(/bin/cat)
field() {
  printf '%s' "$payload" | /usr/bin/plutil -extract "$1" raw -expect string -o - - 2>/dev/null || true
}
hash() {
  printf '%s' "$1" | /usr/bin/shasum -a 256 | /usr/bin/awk '{print $1}'
}
session_id=$(field session_id)
[ -n "$session_id" ] || exit 0
event=$(field hook_event_name)
agent_id=$(field agent_id)
turn_id=$(field turn_id)
# Preserve the legacy key for the default profile. Some hosts omit the
# configuration variable but execute the hook from a profile-local cache.
default_home=$HOME/.$harness
case "$harness" in
  codex) profile=${CODEX_HOME:-} ;;
  claude) profile=${CLAUDE_CONFIG_DIR:-} ;;
esac
if [ -z "$profile" ]; then
  case "$0" in
    */plugins/cache/agent-awake-local/agent-awake/*/scripts/agent-turn-awake.sh)
      profile=${0%/plugins/cache/agent-awake-local/agent-awake/*/scripts/agent-turn-awake.sh} ;;
    *) profile=$default_home ;;
  esac
fi
if [ "$profile" = "$default_home" ] || [ "$profile" -ef "$default_home" ]; then
  session=$(hash "$session_id")
else
  profile=$(CDPATH='' cd -P "$profile" && pwd -P) || exit 0
  session=$(printf '%s\0%s' "$profile" "$session_id" | /usr/bin/shasum -a 256 | /usr/bin/awk '{print $1}')
fi
scope=main
turn=$(hash "$turn_id")
key=$turn
if [ -n "$agent_id" ] && [ "$agent_id" != "$session_id" ]; then
  scope=child
  key=$(hash "$agent_id")
fi

case "$event" in
  SessionEnd|Notification) action=end ;;
  PreModelRequest)
    [ -n "$turn_id" ] && [ "$scope" = main ] || exit 0
    action=model ;;
  Stop|Interrupt)
    if [ "$harness" = codex ] && [ -n "$turn_id" ]; then action=done; fi ;;
esac

max_seconds=0
case "$action" in
  start|model)
    config_file=${AGENT_AWAKE_CONFIG:-${XDG_CONFIG_HOME:-$HOME/.config}/agent-awake/config.json}
    config_seconds=43200
    enabled=true
    if [ -f "$config_file" ]; then
      enabled=$(/usr/bin/plutil -extract enabled raw -expect bool -o - "$config_file" 2>/dev/null || true)
      configured=$(/usr/bin/plutil -extract maxTurnSeconds raw -expect integer -o - "$config_file" 2>/dev/null || true)
      [ -z "$configured" ] || config_seconds=$configured
    fi
    if [ "$enabled" != false ]; then
      max_seconds=${AGENT_TURN_AWAKE_MAX_SECONDS:-${MD_REVIEW_TURN_AWAKE_MAX_SECONDS:-$config_seconds}}
      max_seconds=$(printf '%s' "$max_seconds" | /usr/bin/sed 's/^0*//')
      case "$max_seconds" in ''|*[!0-9]*|??????*) max_seconds=43200 ;; esac
      if [ "$max_seconds" -gt 86400 ]; then max_seconds=43200; fi
    fi ;;
esac
exec "$helper" turn "$action" "$harness" "$session" "$scope" "$key" "$max_seconds" "$turn"
