/* css_media_unit.c - desktop unit test for CSS at-rule handling.
 *
 * (86) The stylesheet scanner is a flat brace walker, so `@media` preludes
 * used to be stored as "selectors" (inert) and the inner rules leaked into
 * the sheet one brace at a time. This test pins the corrected behavior:
 *   - @media (min-width) on a 960x544 viewport applies, max-width fails
 *   - comma lists are OR, `and` chains are AND, `print` fails
 *   - rem/em/px values resolve against the published viewport
 *   - @supports matches registered properties and understands `not`
 *   - @font-face / @keyframes / @import never become rules
 *   - rules AFTER an at-rule block still parse (no brace leakage)
 */
#include <stdio.h>
#include <string.h>

#define CWV_CSS_UNIT 1
#include <ctype.h>
#include <stdlib.h>
#include "../sources/shared/sources/web/css/cwv_css.c"

/* helpers the CSS file shares with core/cwv_backend.c.  The real build
 * links that translation unit; this unit compiles cwv_css.c standalone, so
 * it supplies the same semantics here (colours are not under test - the
 * parser never needs a real named-colour table for @media/@supports). */
int ci_eq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}
int ci_ncmp(const char *a, const char *b, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        unsigned char x = tolower((unsigned char)a[i]);
        unsigned char y = tolower((unsigned char)b[i]);
        if (x != y) return (int)x - (int)y;
        if (!x) return 0;
    }
    return 0;
}
unsigned parse_color(const char *s, unsigned fallback) {
    (void)s;
    return fallback;
}

/* the engine's trim(), copied from core/cwv_backend.c (the real build links
 * that translation unit; this unit compiles the CSS file standalone) */
void trim(char *s) {
    char *p = s;
    size_t n;
    if (!s) return;
    while (isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
}

static CwvRenderer g_r;

static void reset_rules(void) {
    memset(&g_r, 0, sizeof(g_r));
    g_r.rule_count = 0;
}

static int has_rule(const char *sel) {
    int i;
    for (i = 0; i < g_r.rule_count; i++)
        if (!strcmp(g_r.rules[i].selector, sel)) return 1;
    return 0;
}

static int failures = 0;
static void expect(int cond, const char *what) {
    if (cond) { printf("ok   %s\n", what); return; }
    printf("FAIL %s\n", what);
    failures++;
}

int main(void) {
    cwv_css_set_viewport(960.0f, 544.0f);

    /* --- width gates on the published viewport ------------------------- */
    reset_rules();
    parse_css(&g_r,
        "@media (min-width: 600px) { .a { color: red } .b { color: blue } }"
        "@media (max-width: 500px) { .c { color: green } }");
    expect(has_rule(".a") && has_rule(".b"), "min-width 600 on 960 viewport: both inner rules");
    expect(!has_rule(".c"), "max-width 500 on 960 viewport: inner rule dropped");

    /* --- comma OR, and-chain, media type ------------------------------- */
    reset_rules();
    parse_css(&g_r,
        "@media (min-width: 1200px), (max-width: 1000px) { .or1 { color: red } }"
        "@media (min-width: 700px) and (max-width: 1100px) { .and1 { color: red } }"
        "@media (min-width: 700px) and (max-width: 800px) { .and2 { color: red } }"
        "@media print { .print { color: red } }"
        "@media screen and (min-width: 300px) { .screen { color: red } }"
        "@media only screen and (max-width: 400px) { .only { color: red } }");
    expect(has_rule(".or1"), "comma list is OR");
    expect(has_rule(".and1"), "and-chain inside range matches");
    expect(!has_rule(".and2"), "and-chain outside range is dropped");
    expect(!has_rule(".print"), "print media type is dropped");
    expect(has_rule(".screen"), "screen media type applies");
    expect(!has_rule(".only"), "only screen + failing feature is dropped");

    /* --- height and orientation ---------------------------------------- */
    reset_rules();
    parse_css(&g_r,
        "@media (min-height: 500px) { .h1 { color: red } }"
        "@media (min-height: 600px) { .h2 { color: red } }"
        "@media (orientation: landscape) { .land { color: red } }"
        "@media (orientation: portrait) { .port { color: red } }");
    expect(has_rule(".h1") && !has_rule(".h2"), "height gates use the viewport height");
    expect(has_rule(".land") && !has_rule(".port"), "orientation resolves landscape for 960x544");

    /* --- em/rem values -------------------------------------------------- */
    reset_rules();
    parse_css(&g_r,
        "@media (min-width: 40em) { .em40 { color: red } }"
        "@media (min-width: 80em) { .em80 { color: red } }");
    expect(has_rule(".em40") && !has_rule(".em80"), "em values convert to px (40em = 640px)");

    /* --- @supports ------------------------------------------------------ */
    reset_rules();
    parse_css(&g_r,
        "@supports (display: block) { .sup-yes { color: red } }"
        "@supports (backdrop-filter: blur(4px)) { .sup-no { color: red } }"
        "@supports not (backdrop-filter: blur(4px)) { .sup-not { color: red } }");
    expect(has_rule(".sup-yes"), "@supports accepts a registered property");
    expect(!has_rule(".sup-no"), "@supports rejects an unregistered property");
    expect(has_rule(".sup-not"), "@supports not flips the result");

    /* --- skipped at-rules never become rules ---------------------------- */
    reset_rules();
    parse_css(&g_r,
        "@font-face { font-family: Icon; src: url(icon.woff2) }"
        "@keyframes spin { from { opacity: 0 } to { opacity: 1 } }"
        "@import url(extra.css);"
        "body { color: black }"
        "@media (max-width: 100px) { .hidden { color: red } }"
        ".after { color: blue }");
    expect(has_rule("body") && has_rule(".after"), "rules around at-rule blocks still parse");
    expect(!has_rule(".hidden"), "dropped media block leaks nothing");
    expect(g_r.rule_count == 2, "no at-rule became a rule");

    /* --- a second viewport re-evaluates -------------------------------- */
    reset_rules();
    cwv_css_set_viewport(400.0f, 300.0f);
    parse_css(&g_r,
        "@media (max-width: 500px) { .narrow { color: red } }"
        "@media (min-width: 600px) { .wide { color: red } }");
    expect(has_rule(".narrow") && !has_rule(".wide"), "narrow viewport flips the gates");

    if (failures) { printf("\n%d FAILURE(S)\n", failures); return 1; }
    printf("\nALL CSS MEDIA CASES PASSED\n");
    return 0;
}
