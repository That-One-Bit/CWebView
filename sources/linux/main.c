/* main.c - the Linux (X11) front end.
 *
 * Creates one window, hands its pixels to the shared host, and pumps input
 * and frames.  Everything the engine draws goes into cwv_linux_fb, which is
 * the XImage's data buffer, so presenting a frame is one XPutImage.
 *
 *   ./CWebView [--width N] [--height N] [--root DIR] [URL]
 *
 * The window size follows the manifest's viewport when one is passed; the
 * defaults match the mLIFF fixture so a first run shows something sensible.
 */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "core/cwv_host.h"
#include "core/cwv_renderer.h"
#include "core/cwv_forced_exit.h"
#include "core/cwv_log.h"
#include "core/cwv_gl.h"
#include "cwv_linux_internal.h"

unsigned char *cwv_linux_fb = NULL;
int cwv_linux_width = 0;
int cwv_linux_height = 0;
int cwv_linux_dirty = 1;

static Display *s_dpy;
static Window s_win;
static XImage *s_img;
static GC s_gc;
static Atom s_wm_delete;
static int s_running = 1;
static CwvHost *s_host;

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static void present(void) {
    if (!s_dpy || !s_img) return;
    XPutImage(s_dpy, s_win, s_gc, s_img, 0, 0, 0, 0,
              (unsigned)cwv_linux_width, (unsigned)cwv_linux_height);
    XFlush(s_dpy);
    cwv_linux_dirty = 0;
}

/* Console buttons the shared layer understands, mapped from a real keyboard.
 * Arrow keys drive the D-pad, so a page that listens for arrows (mLIFF) works
 * with no shim, and the face buttons sit where a controller would put them. */
static int console_button_for(KeySym ks) {
    switch (ks) {
        case XK_Up:     return CWV_CKEY_UP;
        case XK_Down:   return CWV_CKEY_DOWN;
        case XK_Left:   return CWV_CKEY_LEFT;
        case XK_Right:  return CWV_CKEY_RIGHT;
        case XK_Return: return CWV_CKEY_START;
        case XK_space:  return CWV_CKEY_A;
        case XK_BackSpace: return CWV_CKEY_B;
        case XK_x:      return CWV_CKEY_X;
        case XK_z:      return CWV_CKEY_Y;
        case XK_q:      return CWV_CKEY_L;
        case XK_e:      return CWV_CKEY_R;
        case XK_Tab:    return CWV_CKEY_SELECT;
        default:        return 0;
    }
}

static void handle_key(XKeyEvent *ev, int down) {
    KeySym ks = XLookupKeysym(ev, 0);
    int button = console_button_for(ks);
    if (!button || !s_host) return;
    /* The console key path raises keydown/keyup on window/document with the
     * browser key names a page expects. */
    cwv_host_console_key(s_host, button, down);
}

static const char *s_log_dir = ".";

int main(int argc, char **argv) {
    int width = 800, height = 600;
    const char *root = "web";
    const char *url = NULL;
    const char *display_name;
    int i, screen;
    int frames = 0, frame_limit = 0;
    const char *screenshot = NULL;
    XSetWindowAttributes attrs;
    long frame_ms = 16;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--width") && i + 1 < argc) width = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--height") && i + 1 < argc) height = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--root") && i + 1 < argc) root = argv[++i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frame_limit = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--screenshot") && i + 1 < argc) screenshot = argv[++i];
        else if (!strcmp(argv[i], "--help")) {
            printf("usage: %s [--width N] [--height N] [--root DIR]"
                   " [--frames N] [--screenshot out.ppm] [URL]\n", argv[0]);
            return 0;
        } else url = argv[i];
    }
    if (width < 160) width = 160;
    if (height < 120) height = 120;
    if (!url) url = "index.html";

    /* (125) Path handling, made explicit.
     *
     * The content root is whatever --root says, or <exe dir>/web like the other
     * ports.  It is resolved to an absolute path here, once: a relative root
     * used to be interpreted against the caller's working directory, so the same
     * build worked from one shell and failed from another, and a launcher that
     * changed directory broke the app entirely.
     *
     * The log goes next to the executable, not into the content directory.
     * Installed content is often read-only (and on a packaged build it is), and
     * writing CWV.log into it failed silently. */
    {
        static char exe_dir[700];
        static char root_abs[1024];
        static char log_dir[700];
        ssize_t n = readlink("/proc/self/exe", exe_dir, sizeof(exe_dir) - 1);
        if (n > 0) {
            char *slash;
            exe_dir[n] = '\0';
            slash = strrchr(exe_dir, '/');
            if (slash) *slash = '\0';
        } else {
            snprintf(exe_dir, sizeof(exe_dir), ".");
        }
        if (root && *root) {
            if (root[0] == '/') {
                if (realpath(root, root_abs) == NULL)
                    snprintf(root_abs, sizeof(root_abs), "%.900s", root);
            } else {
                /* A relative --root means relative to the executable, not to
                 * whatever directory the user happened to launch from.  This
                 * was the path bug: the same build worked from one shell and
                 * failed from another. */
                snprintf(root_abs, sizeof(root_abs), "%.600s/%.400s", exe_dir, root);
            }
        } else {
            snprintf(root_abs, sizeof(root_abs), "%.600s/web", exe_dir);
        }
        root = root_abs;
        snprintf(log_dir, sizeof(log_dir), "%s", exe_dir);
        s_log_dir = log_dir;
    }

    display_name = getenv("DISPLAY");
    s_dpy = XOpenDisplay(display_name);
    if (!s_dpy) {
        fprintf(stderr, "CWebView: cannot open X display (%s). "
                        "Set DISPLAY, or run under Xvfb for a headless test.\n",
                display_name ? display_name : "DISPLAY unset");
        return 1;
    }
    screen = DefaultScreen(s_dpy);

    cwv_linux_width = width;
    cwv_linux_height = height;
    cwv_linux_fb = (unsigned char *)calloc((size_t)width * (size_t)height, 4u);
    if (!cwv_linux_fb) { fprintf(stderr, "CWebView: out of memory\n"); return 1; }

    attrs.background_pixel = BlackPixel(s_dpy, screen);
    attrs.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask |
                       ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                       StructureNotifyMask | FocusChangeMask;
    s_win = XCreateWindow(s_dpy, RootWindow(s_dpy, screen), 0, 0,
                          (unsigned)width, (unsigned)height, 0,
                          CopyFromParent, InputOutput, CopyFromParent,
                          CWBackPixel | CWEventMask, &attrs);
    XStoreName(s_dpy, s_win, "CWebView");
    XSelectInput(s_dpy, s_win, attrs.event_mask);
    s_wm_delete = XInternAtom(s_dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(s_dpy, s_win, &s_wm_delete, 1);
    s_gc = XCreateGC(s_dpy, s_win, 0, NULL);

    s_img = XCreateImage(s_dpy, DefaultVisual(s_dpy, screen),
                         (unsigned)DefaultDepth(s_dpy, screen), ZPixmap, 0,
                         (char *)cwv_linux_fb, (unsigned)width, (unsigned)height,
                         32, 0);
    if (!s_img) {
        fprintf(stderr, "CWebView: XCreateImage failed\n");
        return 1;
    }
    XMapWindow(s_dpy, s_win);

    cwv_platform_set_app_root("file:///app0", root);
    /* Same file name and location convention as the Windows port: CWV.log
     * beside the app, so a bug report can just attach it. */
    if (cwv_log_open(s_log_dir) == 0) {
        cwv_log_write("--- CWebView for Linux boot ---");
        cwv_log_write("executable dir: %s", s_log_dir);
        cwv_log_write("app root: %s", root);
        cwv_log_write("viewport: %dx%d", width, height);
    } else {
        fprintf(stderr, "CWebView: cannot write CWV.log in %s (continuing)\n", root);
    }
    /* Desktop memory budget, not a page constant: a browser lets a page own
     * canvases far larger than the window (GameMaker composites its texture
     * pages into a 1024x2048 offscreen canvas before uploading them).  The
     * consoles keep the small default in cwv_css.c. */
    cwv_css_set_canvas_limit(4096, 4096);
    s_host = cwv_host_create(width, height);
    if (!s_host) { fprintf(stderr, "CWebView: host creation failed\n"); return 1; }
    if (cwv_host_load(s_host, url) != 0) {
        /* No exit button over the page: the way out of a page is the menu,
         * exactly as on the consoles.  Desktop users also have the window. */
        cwv_log_write("load failed: %s", url);
        cwv_log_write("app root: %s  url: %s", root, url);
        fprintf(stderr, "CWebView: could not load %s (see %s/CWV.log)\n",
                url, s_log_dir);
    } else {
        cwv_log_write("loaded: %s", url);
    }

    while (s_running) {
        long start = now_ms();
        while (XPending(s_dpy)) {
            XEvent ev;
            XNextEvent(s_dpy, &ev);
            switch (ev.type) {
                case Expose:
                    cwv_linux_dirty = 1;
                    break;
                case ConfigureNotify:
                    if (ev.xconfigure.width != cwv_linux_width ||
                        ev.xconfigure.height != cwv_linux_height) {
                        /* A resize keeps the engine's viewport: the window
                         * scales the image instead of reflowing the page. */
                        cwv_linux_dirty = 1;
                    }
                    break;
                case ClientMessage:
                    if ((Atom)ev.xclient.data.l[0] == s_wm_delete) s_running = 0;
                    break;
                case KeyPress:
                    handle_key(&ev.xkey, 1);
                    break;
                case KeyRelease:
                    /* Drop auto-repeat: X sends release/press pairs for a
                     * held key, and a page sees one keydown then one keyup. */
                    if (XPending(s_dpy)) {
                        XEvent next;
                        XPeekEvent(s_dpy, &next);
                        if (next.type == KeyPress &&
                            next.xkey.time == ev.xkey.time &&
                            next.xkey.keycode == ev.xkey.keycode) {
                            XNextEvent(s_dpy, &next);
                            break;
                        }
                    }
                    handle_key(&ev.xkey, 0);
                    break;
                case MotionNotify:
                    cwv_host_pointer_event(s_host, ev.xmotion.x, ev.xmotion.y, 0);
                    break;
                case ButtonPress:
                    if (ev.xbutton.button == Button4)
                        cwv_host_scroll_by(s_host, -48.0f);
                    else if (ev.xbutton.button == Button5)
                        cwv_host_scroll_by(s_host, 48.0f);
                    else
                        cwv_host_pointer_event(s_host, ev.xbutton.x, ev.xbutton.y, 1);
                    break;
                case ButtonRelease:
                    if (ev.xbutton.button != Button4 && ev.xbutton.button != Button5)
                        cwv_host_pointer_event(s_host, ev.xbutton.x, ev.xbutton.y, 0);
                    break;
                default:
                    break;
            }
        }

        cwv_host_update(s_host);
        cwv_host_draw(s_host);
        present();

        /* Headless capture: run N frames, write the framebuffer as a PPM and
         * exit.  This is how the port is verified under Xvfb, and it is the
         * cheapest way to see what the renderer produced on any machine. */
        frames++;
        if (frame_limit > 0 && frames >= frame_limit) {
            if (screenshot) {
                FILE *f = fopen(screenshot, "wb");
                if (f) {
                    int y, x;
                    fprintf(f, "P6\n%d %d\n255\n", cwv_linux_width, cwv_linux_height);
                    for (y = 0; y < cwv_linux_height; y++)
                        for (x = 0; x < cwv_linux_width; x++) {
                            uint32_t px = ((uint32_t *)cwv_linux_fb)[
                                (size_t)y * (size_t)cwv_linux_width + (size_t)x];
                            fputc((int)((px >> 16) & 0xFF), f);
                            fputc((int)((px >> 8) & 0xFF), f);
                            fputc((int)(px & 0xFF), f);
                        }
                    fclose(f);
                    fprintf(stderr, "CWebView: wrote %s after %d frames\n",
                            screenshot, frames);
                }
            }
            s_running = 0;
        }

        {
            long spent = now_ms() - start;
            if (spent < frame_ms) usleep((useconds_t)((frame_ms - spent) * 1000));
        }
    }

    cwv_log_write("webgl: %lu triangles, %lu pixels written",
                  cwv_gl_triangles_drawn(), cwv_gl_pixels_written());
    cwv_log_write("shutdown clean");
    cwv_host_destroy(s_host);
    XDestroyImage(s_img);   /* frees cwv_linux_fb (it is the image data) */
    XFreeGC(s_dpy, s_gc);
    XDestroyWindow(s_dpy, s_win);
    XCloseDisplay(s_dpy);
    return 0;
}
