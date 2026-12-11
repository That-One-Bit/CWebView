#!/usr/bin/env bash
# build-linux.sh - build the CWebView desktop browser for Linux (X11).
#
#   ./sources/build-linux.sh [--debug] [-y] [--webapp DIR] [--arch LIST]
#
# Mirrors build-windows.sh: the manifest (webapp/package.jsonc, or legacy
# webapp/package.json) supplies the app name, version, webpage entry point,
# webapp directory, cwv-args and the architecture matrix, and the web content
# is staged into build/linux/web next to the binary so the runtime layout
# matches the other ports.
#
# The port renders into a software framebuffer and pushes it to an X11 window,
# so it needs libX11 and libpng and nothing else.  Audio, network and the
# on-screen keyboard are stubbed (see sources/linux/).
#
# Headless verification, which is how this port is tested:
#   Xvfb :99 -screen 0 1024x768x24 &
#   DISPLAY=:99 build/linux/CWebView --root build/linux/web \
#       --frames 300 --screenshot /tmp/frame.ppm file:///app0/index.html
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
# shellcheck disable=SC1091
source tools/cwv_term.sh
# shellcheck disable=SC1091
source tools/cwv_build_common.sh

BUILD_MODE="release"
ARCH_OVERRIDE=""
WEBAPP_OVERRIDE=""

while [[ $# -gt 0 ]]; do
  case "$1" in
    --debug) BUILD_MODE="debug"; shift ;;
    -y|--yes) shift ;;                       # this port never prompts
    --webapp) WEBAPP_OVERRIDE="${2:-}"; shift 2 ;;
    --arch|--architectures) ARCH_OVERRIDE="${2:-}"; shift 2 ;;
    --help|-h)
      sed -n '2,20p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0 ;;
    *) echo "Unknown argument: $1" >&2; exit 1 ;;
  esac
done

step() { printf '[%3d%%] %s\n' "$1" "$2"; }

step 0 "reading the manifest"
LINUX_PACKAGE_JSON=""
for candidate in webapp/package.jsonc webapp/package.json; do
  [[ -f "$candidate" ]] && { LINUX_PACKAGE_JSON="$candidate"; break; }
done
META_NAME=""; META_VERSION=""; META_WEBPAGE="index.html"
META_WEBAPP_DIR="webapp"; META_ARGS=""; META_ARCHS=""
if [[ -n "$LINUX_PACKAGE_JSON" ]] && command -v python3 >/dev/null 2>&1; then
  eval "$(python3 - "$LINUX_PACKAGE_JSON" <<'LINUX_META_PY'
import json, sys
try:
    with open(sys.argv[1], encoding="utf-8") as f:
        d = json.load(f)
except Exception:
    d = {}
def q(v):
    return "'" + str(v).replace("'", "'\\''") + "'"
print("META_NAME=%s" % q(d.get("name", "")))
print("META_VERSION=%s" % q(d.get("version", "")))
print("META_WEBPAGE=%s" % q(d.get("webpage", "index.html")))
print("META_WEBAPP_DIR=%s" % q(d.get("webappDirectory", "webapp")))
print("META_ARGS=%s" % q(d.get("cwv-args", "")))
archs = d.get("linuxArchitectures")
if archs is None and isinstance(d.get("linux"), dict):
    archs = d["linux"].get("architectures")
if isinstance(archs, list) and archs and all(isinstance(x, str) for x in archs):
    print("META_ARCHS=%s" % q(" ".join(archs)))
else:
    print("META_ARCHS=''")
LINUX_META_PY
)"
fi
[[ -n "$ARCH_OVERRIDE" ]] && META_ARCHS="$ARCH_OVERRIDE"

# The webapp directory resolves against the manifest's folder, like Windows.
LINUX_WEBAPP_DIR="$META_WEBAPP_DIR"
case "$LINUX_WEBAPP_DIR" in
  /*) : ;;
  *) LINUX_WEBAPP_DIR="$(dirname "${LINUX_PACKAGE_JSON:-webapp/package.json}")/$LINUX_WEBAPP_DIR" ;;
esac
[[ -n "$WEBAPP_OVERRIDE" ]] && LINUX_WEBAPP_DIR="$WEBAPP_OVERRIDE"
[[ -d "$LINUX_WEBAPP_DIR" ]] || { echo "webapp directory not found: $LINUX_WEBAPP_DIR" >&2; exit 1; }
LINUX_WEBAPP_DIR="$(cd "$LINUX_WEBAPP_DIR" && pwd -P)"
LINUX_WEBPAGE="$(cwv_resolve_webpage "$LINUX_WEBAPP_DIR" "$META_WEBPAGE")"
LINUX_PAGE_FILE="$(cwv_webpage_filepart "$LINUX_WEBPAGE")"
if [[ ! -f "$LINUX_WEBAPP_DIR/$LINUX_PAGE_FILE" ]]; then
  echo "webpage entry point not found: $LINUX_WEBAPP_DIR/$LINUX_PAGE_FILE" >&2
  exit 1
fi
cwv_field Name "${META_NAME:-<not set>}" 13 || true
cwv_field Version "${META_VERSION:-<not set>}" 13 || true
cwv_field Webpage "$LINUX_WEBPAGE" 13 || true
cwv_field Webapp "$LINUX_WEBAPP_DIR" 13 || true

step 10 "checking the Linux toolchain"
command -v gcc >/dev/null 2>&1 || { echo "gcc not found" >&2; exit 1; }
[[ -f /usr/include/X11/Xlib.h ]] || {
  echo "Missing X11 development headers (/usr/include/X11/Xlib.h)." >&2
  echo "  Debian/Ubuntu: sudo apt install libx11-dev libpng-dev" >&2
  echo "  Fedora:        sudo dnf install libX11-devel libpng-devel" >&2
  exit 1; }
[[ -f /usr/include/png.h ]] || {
  echo "Missing libpng development headers (/usr/include/png.h)." >&2
  echo "  Debian/Ubuntu: sudo apt install libpng-dev" >&2
  exit 1; }

step 25 "collecting the shared engine sources"
SHARED=$(grep -o 'sources/shared/sources/[a-z0-9_/]*\.c' sources/build-windows.sh | sort -u)
[[ -n "$SHARED" ]] || { echo "could not read the shared source list from sources/build-windows.sh" >&2; exit 1; }
COUNT=$(printf '%s\n' "$SHARED" | wc -l)

step 40 "staging web content into build/linux/web"
LINUX_OUT="$ROOT/build/linux"
mkdir -p "$LINUX_OUT/web"
# Clear the staged copy without rm -rf on a variable path.
find "$LINUX_OUT/web" -mindepth 1 -delete 2>/dev/null || true
cp -a "$LINUX_WEBAPP_DIR"/. "$LINUX_OUT/web"/
cwv_stage_cwv_args "$LINUX_OUT/web" "${LINUX_PACKAGE_JSON:-}" \
  "$LINUX_WEBAPP_DIR/package.jsonc" "$(dirname "$LINUX_WEBAPP_DIR")/package.jsonc" \
  "$LINUX_WEBAPP_DIR/package.json" "$(dirname "$LINUX_WEBAPP_DIR")/package.json"
cwv_stage_webpage "$LINUX_OUT/web" "$LINUX_WEBPAGE"
echo "prepared Linux content: $LINUX_OUT/web ($(find "$LINUX_OUT/web" -type f | wc -l) files)"

step 55 "selecting architectures"
HOST_ARCH="$(uname -m)"
case "$HOST_ARCH" in
  x86_64|amd64) HOST_ARCH="x64" ;;
  i?86) HOST_ARCH="x86" ;;
  aarch64|arm64) HOST_ARCH="arm64" ;;
  arm*) HOST_ARCH="arm32" ;;
esac
WANTED="$META_ARCHS"
[[ -n "$WANTED" ]] || WANTED="$HOST_ARCH"
BUILD_ARCHS=()
for arch in $WANTED; do
  case "${arch,,}" in
    amd64|x86_64|x64) a="x64" ;;
    i386|i686|x86) a="x86" ;;
    aarch64|arm64) a="arm64" ;;
    arm|armv7|arm32) a="arm32" ;;
    *) echo "Unsupported Linux architecture '${arch}' (use x64, x86, arm32, arm64)" >&2; exit 1 ;;
  esac
  if [[ "$a" == "$HOST_ARCH" ]]; then
    BUILD_ARCHS+=("$a")
  elif [[ "$a" == "x86" && "$HOST_ARCH" == "x64" ]] && \
       echo 'int main(void){return 0;}' | gcc -m32 -x c - -o /dev/null 2>/dev/null; then
    BUILD_ARCHS+=("$a")            # multilib present, -m32 works
  else
    echo "  skipping $a: this port builds natively (host is $HOST_ARCH)"
  fi
done
[[ ${#BUILD_ARCHS[@]} -gt 0 ]] || { echo "No buildable architecture selected" >&2; exit 1; }
echo "  building: ${BUILD_ARCHS[*]}"

OPT="-O2"
[[ "$BUILD_MODE" == "debug" ]] && OPT="-O0 -g"

step 70 "compiling $COUNT shared sources + the X11 seam"
BINARY=""
for arch in "${BUILD_ARCHS[@]}"; do
  ARCH_FLAGS=()
  OUT_BIN="$LINUX_OUT/CWebView"
  [[ ${#BUILD_ARCHS[@]} -gt 1 ]] && OUT_BIN="$LINUX_OUT/CWebView-$arch"
  [[ "$arch" == "x86" ]] && ARCH_FLAGS=(-m32)
  # shellcheck disable=SC2086
  gcc $OPT "${ARCH_FLAGS[@]}" -o "$OUT_BIN" \
    $SHARED \
    sources/shared/sources/core/cwv_bmp.c \
    sources/shared/sources/core/cwv_forced_exit.c \
    sources/linux/cwv_platform.c \
    sources/linux/main.c \
    -I sources/linux -I sources/shared/sources \
    -I sources/shared/sources/web/js/runtime/duktape \
    -DCWV_APP_NAME="\"${META_NAME:-CWebView}\"" \
    -DCWV_APP_VERSION="\"${META_VERSION:-0.0}\"" \
    -lpng -lX11 -lm || { echo "build failed for $arch" >&2; exit 1; }
  echo "  built $OUT_BIN ($arch)"
  BINARY="$OUT_BIN"
done

step 90 "writing the run wrapper"
cat > "$LINUX_OUT/run.sh" <<RUN
#!/usr/bin/env bash
# Convenience wrapper: run the Linux build against its staged content.
#   ./run.sh [URL] [extra CWebView args]
set -u
here="\$(cd "\$(dirname "\${BASH_SOURCE[0]}")" && pwd)"
exec "\$here/$(basename "$BINARY")" --root "\$here/web" "\${1:-file:///app0/$LINUX_PAGE_FILE}"
RUN
chmod +x "$LINUX_OUT/run.sh"

step 100 "done: $BINARY"
echo
echo "Run it:      $LINUX_OUT/run.sh"
echo "Headless:    Xvfb :99 -screen 0 1024x768x24 &"
echo "             DISPLAY=:99 $BINARY --root $LINUX_OUT/web --frames 300 \\"
echo "                 --screenshot /tmp/frame.ppm file:///app0/$LINUX_PAGE_FILE"
echo "Audio, network and the on-screen keyboard are stubbed on this port."
