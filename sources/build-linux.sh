#!/usr/bin/env bash
# build-linux.sh - build the CWebView desktop browser for Linux (X11).
#
#   ./sources/build-linux.sh [--debug] [--root DIR] [URL]
#
# The Linux port is a development target: it renders into a software
# framebuffer and pushes that to an X11 window, so it needs only libX11 and
# libpng.  Audio and network are stubbed for now (see sources/linux/).
#
# Headless verification, which is how this port is tested:
#   Xvfb :99 -screen 0 1024x768x24 &
#   DISPLAY=:99 build/linux/CWebView --root <web dir> \
#       --frames 300 --screenshot /tmp/frame.ppm file:///app0/index.html
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="$ROOT/build/linux"
BUILD_MODE="release"
URL_ARG=""

while [[ $# -gt 0 ]]; do
  case "$1" in
    --debug) BUILD_MODE="debug"; shift ;;
    --root)  shift; [[ $# -gt 0 ]] && shift ;;   # accepted for symmetry; run-time flag
    --help)
      echo "usage: $0 [--debug]"
      echo "run with: build/linux/CWebView --root <web dir> [--frames N --screenshot out.ppm] [URL]"
      exit 0 ;;
    *) URL_ARG="$1"; shift ;;
  esac
done

step() { printf '[%3d%%] %s\n' "$1" "$2"; }

step 0 "checking the Linux toolchain"
command -v gcc >/dev/null 2>&1 || { echo "gcc not found" >&2; exit 1; }
for hdr in /usr/include/X11/Xlib.h; do
  [[ -f "$hdr" ]] || { echo "Missing X11 development headers ($hdr)." >&2
    echo "Install libx11-dev (Debian/Ubuntu) or xorg-x11-devel (Fedora)." >&2; exit 1; }
done
[[ -f /usr/include/png.h ]] || { echo "Missing libpng development headers (/usr/include/png.h)." >&2
  echo "Install libpng-dev (Debian/Ubuntu) or libpng-devel (Fedora)." >&2; exit 1; }

step 10 "collecting the shared engine sources"
SHARED=$(grep -o 'sources/shared/sources/[a-z0-9_/]*\.c' "$ROOT/sources/build-windows.sh" | sort -u)
if [[ -z "$SHARED" ]]; then
  echo "Could not read the shared source list from sources/build-windows.sh" >&2
  exit 1
fi
COUNT=$(printf '%s\n' "$SHARED" | wc -l)

step 30 "preparing $OUT_DIR"
mkdir -p "$OUT_DIR"

OPT="-O2"
[[ "$BUILD_MODE" == "debug" ]] && OPT="-O0 -g"

step 45 "compiling $COUNT shared sources + the X11 seam (this takes a moment)"
# shellcheck disable=SC2086
gcc $OPT -o "$OUT_DIR/CWebView" \
  $SHARED \
  sources/shared/sources/core/cwv_bmp.c \
  sources/linux/cwv_platform.c \
  sources/linux/main.c \
  -I sources/linux -I sources/shared/sources \
  -I sources/shared/sources/web/js/runtime/duktape \
  -lpng -lX11 -lm || { echo "build failed" >&2; exit 1; }

step 90 "staging the web content path"
cat > "$OUT_DIR/run.sh" <<RUN
#!/usr/bin/env bash
# Convenience wrapper: run the Linux build against a web folder.
#   ./run.sh <web dir> [URL]
set -u
here="\$(cd "\$(dirname "\${BASH_SOURCE[0]}")" && pwd)"
root="\${1:-web}"; shift || true
exec "\$here/CWebView" --root "\$root" "\${1:-file:///app0/index.html}"
RUN
chmod +x "$OUT_DIR/run.sh"

step 100 "done: $OUT_DIR/CWebView"
echo
echo "Run it:      $OUT_DIR/run.sh <web dir>"
echo "Headless:    Xvfb :99 -screen 0 1024x768x24 &"
echo "             DISPLAY=:99 $OUT_DIR/CWebView --root <web dir> --frames 300 \\"
echo "                 --screenshot /tmp/frame.ppm file:///app0/index.html"
echo "Audio, network and the on-screen keyboard are stubbed on this port."
