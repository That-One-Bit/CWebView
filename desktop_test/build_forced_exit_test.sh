#!/usr/bin/env bash
# Gate: the forced exit button must exist on every build.
#
# It is the control of last resort: a hung page or a missing menu must never
# leave a user with no way out, and on Wii there is no OS-level quit.  This
# checks that it compiles clean and that its hit test actually answers.
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1
OUT=$(mktemp -d); trap 'rm -rf "$OUT"' EXIT

gcc -c -O1 -Wall -Wextra -Werror -I sources/shared/sources \
  -o "$OUT/forced_exit.o" sources/shared/sources/core/cwv_forced_exit.c || {
  echo "FAIL: cwv_forced_exit.c does not compile clean"; exit 1; }

cat > "$OUT/t.c" <<'CTEST'
#include <assert.h>
#include <stdio.h>
#include "core/cwv_forced_exit.h"

/* The platform seam, stubbed: this gate is about the button's own logic. */
static int g_text_drawn;
void cwv_draw_rectangle(float x, float y, float w, float h, unsigned c) {
    (void)x; (void)y; (void)w; (void)h; (void)c;
}
void cwv_pgf_draw_text(void *pgf, float x, float y, unsigned color,
                       float size, const char *utf8) {
    (void)pgf; (void)x; (void)y; (void)color; (void)size;
    if (utf8 && utf8[0]) g_text_drawn = 1;
}
void *cwv_pgf_load_default(void) { return (void *)1; }

int main(void) {
    int hit;

    /* disarmed: nothing draws, nothing hits */
    cwv_forced_exit_disarm();
    cwv_forced_exit_draw();
    assert(!cwv_forced_exit_armed());
    assert(cwv_forced_exit_pointer(345, 275, 1) == 0);
    assert(cwv_forced_exit_pointer(345, 275, 0) == 0);
    assert(cwv_forced_exit_activate() == 0);

    /* armed: the button sits bottom-right and activates on release over it */
    cwv_forced_exit_arm(400, 300);
    assert(cwv_forced_exit_armed());
    cwv_forced_exit_draw();
    assert(g_text_drawn);                    /* it has a visible label */

    assert(cwv_forced_exit_pointer(345, 275, 1) == 0);   /* press: no quit yet */
    hit = cwv_forced_exit_pointer(345, 275, 0);
    assert(hit == 1);                                     /* release: activate */

    /* a press that starts outside must not activate on release inside */
    assert(cwv_forced_exit_pointer(10, 10, 1) == 0);
    assert(cwv_forced_exit_pointer(345, 275, 0) == 0);

    /* and a press that drags off the button must not activate */
    assert(cwv_forced_exit_pointer(345, 275, 1) == 0);
    assert(cwv_forced_exit_pointer(5, 5, 0) == 0);

    printf("PASS: forced exit draws, hit-tests and activates\n");
    return 0;
}
CTEST
gcc -O1 -Wall -Wextra -I sources/shared/sources -o "$OUT/t" "$OUT/t.c" \
  "$OUT/forced_exit.o" || { echo "FAIL: test link"; exit 1; }
"$OUT/t" || exit 1
