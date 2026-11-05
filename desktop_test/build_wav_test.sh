#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
gcc -std=gnu11 -Wall -Wextra -Werror -I../sources/shared/sources \
    wav_test.c ../sources/shared/sources/core/cwv_wav.c -lm -o /tmp/cwv_wav_test
/tmp/cwv_wav_test
rm -f /tmp/cwv_wav_test
echo "WAV TEST PASSED (PCM decode and malformed-input rejection)"
