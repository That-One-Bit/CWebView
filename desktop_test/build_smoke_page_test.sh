#!/bin/bash
# Runs the device smoke page (test_pages/smoke_86_88.html) headless.
set -e
cd "$(dirname "$0")"
gcc -std=gnu11 -O1 -I stubs -I ../sources/shared/sources \
    -DCWV_APP_DATA_DIR='"CWV00001"' \
    smoke_page_test.c stub_impl.c \
    ../sources/shared/sources/core/cwv_backend.c \
    ../sources/shared/sources/core/cwv_audio.c \
    ../sources/shared/sources/core/cwv_cwa.c \
    ../sources/shared/sources/core/cwv_wav.c \
    cwv_platform_stub.c \
    ../sources/shared/sources/core/cwv_broken_image.c \
    ../sources/shared/sources/core/cwv_log.c \
    ../sources/shared/sources/core/cwv_gl.c \
    ../sources/shared/sources/web/css/cwv_css.c \
    ../sources/shared/sources/web/html/cwv_html.c \
    ../sources/shared/sources/web/js/runtime/cwv_js.c \
    ../sources/shared/sources/web/js/runtime/duktape/duktape.c \
    -o smoke_page_test -lm
./smoke_page_test
