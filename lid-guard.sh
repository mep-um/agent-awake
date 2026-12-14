#!/bin/sh
# Run as the installing user. Only system tools and the installed binary run as root.
set -eu
PATH=/usr/bin:/bin:/usr/sbin:/sbin
export PATH
label=local.agent-awake.lid-guard
root=/private/var/db/$label
plist=/Library/LaunchDaemons/$label.plist
uid=$(/usr/bin/id -u)

# launchctl uses 113 for an absent service. Other failures are inconclusive.
service_state() {
  if report=$("$@" /bin/launchctl print "system/$label" 2>&1); then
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
    if [ -e "$root" ] || [ -e "$plist" ] || [ -L "$root" ] || [ -L "$plist" ]; then
      echo 'Existing installation or conflict. Inspect before uninstalling.' >&2
      exit 1
    fi ;;
  status) [ "$#" -eq 0 ] || usage ;;
  uninstall)
    [ "$#" -eq 0 ] || usage
    [ -x "$root/guard" ] && [ ! -L "$root" ] && [ ! -L "$root/guard" ] ||
      { echo 'Installed guard missing. Inspect the installation before recovery.' >&2; exit 1; }
    /usr/bin/sudo -v
    service=$(service_state /usr/bin/sudo -n)
    if [ -e "$plist" ]; then
      [ "$plist" -ef "$root/daemon.plist" ] ||
        { echo 'Refusing to remove a different launch daemon.' >&2; exit 1; }
    elif [ "$service" != absent ] || pending_recovery; then
      echo 'Service or recovery journal present without its plist. Inspect before recovery.' >&2
      exit 1
    fi
    /usr/bin/sudo "$root/guard" drain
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
      [ "$(service_state /usr/bin/sudo -n)" = absent ] || exit 1
    fi
    /usr/bin/sudo "$root/guard" recover ||
      { echo 'Recovery incomplete. Keep the installed guard and retry uninstall.' >&2; exit 1; }
    if [ -e "$plist" ]; then /usr/bin/sudo /bin/rm "$plist"; fi
    /usr/bin/sudo /bin/rm -f "$root/daemon.plist" "$root/drained" "$root/drain" "$root/guard"
    /usr/bin/sudo /bin/rmdir "$root"
    echo 'Lid guard removed.'
    exit 0 ;;
  *) usage ;;
esac

cd -P "$(dirname "$0")"
build=$(/usr/bin/mktemp -d /private/tmp/agent-awake-build.XXXXXXXX)
trap '/bin/rm -f "$build/guard"; /bin/rmdir "$build"' EXIT
/usr/bin/clang -O2 -Wall -Wextra -Werror lid-guard/main.c lid-guard/observe.c lid-guard/policy.c \
  -framework IOKit -framework CoreFoundation -o "$build/guard"
if [ "$action" = status ]; then
  service=uninstalled
  if [ -e "$root" ] || [ -e "$plist" ]; then
    service=$(service_state) || service=unknown
  fi
  journal=absent
  if [ -e "$root/owned" ]; then journal=present; fi
  drain=absent
  if [ -e "$root/drain" ]; then drain=requested; fi
  battery_journal=absent ac_journal=absent
  if [ -e "$root/battery-owned" ]; then battery_journal=present; fi
  if [ -e "$root/ac-owned" ]; then ac_journal=present; fi
  echo "daemon=$service journal=$journal drain=$drain batteryJournal=$battery_journal acJournal=$ac_journal snapshot=unverified"
  exec_status=0
  "$build/guard" status || exec_status=$?
  exit "$exec_status"
fi
"$build/guard" status
/usr/bin/sudo -v
[ "$(service_state /usr/bin/sudo -n)" = absent ] ||
  { echo 'Cannot confirm that the service is absent.' >&2; exit 1; }

/usr/bin/sudo /bin/mkdir -m 711 "$root"
if ! /usr/bin/sudo /usr/bin/install -o root -g wheel -m 755 "$build/guard" "$root/guard"; then
  /usr/bin/sudo /bin/rmdir "$root"
  exit 1
fi
trap 'echo "Installation incomplete. Run ./lid-guard.sh uninstall to recover." >&2; /bin/rm -f "$build/guard"; /bin/rmdir "$build"' EXIT
/usr/bin/sudo "$root/guard" publish "$uid" "$ac" "$battery" "$minimum"
/usr/bin/sudo /bin/launchctl bootstrap system "$plist"
attempt=0
while [ "$(service_state /usr/bin/sudo -n)" != running ]; do
  attempt=$((attempt + 1))
  [ "$attempt" -lt 10 ] || exit 1
  /bin/sleep 1
done
trap '/bin/rm -f "$build/guard"; /bin/rmdir "$build"' EXIT
echo "Installed $label for UID $uid. AC ${ac}s, battery ${battery}s, minimum ${minimum}%."
