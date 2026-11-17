#!/bin/sh

set -eu

action=${1:-}
harness=${2:-}

case "$harness" in
  claude|codex) ;;
  *) exit 64 ;;
esac

# Keep the legacy state namespace so already-running project hooks and
# watchers pair cleanly with the user-level hooks during and after migration.
# Activity is keyed by harness/session, never restricted to a project path.
uid=$(/usr/bin/id -u)
if [ -n "${TMPDIR:-}" ]; then
  state_root=${TMPDIR%/}/md-review-turn-awake
else
  state_root=/private/tmp/md-review-turn-awake-$uid
fi

cleanup_marker() {
  marker=$1
  case "$marker" in
    "$state_root"/*.active) ;;
    *) return 1 ;;
  esac
  /bin/rm -f "$marker"
}

if [ "$action" = wait ]; then
  marker=${3:-}
  owner_pid=${4:-0}
  deadline=${5:-0}

  case "$owner_pid:$deadline" in
    *[!0-9:]*) exit 64 ;;
  esac
  case "$marker" in
    "$state_root"/*.active) ;;
    *) exit 64 ;;
  esac

  missing_claude_inhibitor=0
  seen_claude_inhibitor=0
  while [ -f "$marker" ]; do
    now=$(/bin/date +%s)
    if [ "$now" -ge "$deadline" ]; then
      break
    fi

    if [ "$owner_pid" -gt 0 ]; then
      if ! /bin/kill -0 "$owner_pid" 2>/dev/null; then
        break
      fi

      # Claude Code has no interrupt hook. Its native turn inhibitor is a direct
      # caffeinate child and is restarted during long turns. Headless Claude
      # does not create that child: only use its disappearance as an interrupt
      # signal after actually observing it. Stop/failure/session-end, owner exit
      # and the bounded lease still cover headless turns.
      if [ "$harness" = claude ]; then
        if /usr/bin/pgrep -P "$owner_pid" -x caffeinate >/dev/null 2>&1; then
          seen_claude_inhibitor=1
          missing_claude_inhibitor=0
        elif [ "$seen_claude_inhibitor" -eq 1 ]; then
          missing_claude_inhibitor=$((missing_claude_inhibitor + 1))
          if [ "$missing_claude_inhibitor" -ge 5 ]; then
            break
          fi
        fi
      fi
    fi

    /bin/sleep 1
  done

  cleanup_marker "$marker" || true
  exit 0
fi

case "$action" in
  start|stop) ;;
  *) exit 64 ;;
esac

payload=$(/bin/cat)
field() {
  printf '%s' "$payload" | /usr/bin/plutil -extract "$1" raw -expect string -o - - 2>/dev/null || true
}
session_id=$(field session_id)
[ -n "$session_id" ] || exit 0
event=$(field hook_event_name)
agent_id=$(field agent_id)
turn_id=$(field turn_id)

hash() {
  printf '%s' "$1" | /usr/bin/shasum -a 256 | /usr/bin/awk '{print $1}'
}

session_key=$(hash "$session_id")
session_dir=$state_root/$harness-$session_key

umask 077
/bin/mkdir -p "$state_root"

# Parallel tool hooks share one session. Serialize their tiny marker updates so
# a repeated start cannot race a stop or launch duplicate inhibitors.
lock=$session_dir.lock
attempt=0
until /bin/mkdir "$lock" 2>/dev/null; do
  lock_pid=$(/bin/cat "$lock/pid" 2>/dev/null || true)
  case "$lock_pid" in
    ''|*[!0-9]*)
      modified=$(/usr/bin/stat -f %m "$lock" 2>/dev/null || /bin/date +%s)
      if [ $(( $(/bin/date +%s) - modified )) -gt 5 ]; then
        /bin/rmdir "$lock" 2>/dev/null || true
      fi
      ;;
    *)
      if ! /bin/kill -0 "$lock_pid" 2>/dev/null; then
        /bin/rm -f "$lock/pid"
        /bin/rmdir "$lock" 2>/dev/null || true
      fi
      ;;
  esac
  attempt=$((attempt + 1))
  [ "$attempt" -lt 30 ] || exit 1
  /bin/sleep 0.05
done
printf '%s\n' "$$" > "$lock/pid"
trap '/bin/rm -f "$lock/pid"; /bin/rmdir "$lock" 2>/dev/null || true' EXIT
/bin/mkdir -p "$session_dir"

cleanup_session() {
  for marker in "$session_dir"/*.active; do
    [ -f "$marker" ] || continue
    cleanup_marker "$marker"
  done
}

# Session end and Claude's delayed idle notification mean no work remains.
# A normal parent Stop must preserve independent subagent assertions.
case "$event" in
  SessionEnd|Notification)
    cleanup_session
    /bin/rm -f "$session_dir"/done-*
    /bin/rmdir "$session_dir" 2>/dev/null || true
    exit 0
    ;;
esac

if [ -n "$agent_id" ] && [ "$agent_id" != "$session_id" ]; then
  scope=child-$(hash "$agent_id")
else
  scope=main-$(hash "$turn_id")
fi

# Background requests must not resurrect a completed turn. Child activity is
# paired through SubagentStart/SubagentStop; model requests alone are not a
# reliable child-lifecycle boundary.
if [ "$event" = PreModelRequest ]; then
  [ -n "$turn_id" ] || exit 0
  case "$scope" in child-*) exit 0 ;; esac
  [ ! -f "$session_dir/done-$(hash "$turn_id")" ] || exit 0
fi

if [ "$action" = stop ]; then
  if [ "$harness" = codex ] && [ -n "$turn_id" ] && { [ "$event" = Stop ] || [ "$event" = Interrupt ]; }; then
    : > "$session_dir/done-$(hash "$turn_id")"
    # A small recent set covers late housekeeping requests without growing for
    # the lifetime of a long-running goal conversation.
    /bin/ls -t "$session_dir"/done-* 2>/dev/null | /usr/bin/tail -n +17 |
      while IFS= read -r old; do /bin/rm -f "$old"; done
  fi
  for marker in "$session_dir/$scope-"*.active "$session_dir"/turn-*.active; do
    [ -f "$marker" ] || continue
    cleanup_marker "$marker"
  done
  exit 0
fi

# Model/tool hooks can repeat within one turn. Reuse its live assertion rather
# than replacing it on every request. Unique markers make watcher cleanup safe
# when an old turn exits after the next has already started.
for marker in "$session_dir/$scope-"*.active; do
  [ -f "$marker" ] || continue
  assertion_pid=$(/bin/cat "$marker")
  case "$assertion_pid" in
    ''|*[!0-9]*) ;;
    *) /bin/kill -0 "$assertion_pid" 2>/dev/null && exit 0 ;;
  esac
  cleanup_marker "$marker"
done

# Retire legacy and superseded main-turn markers, never a sibling's marker.
for marker in "$session_dir"/turn-*.active "$session_dir"/main-*.active; do
  [ -f "$marker" ] || continue
  case "$scope:$marker" in
    main-*:*) cleanup_marker "$marker" ;;
  esac
done

# Preferences affect the next new assertion. Existing leases retain their
# deadline; wait/stop/cleanup never depend on configuration remaining enabled.
config_file=${AGENT_AWAKE_CONFIG:-${XDG_CONFIG_HOME:-$HOME/.config}/agent-awake/config.json}
config_seconds=43200
if [ -f "$config_file" ]; then
  enabled=$(/usr/bin/plutil -extract enabled raw -expect bool -o - "$config_file" 2>/dev/null || true)
  [ "$enabled" != false ] || exit 0
  configured=$(/usr/bin/plutil -extract maxTurnSeconds raw -expect integer -o - "$config_file" 2>/dev/null || true)
  [ -z "$configured" ] || config_seconds=$configured
fi
max_seconds=${AGENT_TURN_AWAKE_MAX_SECONDS:-${MD_REVIEW_TURN_AWAKE_MAX_SECONDS:-$config_seconds}}
# Strip leading zeros before shell arithmetic and bound the length before numeric
# comparison so invalid environment/config values cannot overflow the shell.
max_seconds=$(printf '%s' "$max_seconds" | /usr/bin/sed 's/^0*//')
case "$max_seconds" in ''|*[!0-9]*) max_seconds=43200 ;; esac
if [ "${#max_seconds}" -gt 5 ]; then max_seconds=43200; fi
if [ "$max_seconds" -lt 1 ] || [ "$max_seconds" -gt 86400 ]; then max_seconds=43200; fi

discover_owner_pid() {
  current=$PPID
  depth=0
  while [ "$current" -gt 1 ] && [ "$depth" -lt 10 ]; do
    command_name=$(/bin/ps -p "$current" -o comm= 2>/dev/null || true)
    command_name=${command_name##*/}
    case "$harness:$command_name" in
      claude:claude|codex:codex)
        printf '%s\n' "$current"
        return 0
        ;;
    esac
    parent=$(/bin/ps -p "$current" -o ppid= 2>/dev/null | /usr/bin/tr -d ' ' || true)
    case "$parent" in
      ''|*[!0-9]*) return 1 ;;
    esac
    current=$parent
    depth=$((depth + 1))
  done
  return 1
}

owner_pid=$(discover_owner_pid || true)
owner_pid=${owner_pid:-0}
now=$(/bin/date +%s)
deadline=$((now + max_seconds))
marker=$session_dir/$scope-$now-$$.active
: > "$marker"

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
script_path=$script_dir/$(basename -- "$0")

# UserIsActive expires after five seconds unless given an explicit timeout,
# even when caffeinate runs a utility. The watcher still releases all assertions
# as soon as the activity ends; the timeout also bounds abnormal cleanup.
/usr/bin/caffeinate -diu -t "$max_seconds" "$script_path" wait "$harness" "$marker" "$owner_pid" "$deadline" \
  </dev/null >/dev/null 2>&1 &
printf '%s\n' "$!" > "$marker"

exit 0
