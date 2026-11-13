#!/bin/bash
# CWA v2 MIME chunk, channel policy and platform quality profiles (87).
set -e
cd "$(dirname "$0")/.."
echo "[run] tools/test_cwa_profiles.py"
python3 tools/test_cwa_profiles.py
