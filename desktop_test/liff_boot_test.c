/* liff_boot_test.c - boots the mLIFF fixture headless and checks the input chain.
 *
 * Two questions this answers without a console or a display:
 *   1. Does the game page survive boot far enough to run its scripts?
 *   2. Does a console button reach the game's own window.onkeydown handler,
 *      through the ConsoleInput mod (engine 'cwkbutton' -> KeyboardEvent)?
 *
 * It loads experimental/liff-port/web/index.html with the real backend, draws a
 * few frames, installs a property handler the way the GameMaker runtime does,
 * dispatches a console LEFT press and looks for the keyCode in the console log.
 * The game's own errors are printed either way: they are the useful part of a
 * boot report.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/cwv_renderer.h"

void stub_set_log(FILE *f);   /* desktop_test/stub_impl.c */

int cwv_js_dispatch_console_key(CwvRenderer *r, int button, int down); /* cwv_js.c */

int main(void) {
    CwvBackend backend;
    const CwvBackendOps *ops = cwv_backend_default_ops();
    CwvRenderer *r;
    char console[16384];
    int frames, mod_loaded, got_key;

    stub_set_log(stdout);
    memset(&backend, 0, sizeof(backend));
    /* the site root is <app root>/web on every port, so the app root is
     * the fixture folder and the page lives under web/ */
    cwv_platform_set_app_root("file:///liff", "../experimental/liff-port");
    if (ops->initialize(&backend, 854, 480) != 0) {
        puts("LIFF BOOT TEST: FAIL (initialize)");
        return 1;
    }
    if (ops->load(&backend, "file:///liff/web/index.html") != 0) {
        puts("LIFF BOOT TEST: FAIL (page did not load)");
        return 1;
    }
    r = (CwvRenderer *)backend.userdata;

    /* a handful of frames: the runtime boots its loader on the first ones */
    for (frames = 0; frames < 120; frames++) ops->draw(&backend);  /* loader needs many frames */

    /* The console is a ring buffer: a loading screen pushes the modkit boot
     * lines out, so ask the object itself rather than scanning old log text. */
    js_eval(r, "console.log('MODKITPROBE:' + (typeof ModKit) + ':' +"
               " (window.ModKit && ModKit.list ? ModKit.list().length : -1));");
    console[0] = 0;
    js_console_dump(r, console, sizeof(console));
    mod_loaded = strstr(console, "MODKITPROBE:object:") != NULL;

    js_eval(r, "console.log('PROBE body=' + (typeof document.body) +"
               " ' style=' + (typeof document.body === 'object' && document.body ? typeof document.body.style : 'n/a') +"
               " ' nodes=' + (document.getElementsByTagName ? document.getElementsByTagName('body').length : 'noTagApi'));");
    /* Probe the chain the way the game receives input: a property handler.
     * The mod must turn the raw console event into a KeyboardEvent for it. */
    js_eval(r,
        "window.__liffProbe = -1;"
        "window.onkeydown = function (e) {"
        "  window.__liffProbe = e.keyCode || 0;"
        "  console.log('LIFFPROBE:' + window.__liffProbe);"
        "};");
    cwv_js_dispatch_console_key(r, 3 /* CWV_CKEY_LEFT */, 1);
    for (frames = 0; frames < 2; frames++) ops->draw(&backend);

    console[0] = 0;
    js_console_dump(r, console, sizeof(console));
    got_key = strstr(console, "LIFFPROBE:37") != NULL;

    printf("--- boot report ---\n");
    {
        int i, canvases = 0, painted = 0;
        for (i = 0; i < r->node_count; i++) {
            CwvNode *n = &r->nodes[i];
            if (!n->is_canvas || n->detached) continue;
            canvases++;
            if (n->canvas_pixels) {
                int px = n->canvas_width * n->canvas_height, k;
                for (k = 3; k < px * 4; k += 4) {
                    if (n->canvas_pixels[k]) { painted++; break; }
                }
            }
        }
        printf("game canvases   : %d (painted: %d)\n", canvases, painted);
    }
    printf("modkit booted   : %s\n", mod_loaded ? "yes" : "NO");
    printf("console LEFT    : %s\n", got_key ? "arrived as keyCode 37" : "DID NOT ARRIVE");
    printf("--- js console ---\n%s\n", console[0] ? console : "(clean)");

    if (!mod_loaded) {
        puts("LIFF BOOT TEST: FAIL (modkit never logged - the bundle did not run)");
        return 1;
    }
    if (!got_key) {
        puts("LIFF BOOT TEST: FAIL (console LEFT did not reach window.onkeydown)");
        return 1;
    }
    puts("LIFF BOOT TEST: PASS (page boots, console LEFT arrives as keyCode 37)");
    return 0;
}
