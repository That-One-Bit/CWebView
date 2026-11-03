#!/usr/bin/env bash
# Shared build-time helpers used by every platform build.

# Resolve a manifest/CLI entry point to a web-root-relative file path.
# Accepts browser/device-style paths (app0:/web/index, file:///app0/web/index),
# ordinary web-relative paths, and extensionless routes.
cwv_resolve_webpage() {
  local webroot="$1" requested="$2"
  command -v python3 >/dev/null 2>&1 || {
    echo "cwv_resolve_webpage requires python3 to safely resolve URL-style entry points" >&2
    return 1
  }
  python3 - "$webroot" "$requested" <<'PY'
import os, sys
root, requested = sys.argv[1:3]
value = requested.strip().replace('\\', '/')
cut = min((value.find(mark) for mark in ('?', '#') if value.find(mark) >= 0), default=len(value))
base, suffix = value[:cut], value[cut:]
was_web_rooted = False
for prefix in ('file:///app0/', 'file://app0/', 'app0:/', 'app0:', 'file:///'):
    if base.startswith(prefix):
        base = base[len(prefix):]
        break
base = base.lstrip('/')
if base.startswith('web/'):
    was_web_rooted = True
    base = base[4:]
base = os.path.normpath(base).replace('\\', '/')
if base in ('', '.'):
    base = 'index.html'
root = os.path.realpath(root)

# Support both a webappDirectory that points directly at the web content
# and one that points at an app root containing a `web/` child.
paths = [base]
if was_web_rooted:
    paths.append('web/' + base)
elif not base.startswith('web/'):
    paths.append('web/' + base)
candidates = []
for path in paths:
    candidates.append(path)
    if not os.path.splitext(path.rsplit('/', 1)[-1])[1]:
        candidates.extend((path + '.html', path + '.htm',
                           path + '/index.html', path + '/index.htm'))
seen = set()
for candidate in candidates:
    if candidate in seen:
        continue
    seen.add(candidate)
    candidate_path = os.path.realpath(os.path.join(root, candidate))
    try:
        if os.path.commonpath((root, candidate_path)) != root:
            continue
    except ValueError:
        continue
    if os.path.isfile(candidate_path):
        print(candidate.replace('\\', '/') + suffix)
        raise SystemExit(0)
print(candidates[1] + suffix if len(candidates) > 1 else candidates[0] + suffix)
PY
}

# Read the root-level runtime switch string for build previews and diagnostics.
cwv_manifest_args() {
  local manifest="${1:-}"
  [[ -n "$manifest" && -f "$manifest" ]] || { printf '%s' '<none>'; return 0; }
  if command -v python3 >/dev/null 2>&1; then
    python3 - "$manifest" <<'PY'
import json, sys
try:
    with open(sys.argv[1], encoding='utf-8') as f:
        data = json.load(f)
    value = data.get('cwv-args', '') if isinstance(data, dict) else ''
    print(value.strip() if isinstance(value, str) and value.strip() else '<none>')
except Exception:
    print('<unreadable>')
PY
  else
    printf '%s' '<python3 unavailable>'
  fi
}

# Copy only the runtime cwv-args setting into the staged web package manifest.
# The source manifests remain untouched; existing staged package metadata is kept.
cwv_stage_cwv_args() {
  local dest="$1"; shift
  command -v python3 >/dev/null 2>&1 || return 0
  python3 - "$dest" "$@" <<'PY'
import json, os, sys, tempfile
stage, *candidates = sys.argv[1:]
selected = None
for path in candidates:
    if not path or not os.path.isfile(path):
        continue
    try:
        with open(path, encoding='utf-8') as f:
            data = json.load(f)
    except (OSError, ValueError):
        continue
    value = data.get('cwv-args') if isinstance(data, dict) else None
    if isinstance(value, str) and value.strip():
        selected = value.strip()
        break
if selected is None:
    # A valid existing web manifest is already sufficient; do not fabricate a key.
    print('[cwv-args] no runtime switches configured; optional features remain disabled')
    raise SystemExit(0)
os.makedirs(stage, exist_ok=True)
manifest = os.path.join(stage, 'package.jsonc')
legacy_manifest = os.path.join(stage, 'package.json')
if not os.path.isfile(manifest) and os.path.isfile(legacy_manifest):
    manifest = legacy_manifest
data = {}
if os.path.isfile(manifest):
    try:
        with open(manifest, encoding='utf-8') as f:
            loaded = json.load(f)
        if isinstance(loaded, dict):
            data = loaded
    except (OSError, ValueError):
        pass
if data.get('cwv-args') == selected:
    print(f'[cwv-args] staged runtime switches: {selected}')
    raise SystemExit(0)
data['cwv-args'] = selected
fd, temp = tempfile.mkstemp(prefix='.package-', suffix=os.path.splitext(manifest)[1], dir=stage)
try:
    with os.fdopen(fd, 'w', encoding='utf-8') as f:
        json.dump(data, f, indent=2, ensure_ascii=False)
        f.write('\n')
    os.replace(temp, manifest)
finally:
    if os.path.exists(temp):
        os.unlink(temp)
print(f'[cwv-args] staged runtime switches in {manifest}: {selected}')
PY
}

# Keep the runtime webpage field aligned with the build-time normalized path.
# Wii U reads webpage from web/package.jsonc (or legacy web/package.json), so a raw app0:/ URL must not
# survive into the packaged manifest after the entry point has been normalized.
cwv_stage_webpage() {
  local dest="$1" page="$2"
  command -v python3 >/dev/null 2>&1 || return 0
  python3 - "$dest" "$page" <<'CWV_PAGE_PY'
import json, os, sys, tempfile
dest, page = sys.argv[1:]
manifest = os.path.join(dest, 'package.jsonc')
if not os.path.isfile(manifest):
    manifest = os.path.join(dest, 'package.json')
if not os.path.isfile(manifest):
    raise SystemExit(0)
try:
    with open(manifest, encoding='utf-8') as f:
        data = json.load(f)
except (OSError, ValueError):
    raise SystemExit(0)
if not isinstance(data, dict) or data.get('webpage') == page:
    raise SystemExit(0)
data['webpage'] = page
fd, temp = tempfile.mkstemp(prefix='.package-', suffix=os.path.splitext(manifest)[1], dir=os.path.dirname(manifest))
try:
    with os.fdopen(fd, 'w', encoding='utf-8') as f:
        json.dump(data, f, indent=2, ensure_ascii=False)
        f.write('\n')
    os.replace(temp, manifest)
finally:
    if os.path.exists(temp):
        os.unlink(temp)
print(f'[webpage] staged normalized entry point in {manifest}: {page}')
CWV_PAGE_PY
}

# Return the physical filename portion of a normalized URL path.
cwv_webpage_filepart() {
  local path="$1"
  path="${path%%\?*}"
  path="${path%%\#*}"
  printf '%s' "$path"
}
