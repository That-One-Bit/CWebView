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
#include <time.h>
#include "core/cwv_renderer.h"

void stub_set_log(FILE *f);   /* desktop_test/stub_impl.c */

static double g_load_ms = 0.0, g_frame_ms = 0.0, g_upd_ms = 0.0, g_draw_ms = 0.0;
static int g_updates = 0, g_draws = 0;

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
    {
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        if (ops->load(&backend, "file:///liff/web/index.html") != 0) {
            puts("LIFF BOOT TEST: FAIL (page did not load)");
            return 1;
        }
        clock_gettime(CLOCK_MONOTONIC, &t1);
        g_load_ms = (t1.tv_sec - t0.tv_sec) * 1000.0 +
                    (t1.tv_nsec - t0.tv_nsec) / 1e6;
    }
    r = (CwvRenderer *)backend.userdata;

    /* A real frame loop is update() + draw().  The loader advances on timers
     * (js_tick lives in update), so drawing alone left it stalled. */
    {
        struct timespec t0, t1;
        int u = 0, d = 0;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (frames = 0; frames < 600; frames++) {
            struct timespec a, b, c;
            clock_gettime(CLOCK_MONOTONIC, &a);
            if (ops->update && ops->update(&backend) == 0) u++;
            clock_gettime(CLOCK_MONOTONIC, &b);
            if (ops->draw(&backend) == 0) d++;
            clock_gettime(CLOCK_MONOTONIC, &c);
            g_upd_ms += (b.tv_sec - a.tv_sec) * 1000.0 + (b.tv_nsec - a.tv_nsec) / 1e6;
            g_draw_ms += (c.tv_sec - b.tv_sec) * 1000.0 + (c.tv_nsec - b.tv_nsec) / 1e6;
        }
        clock_gettime(CLOCK_MONOTONIC, &t1);
        g_frame_ms = ((t1.tv_sec - t0.tv_sec) * 1000.0 +
                      (t1.tv_nsec - t0.tv_nsec) / 1e6) / 600.0;
        g_upd_ms /= 600.0;
        g_draw_ms /= 600.0;
        g_updates = u;
        g_draws = d;
    }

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
    printf("page load        : %.1f ms (parse + 3.4 MB script + asset decode)\n", g_load_ms);
    printf("frame (upd+draw) : %.2f ms  (%.0f fps equivalent)\n",
           g_frame_ms, g_frame_ms > 0.0 ? 1000.0 / g_frame_ms : 0.0);
    printf("  game (update)  : %.2f ms   renderer (draw): %.2f ms\n", g_upd_ms, g_draw_ms);
    printf("frames           : 600 update+draw (%d/%d ok)\n", g_updates, g_draws);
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
    {
        int i;
        printf("page nodes      : %d\n", r->node_count);
        for (i = 0; i < r->node_count && i < 12; i++)
            printf("  [%d] <%s>%s%s %.0fx%.0f\n", i, r->nodes[i].tag,
                   r->nodes[i].detached ? " (detached)" : "",
                   r->nodes[i].is_canvas ? " (canvas)" : "",
                   r->nodes[i].w, r->nodes[i].h);
    }
    printf("modkit booted   : %s\n", mod_loaded ? "yes" : "NO");
    printf("console LEFT    : %s\n", got_key ? "arrived as keyCode 37" : "DID NOT ARRIVE");
    printf("--- js console ---\n%s\n", console[0] ? console : "(clean)");

    /* Dump the first painted canvas as a PPM so the frame can be inspected. */
    {
        int i;
        for (i = 0; i < r->node_count; i++) {
            CwvNode *n = &r->nodes[i];
            FILE *f;
            if (!n->is_canvas || n->detached || !n->canvas_pixels) continue;
            f = fopen("/tmp/liff_canvas.ppm", "wb");
            if (!f) continue;
            fprintf(f, "P6\n%d %d\n255\n", n->canvas_width, n->canvas_height);
            {
                int px = n->canvas_width * n->canvas_height, k;
                for (k = 0; k < px; k++) {
                    unsigned char rgb[3];
                    rgb[0] = n->canvas_pixels[k * 4 + 0];
                    rgb[1] = n->canvas_pixels[k * 4 + 1];
                    rgb[2] = n->canvas_pixels[k * 4 + 2];
                    fwrite(rgb, 1, 3, f);
                }
            }
            fclose(f);
            printf("canvas dumped   : /tmp/liff_canvas.ppm (%dx%d)\n",
                   n->canvas_width, n->canvas_height);
            break;
        }
    }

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
