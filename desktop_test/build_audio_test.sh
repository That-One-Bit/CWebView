#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
gcc -std=gnu11 -Wall -Wextra -I stubs -I ../sources/shared/sources \
  audio_test.c ../sources/shared/sources/core/cwv_audio.c \
  ../sources/shared/sources/core/cwv_cwa.c ../sources/shared/sources/core/cwv_wav.c \
  -o audio_test
./audio_test
echo "AUDIO TEST PASSED (CWA resource validation, WAV decode, manager controls)"
