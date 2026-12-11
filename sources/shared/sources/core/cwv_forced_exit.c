/* cwv_forced_exit.c - see the header.  Deliberately tiny: a rectangle, a
 * label, and a hit test.  It draws through the platform seam so it works on
 * every port without a menu system, and it never allocates. */
#include "cwv_forced_exit.h"

#include "cwv_platform.h"

#define CWV_EXIT_BTN_W 88
#define CWV_EXIT_BTN_H 28
#define CWV_EXIT_MARGIN 10

static int g_armed;
static int g_screen_w;
static int g_screen_h;
static int g_pressed;          /* press started on the button */
static int g_hover;

static void button_rect(int *x, int *y, int *w, int *h) {
    *w = CWV_EXIT_BTN_W;
    *h = CWV_EXIT_BTN_H;
    *x = g_screen_w - CWV_EXIT_BTN_W - CWV_EXIT_MARGIN;
    *y = g_screen_h - CWV_EXIT_BTN_H - CWV_EXIT_MARGIN;
    if (*x < 0) *x = 0;
    if (*y < 0) *y = 0;
}

void cwv_forced_exit_arm(int screen_width, int screen_height) {
    g_armed = 1;
    g_screen_w = screen_width;
    g_screen_h = screen_height;
}

void cwv_forced_exit_disarm(void) {
    g_armed = 0;
    g_pressed = 0;
    g_hover = 0;
}

int cwv_forced_exit_armed(void) { return g_armed; }

void cwv_forced_exit_draw(void) {
    int x, y, w, h;
    unsigned fill, border, text;
    if (!g_armed) return;
    button_rect(&x, &y, &w, &h);
    /* Opaque enough to stay readable over any page: this is the control of
     * last resort, so it must not depend on the page's colours. */
    fill   = RGBA8(g_hover ? 0xC8 : 0xB0, g_hover ? 0x3A : 0x30,
                   g_hover ? 0x3A : 0x30, 0xF0);
    border = RGBA8(0xFF, 0xFF, 0xFF, 0xC0);
    text   = RGBA8(0xFF, 0xFF, 0xFF, 0xFF);

    cwv_draw_rectangle((float)x, (float)y, (float)w, (float)h, border);
    cwv_draw_rectangle((float)(x + 1), (float)(y + 1),
                       (float)(w - 2), (float)(h - 2), fill);
    {
        /* Label centred with the shared 8x8 font, which every port has. */
        const char *label = "EXIT";
        int glyph_w = 8, adv = 8;
        int text_w = 4 * adv;
        int tx = x + (w - text_w) / 2;
        int ty = y + (h - glyph_w) / 2;
        cwv_pgf_draw_text(cwv_pgf_load_default(), (float)tx, (float)ty, text,
                          8.0f, label);
    }
}

int cwv_forced_exit_pointer(int x, int y, int down) {
    int bx, by, bw, bh;
    if (!g_armed) return 0;
    button_rect(&bx, &by, &bw, &bh);
    g_hover = (x >= bx && x < bx + bw && y >= by && y < by + bh);
    if (down) {
        g_pressed = g_hover;
        return 0;
    }
    {
        int hit = g_pressed && g_hover;
        g_pressed = 0;
        return hit;      /* release over the button activates it */
    }
}

int cwv_forced_exit_activate(void) {
    return g_armed ? 1 : 0;
}
