#!/bin/sh
# Unit gate for the per-console app content root (cwv_platform.h).
# Links the real backend against the desktop stub platform - the same
# set check_reference.sh uses, plus the stub file-IO shim - and drives
# load/href behavior through both the default (Vita) root and a
# Wii-style package-folder root.
set -e
cd "$(dirname "$0")"
gcc -std=gnu11 -O1 -Wall -I stubs -I ../sources/shared/sources \
    -DCWV_APP_DATA_DIR='"CWV00001"' \
    approot_test.c stub_impl.c \
    ../sources/shared/sources/core/cwv_backend.c \
    ../sources/shared/sources/core/cwv_host.c \
    ../sources/shared/sources/web/typescript/cwv_ts_core.c \
    ../sources/shared/sources/web/js/modern/cwv_es2015_core.c \
    ../sources/shared/sources/web/js/modern/cwv_es2015_lib.c \
    ../sources/shared/sources/web/js/modern/cwv_es2016_lib.c \
    ../sources/shared/sources/web/js/modern/cwv_es2017_lib.c \
    ../sources/shared/sources/web/js/modern/cwv_es2018_lib.c \
    ../sources/shared/sources/web/js/modern/cwv_es2019_lib.c \
    ../sources/shared/sources/web/js/modern/cwv_es2020_lib.c \
    ../sources/shared/sources/web/js/modern/cwv_es2021_lib.c \
    ../sources/shared/sources/web/js/modern/cwv_es2022_lib.c \
    ../sources/shared/sources/web/js/modern/cwv_es2023_lib.c \
    ../sources/shared/sources/web/js/modern/cwv_es2024_lib.c \
    ../sources/shared/sources/web/js/modern/cwv_es_editions.c \
    cwv_platform_stub.c \
    ../sources/shared/sources/core/cwv_broken_image.c \
    ../sources/shared/sources/core/cwv_log.c \
    ../sources/shared/sources/core/cwv_gl.c \
    ../sources/shared/sources/web/css/cwv_css.c \
    ../sources/shared/sources/web/html/cwv_html.c \
    ../sources/shared/sources/core/cwv_audio.c \
    ../sources/shared/sources/core/cwv_cwa.c \
    ../sources/shared/sources/core/cwv_wav.c \
    ../sources/shared/sources/web/js/runtime/cwv_js.c \
    ../sources/shared/sources/web/js/runtime/duktape/duktape.c \
    -o approot_test -lm
./approot_test
