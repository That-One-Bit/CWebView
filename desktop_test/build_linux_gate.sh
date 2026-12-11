#!/usr/bin/env bash
# Gate: the Linux (X11) port must keep compiling.
#
# It is skipped, not failed, when the host lacks libX11 or libpng headers:
# the gate runs on machines that are not Linux desktops, and a missing
# development header there says nothing about the port.
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1

if [[ ! -f /usr/include/X11/Xlib.h || ! -f /usr/include/png.h ]]; then
  echo "SKIP: X11/libpng development headers not installed"
  exit 0
fi

OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT

# Compile the seam and the front end against the shared headers.  This is the
# part the port owns; the shared engine is covered by the other gates.
gcc -c -O1 -Wall -Wextra -Wno-unused-parameter -Werror \
  -I sources/linux -I sources/shared/sources \
  -o "$OUT/platform.o" sources/linux/cwv_platform.c || { echo "FAIL: cwv_platform.c"; exit 1; }
gcc -c -O1 -Wall -Wextra -Wno-unused-parameter -Werror \
  -I sources/linux -I sources/shared/sources \
  -o "$OUT/main.o" sources/linux/main.c || { echo "FAIL: main.c"; exit 1; }
echo "PASS: Linux port compiles clean (-Werror)"
