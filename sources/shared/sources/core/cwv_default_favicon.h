#ifndef CWV_DEFAULT_FAVICON_H
#define CWV_DEFAULT_FAVICON_H

/* Chrome-style default ("no favicon") page icon.
 *
 * Drawn whenever a page has no usable favicon: no <link rel="icon">, a link
 * that points at a missing/undecodable file, or a remote page.  Like Chrome
 * it is a gray globe for web (http/https) pages and a gray blank page with
 * a folded corner for everything else (local files, app pages).
 *
 * Header-only on purpose: it needs nothing but a filled-rectangle callback,
 * so the shared CWMenu UI (through CwvMenuPaint.fill_rect) and the Vita's
 * private menu (through vita2d) draw the identical icon without touching any
 * build file list.  The art is two 32x32 one-bit masks drawn as run-length
 * rectangles (a few dozen rects per frame).
 */

typedef void (*CwvFaviconRectFn)(float x, float y, float w, float h,
                                 unsigned abgr, void *ud);

#define CWV_DEFAULT_FAVICON_N 32

static const unsigned int CWV_FAVICON_MASK_GLOBE[CWV_DEFAULT_FAVICON_N] = {
    0x00000000u, 0x0003C000u, 0x003FFC00u, 0x00FFFF00u,
    0x01DDBB80u, 0x031998C0u, 0x06318C60u, 0x0C218430u,
    0x18618618u, 0x18418218u, 0x30C1830Cu, 0x3081810Cu,
    0x20818104u, 0x20818104u, 0x60818106u, 0x7FFFFFFEu,
    0x7FFFFFFEu, 0x60818106u, 0x20818104u, 0x20818104u,
    0x3081810Cu, 0x30C1830Cu, 0x18418218u, 0x18618618u,
    0x0C218430u, 0x06318C60u, 0x031998C0u, 0x01DDBB80u,
    0x00FFFF00u, 0x003FFC00u, 0x0003C000u, 0x00000000u,
};
static const unsigned int CWV_FAVICON_MASK_PAGE[CWV_DEFAULT_FAVICON_N] = {
    0x00000000u, 0x00000000u, 0x00000000u, 0x01FFC000u,
    0x01FFE000u, 0x0180F000u, 0x0180F800u, 0x0180DC00u,
    0x0180CE00u, 0x0180C700u, 0x0180FF80u, 0x0180FF80u,
    0x01800180u, 0x01800180u, 0x01800180u, 0x01800180u,
    0x01800180u, 0x01800180u, 0x01800180u, 0x01800180u,
    0x01800180u, 0x01800180u, 0x01800180u, 0x01800180u,
    0x01800180u, 0x01800180u, 0x01800180u, 0x01FFFF80u,
    0x01FFFF80u, 0x00000000u, 0x00000000u, 0x00000000u,
};

/* 1 when `url` is a web (http/https) page - Chrome's globe case. */
static inline int cwv_favicon_url_is_web(const char *url)
{
    if (!url) return 0;
    return (url[0]=='h'||url[0]=='H') && (url[1]=='t'||url[1]=='T') &&
           (url[2]=='t'||url[2]=='T') && (url[3]=='p'||url[3]=='P') &&
           (url[4]==':' || ((url[4]=='s'||url[4]=='S') && url[5]==':'));
}

/* Draw the default icon inside the size x size square at (x, y).  `web`
 * picks the globe, `dark` picks Chrome's dark-theme gray (#9AA0A6) over its
 * light-theme gray (#5F6368). */
static inline void cwv_default_favicon_draw(float x, float y, float size,
                                            int web, int dark,
                                            CwvFaviconRectFn rect, void *ud)
{
    const unsigned int *mask = web ? CWV_FAVICON_MASK_GLOBE
                                   : CWV_FAVICON_MASK_PAGE;
    unsigned color = dark ? 0xFFA6A09Au : 0xFF68635Fu;   /* ABGR */
    float cell = size / (float)CWV_DEFAULT_FAVICON_N;
    int row, col;
    if (!rect || size <= 0.0f) return;
    for (row = 0; row < CWV_DEFAULT_FAVICON_N; row++) {
        unsigned int bits = mask[row];
        col = 0;
        while (col < CWV_DEFAULT_FAVICON_N) {
            int start;
            if (!((bits >> (CWV_DEFAULT_FAVICON_N - 1 - col)) & 1u)) { col++; continue; }
            start = col;
            while (col < CWV_DEFAULT_FAVICON_N &&
                   ((bits >> (CWV_DEFAULT_FAVICON_N - 1 - col)) & 1u)) col++;
            rect(x + (float)start * cell, y + (float)row * cell,
                 (float)(col - start) * cell, cell, color, ud);
        }
    }
}

#endif
