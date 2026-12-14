#!/bin/sh
# Manual, bounded keep-awake session; no saved settings or hooks are changed.
set -eu

usage() {
  printf '%s\n' 'Usage: ./keep-awake.sh [hours]' \
    'Keep this Mac and its display awake in the background.' \
    'Default: 12 hours. Range: 1–24 whole hours.' \
    'Example: ./keep-awake.sh 4  # four hours'
}

case "${1:-}" in
  -h|--help) usage; exit 0 ;;
esac
[ "$#" -le 1 ] || { usage >&2; exit 64; }
hours=${1-12}
case "$hours" in
  ''|*[!0-9]*|0*) usage >&2; exit 64 ;;
esac
if [ "${#hours}" -gt 2 ] || [ "$hours" -gt 24 ]; then
  usage >&2
  exit 64
fi
seconds=$((hours * 3600))
[ "$(/usr/bin/uname -s)" = Darwin ] || {
  printf '%s\n' 'This script requires macOS.' >&2
  exit 69
}

# Launch in the current user's GUI session so command-runner cleanup cannot
# reap the inhibitor. A nohup child still belongs to the command's job tree.
uid=$(/usr/bin/id -u)
if [ "$(/bin/launchctl managername)" != Aqua ]; then
  printf '%s\n' 'Run this from the logged-in Mac user’s desktop session.' >&2
  exit 1
fi
handoff=$(/usr/bin/mktemp -d "${TMPDIR:-/tmp}/agent-awake.XXXXXXXX")
label=local.agent-awake.manual.${handoff##*.}
trap '/bin/rm -f "$handoff/pid"; /bin/rmdir "$handoff" 2>/dev/null || true' EXIT

# A one-shot job, not a startup agent. The job drops its registration after
# caffeinate exits; stopping this exact job also releases its assertion.
if ! /bin/launchctl submit -l "$label" -- /bin/sh -c '
  seconds=$1
  label=$2
  ready=$3
  /usr/bin/caffeinate -diu -t "$seconds" </dev/null >/dev/null 2>&1 &
  child=$!
  stop_child() {
    kill "$child" 2>/dev/null || true
    wait "$child" 2>/dev/null || true
    exit 1
  }
  trap stop_child HUP INT TERM
  printf "%s\n" "$child" > "$ready"
  wait "$child" || true
  /bin/launchctl remove "$label" >/dev/null 2>&1 || true
' agent-awake "$seconds" "$label" "$handoff/pid"; then
  printf '%s\n' 'macOS did not allow this session to start a temporary keep-awake job.' >&2
  exit 1
fi

attempt=0
while [ "$attempt" -lt 40 ]; do
  awake_pid=$(/bin/cat "$handoff/pid" 2>/dev/null || true)
  case "$awake_pid" in
    ''|*[!0-9]*) ;;
    *)
      if /usr/bin/pmset -g assertions | /usr/bin/awk -v pid="$awake_pid" '
        $1 == "pid" && $2 == pid "(caffeinate):" {
          if ($5 == "PreventUserIdleSystemSleep") idle_system = 1
          if ($5 == "PreventUserIdleDisplaySleep") display = 1
          if ($5 == "UserIsActive") active = 1
        }
        END { exit !(idle_system && display && active) }
      '; then
        printf 'pid=%s\nhours=%s\nseconds=%s\nstate=active\njob=%s\n' "$awake_pid" "$hours" "$seconds" "$label"
        exit 0
      fi
      ;;
  esac
  attempt=$((attempt + 1))
  /bin/sleep 0.05
done

/bin/launchctl bootout "gui/$uid/$label" >/dev/null 2>&1 || true
printf '%s\n' 'Could not verify keep-awake assertions; the temporary job was stopped.' >&2
exit 1
