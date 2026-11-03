#!/usr/bin/env bash
# Static build audit: verifies the VPK build inputs resolve BEFORE the
# user runs build-vita.sh on a real VitaSDK machine.  The desktop cannot
# run the Vita toolchain, so this gate pins everything that can break a
# cross build: script syntax, every CMake-referenced source file, and
# the module export tables against the module sources.
set -uo pipefail
cd "$(dirname "$0")/.."
fail=0
ok()  { echo "ok: $1"; }
bad() { echo "FAIL: $1"; fail=1; }

for sc in build.sh sources/build-vita.sh sources/build-wii.sh sources/build-wiiu.sh sources/build-windows.sh tools/cwv_term.sh tools/cwv_build_common.sh; do
  bash -n "$sc" && ok "$sc syntax" || bad "$sc syntax"
done
# Every platform build uses the shared path/manifest helpers.
for sc in sources/build-vita.sh sources/build-wii.sh sources/build-wiiu.sh sources/build-windows.sh; do
  grep -q 'cwv_build_common.sh' "$sc" && ok "$sc uses shared build helpers" || bad "$sc does not source shared build helpers"
  grep -q 'cwv_stage_cwv_args' "$sc" && ok "$sc stages cwv-args" || bad "$sc does not stage cwv-args"
  grep -q 'cwv_manifest_args' "$sc" && ok "$sc displays cwv-args" || bad "$sc does not display cwv-args"
done
grep -q 'WIN_ARCHS="x86 x64 arm32 arm64"' sources/build-windows.sh && ok 'Windows defaults to all four supported architectures' || bad 'Windows architecture defaults are incomplete'
grep -q 'WIN_TMP="$ROOT/tmp"' sources/build-windows.sh && ok 'Windows web content has a shared tmp staging directory' || bad 'Windows shared tmp staging is missing'
grep -q 'WIN_ENTRY="web/\$WIN_WEBPAGE"' sources/build-windows.sh && ok 'Windows entry point is relative to staged web/' || bad 'Windows entry point is not rooted in staged web/'

# Extensionless and app0:-style webpage paths resolve to the packaged file.
helper_tmp="$(mktemp -d)"
mkdir -p "$helper_tmp/web/nested" "$helper_tmp/stage"
printf '<h1>home</h1>\n' > "$helper_tmp/web/index.html"
printf '<h1>nested</h1>\n' > "$helper_tmp/web/nested/index.html"
# shellcheck disable=SC1091
source tools/cwv_build_common.sh
resolved="$(cwv_resolve_webpage "$helper_tmp/web" 'app0:/web/index')"
[[ "$resolved" == 'index.html' ]] && ok 'app0:/web/index resolves to index.html' || bad "app0 path resolved to $resolved"
resolved="$(cwv_resolve_webpage "$helper_tmp/web" 'file:///app0/web/nested')"
[[ "$resolved" == 'nested/index.html' ]] && ok 'extensionless directory resolves to nested/index.html' || bad "nested path resolved to $resolved"
resolved="$(cwv_resolve_webpage "$helper_tmp" 'app0:/web/nested')"
[[ "$resolved" == 'web/nested/index.html' ]] && ok 'app0 path also resolves from an app root containing web/' || bad "nested app-root path resolved to $resolved"
physical="$(cwv_webpage_filepart 'nested/index.html?mode=1#top')"
[[ "$physical" == 'nested/index.html' ]] && ok 'query and fragment excluded from physical path checks' || bad "physical path resolved to $physical"
printf '{"name":"fixture"}\n' > "$helper_tmp/stage/package.json"
printf '{"cwv-args":"beta-enable-canvas"}\n' > "$helper_tmp/source-package.json"
cwv_stage_cwv_args "$helper_tmp/stage" "$helper_tmp/source-package.json"
grep -q '"cwv-args": "beta-enable-canvas"' "$helper_tmp/stage/package.json" && ok 'cwv-args copied into staged runtime manifest' || bad 'cwv-args was not copied into staged runtime manifest'
cwv_stage_webpage "$helper_tmp/stage" 'nested/index.html'
grep -q '"webpage": "nested/index.html"' "$helper_tmp/stage/package.json" && ok 'normalized webpage copied into runtime manifest' || bad 'normalized webpage was not copied into runtime manifest'
rm -rf "$helper_tmp"

# every build script must use the shared palette (80)
for sc in sources/build-vita.sh sources/build-wii.sh sources/build-wiiu.sh sources/build-windows.sh; do
  grep -q 'cwv_term.sh' "$sc" && ok "$sc uses tools/cwv_term.sh" || bad "$sc does not source tools/cwv_term.sh"
done

# every source file mentioned in the root CMakeLists must exist
while read -r f; do
  [[ -f "$f" ]] && ok "CMake source: $f" || bad "missing CMake source: $f"
done < <(grep -oE '(sources|tools)/[A-Za-z0-9_./-]+\.(c|h|in|cwm|xml|png|html)' CMakeLists.txt | sort -u)

# same for the module CMake files (paths are relative to the module dir)
for m in sources/vita/scroll_module; do
  while read -r f; do
    p="$m/$f"
    [[ -f "$p" ]] && ok "$p" || bad "missing module source: $p"
  done < <(grep -oE '(src|\.\./\.\./shared)/[A-Za-z0-9_./-]+\.[ch]' "$m/CMakeLists.txt" | sort -u)
done

# every exported NID in the remaining Vita module must name a function
# that exists in its compiled sources
for m in scroll_module; do
  d="sources/vita/$m"
  while read -r fn; do
    [[ -z "$fn" ]] && continue
    if grep -qE "\b$fn\b" "$d"/src/*.c "$d"/src/*.h 2>/dev/null; then
      ok "export $fn in $m"
    else
      bad "export $fn missing from $m sources"
    fi
  done < <(grep -oE '^[a-z_0-9]+:' "$d/exports.yml" | tr -d ':')
done

# the shared engine must not call a console SDK directly
leak=$(grep -rnE 'vita2d_|sceIo[A-Z]|sceIme[A-Z]|SceWChar16' \
        sources/shared/sources 2>/dev/null \
        | grep -v '^\S+: *\*' || true)
if [[ -z "$leak" ]]; then
  ok "shared engine free of console SDK calls"
else
  echo "$leak"; bad "console SDK call leaked into sources/shared"
fi

if [[ $fail -eq 0 ]]; then echo "PATHS CHECK PASSED"; else echo "PATHS CHECK FAILED"; exit 1; fi
