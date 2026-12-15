#!/bin/sh
set -eu
if [ ! -x /usr/bin/python3 ] || ! /usr/bin/xcrun --find clang >/dev/null 2>&1; then
  echo 'Install Apple Command Line Tools first (xcode-select --install).' >&2
  exit 1
fi
exec /usr/bin/python3 -I "$(dirname "$0")/install.py" "$@"
