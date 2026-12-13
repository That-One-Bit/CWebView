#!/usr/bin/env bash
# optimize_web.sh - ONE web-content optimization stage for every port
# (user direction, 2026-10-07 (83): "tighten the bond between
# compression, minification and optimization").
#
#   optimize_web <src-dir> <dest-dir> [label]
#
# Stages src -> dest through the full compacted pipeline, in order:
#   1. copy/minify  - tools/minify_web.py (HTML comments + CSS
#      whitespace removed; JS and binaries copied untouched); a
#      minification failure falls back to a verbatim copy, loudly, and
#      NEVER aborts the build
#   2. CWI packing  - tools/cwi_pack_stage.sh converts staged PNG/BMPs
#      in place (growth-guarded, idempotent, degrades gracefully)
#   3. a one-line savings report tying both steps together
#
# The readable webapp/ sources stay the single source of truth; only the
# STAGED copy is compacted.  Ports that previously staged verbatim
# (Wii U, Windows) now get the same minified + packed content as the
# console builds - identical bytes, same rules, everywhere.
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck disable=SC1091
source "$ROOT/tools/cwv_term.sh"

_tree_bytes() { find "$1" -type f -printf '%s\n' 2>/dev/null | awk '{s+=$1} END{print s+0}'; }

optimize_web() {
  local src="${1:-}" dest="${2:-}" label="${3:-opt}" before after pct
  [[ -d "$src" ]] || { cwv_err "${label}: no web content to stage (${src:-empty})"; return 1; }
  rm -rf "$dest"
  mkdir -p "$(dirname "$dest")"
  before=$(_tree_bytes "$src")
  # 1. minification (optimization, never correctness - degrade, not die)
  if ! python3 "$ROOT/tools/minify_web.py" "$src" "$dest" >/dev/null 2>&1; then
    if command -v python3 >/dev/null 2>&1; then
      cwv_warn "${label}: *** WEBAPP MINIFICATION FAILED (tools/minify_web.py) - shipping the UNMINIFIED webapp instead ***"
    else
      cwv_warn "${label}: python3 not found - staging the webapp verbatim (loads fine, just larger)"
    fi
    rm -rf "$dest"
    mkdir -p "$dest"
    cp -r "$src"/. "$dest"/
  fi
  # 2. CWI packing over the staged copy
  # shellcheck disable=SC1091
  source "$ROOT/tools/cwi_pack_stage.sh"
  cwi_pack_stage "$dest" "$label"
  # 2b. (87) Raw audio sources are packed with the profile for THIS port, so a
  # Wii build never ships 96 kHz material and a Windows build never throws away
  # precision. An existing .cwa next to the source always wins: it was packed
  # deliberately and is validated below, not rewritten.
  local cwa_profile
  case "$label" in
    wii)              cwa_profile=wii ;;
    vita)             cwa_profile=vita ;;
    wiiu)             cwa_profile=wiiu ;;
    win|windows|desktop) cwa_profile=windows ;;
    *)                cwa_profile=native ;;
  esac
  if [[ "${CWV_SKIP_AUDIO:-0}" == "1" ]]; then
    # (128) Audio conversion is the slowest stage of a build: every lossy source
    # goes through FFmpeg. --skip-audio stages the sources untouched, which is
    # what you want while iterating on anything that is not the audio itself.
    cwv_warn "${label}: --skip-audio set; audio sources staged unconverted"
  elif command -v python3 >/dev/null 2>&1; then
    # Packed audio is cached across builds, keyed by source path, size and mtime
    # plus the profile, so a rebuild only pays for assets that actually changed.
    local cache_dir="$ROOT/build/.cwa-cache/$cwa_profile"
    local sound target key cache_file
    mkdir -p "$cache_dir" 2>/dev/null || cache_dir=""
    while IFS= read -r -d '' sound; do
      target="${sound%.*}.cwa"
      if [[ -f "$target" ]]; then
        cwv_warn "${label}: keeping pre-packed $(basename "$target") (raw $(basename "$sound") left untouched)"
        continue
      fi
      key=""
      if [[ -n "$cache_dir" ]]; then
        key="$(python3 - "$sound" <<'CWV_CWA_KEY'
import hashlib, os, sys
path = os.path.abspath(sys.argv[1])
try:
    st = os.stat(path)
except OSError:
    raise SystemExit(0)
print(hashlib.sha1(("%s|%d|%d" % (path, st.st_size, int(st.st_mtime))).encode()).hexdigest()[:20])
CWV_CWA_KEY
)"
      fi
      cache_file="${cache_dir:+$cache_dir/}$key.cwa"
      if [[ -n "$key" && -f "$cache_file" ]]; then
        if cp "$cache_file" "$target" 2>/dev/null; then
          rm -f "$sound"
          cwv_ok "[cwa] reused cached $(basename "$target") (profile $cwa_profile)"
          continue
        fi
      fi
      if python3 "$ROOT/tools/cwa_pack.py" pack "$sound" "$target" --profile "$cwa_profile" >/dev/null; then
        [[ -n "$key" ]] && cp "$target" "$cache_file" 2>/dev/null || true
        rm -f "$sound"
        cwv_ok "[cwa] packed $(basename "$target") (profile $cwa_profile)"
      else
        cwv_warn "${label}: could not pack $(basename "$sound"); staging it as-is"
      fi
    done < <(find "$dest" -type f \( -iname '*.wav' -o -iname '*.mp3' -o -iname '*.ogg' \
              -o -iname '*.oga' -o -iname '*.opus' -o -iname '*.flac' -o -iname '*.m4a' \
              -o -iname '*.aac' \) -print0)
  fi

  # 3. CWA assets are already complete containers. Validate them after the
  # copy/minify/CWI stages, but never wrap them again or rewrite their bytes.
  local cwa_count=0 cwa_file
  while IFS= read -r -d '' cwa_file; do
    if ! command -v python3 >/dev/null 2>&1; then
      cwv_err "${label}: python3 is required to validate staged CWA audio: $cwa_file"
      return 1
    fi
    if ! python3 "$ROOT/tools/cwa_pack.py" validate "$cwa_file" >/dev/null; then
      cwv_err "${label}: invalid CWA audio asset: $cwa_file"
      return 1
    fi
    cwa_count=$((cwa_count + 1))
  done < <(find "$dest" -type f -iname '*.cwa' -print0)
  if [[ "$cwa_count" -gt 0 ]]; then
    cwv_ok "[cwa] validated $cwa_count pre-packed audio asset(s) (preserved without re-wrapping)"
  fi
  # 4. combined savings line
  after=$(_tree_bytes "$dest")
  if [[ "$before" -gt 0 ]]; then
    pct=$(awk "BEGIN{printf \"%.1f\", ($after-$before)*100/$before}")
    if [[ "$after" -lt "$before" ]]; then
      cwv_ok "[opt] web content compacted: $((before/1024)) KB -> $((after/1024)) KB ($pct%)"
    else
      cwv_ok "[opt] web content staged verbatim: $((before/1024)) KB (minified/CWI gains offset by packed fast-load payload)"
    fi
  fi
  return 0
}

# direct execution: optimize_web <src> <dest> [label]
if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
  optimize_web "${1:-}" "${2:-}" "${3:-opt}" || exit 1
fi
