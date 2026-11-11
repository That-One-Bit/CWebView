#!/bin/bash
# Build + run the CSS at-rule unit (@media / @supports, 86).
# The CSS translation unit is compiled standalone against the renderer
# header; the three shared helpers it references are supplied locally.
set -e
cd "$(dirname "$0")"

echo "[build] css_media_unit"
gcc -std=c11 -Wall -Wextra -O2 -I../sources/shared/sources \
    css_media_unit.c -lm -o css_media_unit

echo "[run] css_media_unit"
./css_media_unit
