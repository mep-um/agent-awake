#!/bin/sh
# Run as the installing user. Only system tools and the installed binary run as root.
set -eu
PATH=/usr/bin:/bin:/usr/sbin:/sbin
export PATH
label=local.agent-awake.lid-guard
root=/private/var/db/$label
program="$root/Agent Awake"
plist=/Library/LaunchDaemons/$label.plist
uid=$(/usr/bin/id -u)
agent=$HOME/Library/LaunchAgents/$label.relay.plist
gui=gui/$uid

# launchctl uses 113 for an absent service. Other failures are inconclusive.
service_state() {
  target=$1
  shift
  if report=$("$@" /bin/launchctl print "$target" 2>&1); then
    case "$report" in
      *"state = running"*) echo running ;;
      *) echo loaded ;;
    esac
  elif [ "$?" -eq 113 ]; then
    echo absent
  else
    echo 'Cannot determine launchd service state.' >&2
    return 1
  fi
}

pending_recovery() {
  [ -e "$root/owned" ] || [ -e "$root/battery-owned" ] || [ -e "$root/ac-owned" ]
}

usage() {
  echo 'Usage: ./lid-guard.sh status | uninstall | install [--ac-seconds 1..86400] [--battery-seconds 1..86400] [--min-battery 1..100]' >&2
  exit 64
}

[ "$uid" -gt 0 ] || { echo 'Run as your login user, without sudo.' >&2; exit 77; }
action=${1:-}
[ "$#" -gt 0 ] && shift
case $action in
  install)
    ac=7200 battery=1800 minimum=20
    seen=' '
    while [ "$#" -gt 0 ]; do
      [ "$#" -ge 2 ] || usage
      case "$seen" in *" $1 "*) usage ;; esac
      seen="$seen$1 "
      case "$2" in ''|*[!0-9]*|0*|??????*) usage ;; esac
      [ "$2" -le 86400 ] || usage
      case "$1" in
        --ac-seconds) ac=$2 ;;
        --battery-seconds) battery=$2 ;;
        --min-battery) [ "$2" -le 100 ] || usage; minimum=$2 ;;
        *) usage ;;
      esac
      shift 2
    done
    if [ -e "$root" ] || [ -e "$plist" ] || [ -L "$root" ] || [ -L "$plist" ] ||
       [ -e "$agent" ] || [ -L "$agent" ]; then
      echo 'Existing installation or conflict. Inspect before uninstalling.' >&2
      exit 1
    fi ;;
  status) [ "$#" -eq 0 ] || usage ;;
  uninstall)
    [ "$#" -eq 0 ] || usage
    # Older installations use the original executable name, including for recovery.
    if [ ! -e "$program" ] && [ ! -L "$program" ]; then program="$root/guard"; fi
    [ -x "$program" ] && [ ! -L "$root" ] && [ ! -L "$program" ] ||
      { echo 'Installed guard missing. Inspect the installation before recovery.' >&2; exit 1; }
    /usr/bin/sudo -v
    service=$(service_state "system/$label" /usr/bin/sudo -n)
    if [ -e "$plist" ]; then
      [ "$plist" -ef "$root/daemon.plist" ] ||
        { echo 'Refusing to remove a different launch daemon.' >&2; exit 1; }
    elif [ "$service" != absent ] || pending_recovery; then
      echo 'Service or recovery journal present without its plist. Inspect before recovery.' >&2
      exit 1
    fi
    relay=absent
    if [ -e "$root/relay.plist" ]; then
      if [ -e "$plist" ] && [ "$(/usr/bin/plutil -extract ProgramArguments.2 raw -o - "$root/relay.plist")" != "$uid" ]; then
        echo 'Retry from the installing account.' >&2
        exit 1
      fi
    fi
    /usr/bin/sudo "$program" drain
    if [ "$service" = absent ] && pending_recovery; then
      # Restore supervision for a pending recovery, with rearming inhibited.
      /usr/bin/sudo /bin/launchctl bootstrap system "$plist"
      service=loaded
    fi
    if [ "$service" != absent ]; then
      attempt=0
      while [ ! -e "$root/drained" ] || pending_recovery; do
        attempt=$((attempt + 1))
        if [ "$attempt" -gt 30 ]; then
          echo 'Disarm not confirmed. Leaving launchd recovery enabled. Retry uninstall.' >&2
          exit 1
        fi
        /bin/sleep 1
      done
      /usr/bin/sudo /bin/launchctl bootout system "$plist"
      [ "$(service_state "system/$label" /usr/bin/sudo -n)" = absent ] || exit 1
    fi
    /usr/bin/sudo "$program" recover ||
      { echo 'Recovery incomplete. Keep the installed guard and retry uninstall.' >&2; exit 1; }
    # GUI lookup and link verification may fail after logout. Leave the
    # installation intact for retry, with power settings already restored.
    if [ -e "$root/relay.plist" ]; then
      relay=$(service_state "$gui/$label.relay")
      if [ -L "$agent" ] && [ "$(/usr/bin/readlink "$agent")" = "$root/relay.plist" ]; then
        :
      elif [ -e "$agent" ] || [ -L "$agent" ] || [ "$relay" != absent ]; then
        echo 'Cannot verify the login relay. Retry from the installing account.' >&2
        exit 1
      fi
    fi
    if [ "$relay" != absent ]; then
      /bin/launchctl bootout "$gui/$label.relay"
      [ "$(service_state "$gui/$label.relay")" = absent ] || exit 1
    fi
    if [ -e "$root/relay.plist" ] && [ -L "$agent" ]; then
      [ "$(/usr/bin/readlink "$agent")" = "$root/relay.plist" ] || exit 1
      /bin/rm "$agent"
    fi
    if [ -e "$plist" ]; then /usr/bin/sudo /bin/rm "$plist"; fi
    /usr/bin/sudo /bin/rm -f "$root/relay.plist" "$root/events" "$root/connected"
    /usr/bin/sudo /bin/rm -f "$root/daemon.plist" "$root/drained" "$root/drain" "$program"
    /usr/bin/sudo /bin/rmdir "$root"
    echo 'Lid guard removed.'
    exit 0 ;;
  *) usage ;;
esac

cd -P "$(dirname "$0")"
build=$(/usr/bin/mktemp -d /private/tmp/agent-awake-build.XXXXXXXX)
trap '/bin/rm -f "$build/guard"; /bin/rmdir "$build"' EXIT
/usr/bin/clang -O2 -Wall -Wextra -Werror lid-guard/main.c lid-guard/observe.c lid-guard/policy.c lid-guard/events.c lid-guard/turns.c \
  -framework IOKit -framework CoreFoundation -framework CoreGraphics -o "$build/guard"
if [ "$action" = status ]; then
  service=uninstalled
  if [ -e "$root" ] || [ -e "$plist" ]; then
    service=$(service_state "system/$label") || service=unknown
  fi
  relay=uninstalled
  if [ -e "$root/relay.plist" ] || [ -L "$agent" ]; then
    relay=$(service_state "$gui/$label.relay") || relay=unknown
  fi
  journal=absent
  if [ -e "$root/owned" ]; then journal=present; fi
  drain=absent
  if [ -e "$root/drain" ]; then drain=requested; fi
  battery_journal=absent ac_journal=absent
  if [ -e "$root/battery-owned" ]; then battery_journal=present; fi
  if [ -e "$root/ac-owned" ]; then ac_journal=present; fi
  connected=no
  if [ -e "$root/connected" ]; then connected=yes; fi
  echo "daemon=$service journal=$journal drain=$drain batteryJournal=$battery_journal acJournal=$ac_journal relay=$relay connected=$connected snapshot=unverified"
  exec_status=0
  "$build/guard" status || exec_status=$?
  exit "$exec_status"
fi
"$build/guard" status
[ "$(service_state "$gui/$label.relay")" = absent ] ||
  { echo 'Cannot confirm that the login relay is absent.' >&2; exit 1; }
/bin/mkdir -p "$HOME/Library/LaunchAgents"
/usr/bin/sudo -v
[ "$(service_state "system/$label" /usr/bin/sudo -n)" = absent ] ||
  { echo 'Cannot confirm that the service is absent.' >&2; exit 1; }

/usr/bin/sudo /bin/mkdir -m 711 "$root"
if ! /usr/bin/sudo /usr/bin/install -o root -g wheel -m 755 "$build/guard" "$program"; then
  /usr/bin/sudo /bin/rmdir "$root"
  exit 1
fi
trap 'echo "Installation incomplete. Run ./lid-guard.sh uninstall to recover." >&2; /bin/rm -f "$build/guard"; /bin/rmdir "$build"' EXIT
/usr/bin/sudo "$program" publish "$uid" "$ac" "$battery" "$minimum"
/bin/ln -s "$root/relay.plist" "$agent"
/usr/bin/sudo /bin/launchctl bootstrap system "$plist"
attempt=0
while [ "$(service_state "system/$label" /usr/bin/sudo -n)" != running ] || [ ! -S "$root/events" ]; do
  attempt=$((attempt + 1))
  [ "$attempt" -lt 10 ] || exit 1
  /bin/sleep 1
done
/bin/launchctl bootstrap "$gui" "$agent"
attempt=0
while [ "$(service_state "$gui/$label.relay")" != running ] || [ ! -e "$root/connected" ]; do
  attempt=$((attempt + 1))
  [ "$attempt" -lt 10 ] || exit 1
  /bin/sleep 1
done
trap '/bin/rm -f "$build/guard"; /bin/rmdir "$build"' EXIT
echo "Installed $label for UID $uid. AC ${ac}s, battery ${battery}s, minimum ${minimum}%."
