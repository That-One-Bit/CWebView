/* smoke_page_test.c - runs test_pages/smoke_86_88.html headless.
 *
 * The page is the artefact David takes to a console: it exercises the build
 * 86-88 behaviour (Canvas2D surface, fill rules, drawImage clamping, text
 * metrics + Latin-1, compositing, PNG export, @media) and writes a verdict
 * into #summary.  This runner loads it with the real backend, prints the
 * results block and fails the gate when the page reports a failure.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/cwv_renderer.h"

void stub_set_log(FILE *f);   /* desktop_test/stub_impl.c */

int main(void) {
    CwvBackend backend;
    const CwvBackendOps *ops = cwv_backend_default_ops();
    CwvRenderer *r;
    int i, summary = -1, log_node = -1, fails = 0;

    stub_set_log(stdout);
    memset(&backend, 0, sizeof(backend));
    cwv_platform_set_app_root("file:///smoke", "../test_pages");
    if (ops->initialize(&backend, 960, 544) != 0) return 1;
    if (ops->load(&backend, "file:///smoke/smoke_86_88.html") != 0) {
        puts("FAIL: smoke page did not load");
        return 1;
    }
    r = (CwvRenderer *)backend.userdata;
    ops->draw(&backend);

    /* textContent replaces children, so the verdict can live on a fresh
     * text node rather than on the element that carried the id: scan every
     * node's text instead of trusting one id. */
    {
        char all[8192];
        size_t used = 0;
        all[0] = 0;
        for (i = 0; i < r->node_count; i++) {
            size_t len = strlen(r->nodes[i].text);
            if (!len || used + len + 2 >= sizeof(all)) continue;
            memcpy(all + used, r->nodes[i].text, len); used += len;
            all[used++] = '\n'; all[used] = 0;
        }
        printf("--- smoke page text ---\n%s\n", all);
        if (strstr(all, "FAILURE")) fails = 1;
        if (!strstr(all, "CHECKS PASSED")) fails = 1;
    }
    if (fails) {
        char console[4096];
        js_console_dump(r, console, sizeof(console));
        printf("SMOKE PAGE TEST: FAIL\n%s\n", console);
        return 1;
    }
    puts("SMOKE PAGE TEST: PASS");
    return 0;
}
