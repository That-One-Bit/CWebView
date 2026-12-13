/* cwv_platform.c - the Linux (X11) implementation of the console seam.
 *
 * Software rendering into one XRGB8888 framebuffer, libpng for PNG, the
 * shared BMP and CWI decoders for those containers, and the shared 8x8 font
 * for all text.  No audio yet (stubbed like the Wii port), no on-screen
 * keyboard, no network: a page loads from disk and runs, which is what a
 * development target needs first.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <setjmp.h>
#include <sys/types.h>
#include <unistd.h>

#include <png.h>

#include "core/cwv_platform.h"
#include "core/cwv_bmp.h"
#include "core/cwv_cwi.h"
#include "core/cwv_font8x8.h"
#include "cwv_linux_internal.h"

/* ---- platform label -------------------------------------------------- */
/* The app root, storage folder and URL mapping are owned by the shared
 * backend (cwv_backend.c) so every port behaves the same; this layer only
 * names itself. */
const char *cwv_platform_name(void) { return "Linux"; }

/* ---- files ----------------------------------------------------------- */
int cwv_file_open_read(const char *path) {
    int fd;
    if (!path) return -1;
    fd = open(path, O_RDONLY);
    return fd;
}
void cwv_file_close(int fd) { if (fd >= 0) close(fd); }

int cwv_file_read(int fd, void *buf, int len) {
    ssize_t n;
    if (fd < 0 || !buf || len <= 0) return -1;
    n = read(fd, buf, (size_t)len);
    return (int)n;
}

long cwv_file_size(const char *path) {
    struct stat st;
    if (!path || stat(path, &st) != 0) return -1;
    return (long)st.st_size;
}

int cwv_file_mkdir(const char *path) {
    if (!path) return -1;
    if (mkdir(path, 0755) == 0) return 0;
    return (errno == EEXIST) ? 0 : -1;
}

int cwv_file_write_all(const char *path, const void *buf, size_t len) {
    FILE *f;
    size_t written;
    if (!path || (!buf && len)) return -1;
    f = fopen(path, "wb");
    if (!f) return -1;
    written = len ? fwrite(buf, 1, len, f) : 0;
    fclose(f);
    return written == len ? 0 : -1;
}

int cwv_file_append(const char *path, const void *buf, size_t len) {
    FILE *f;
    size_t written;
    if (!path || (!buf && len)) return -1;
    f = fopen(path, "ab");
    if (!f) return -1;
    written = len ? fwrite(buf, 1, len, f) : 0;
    fclose(f);
    return written == len ? 0 : -1;
}

int cwv_console_cache_dir(char *out, size_t out_cap) {
    if (!out || out_cap == 0) return -1;
    snprintf(out, out_cap, "%s/.cwebview-cache", cwv_platform_storage_dir());
    cwv_file_mkdir(out);
    return 0;
}

/* ---- framebuffer helpers --------------------------------------------- */
/* The engine packs colours as (a<<24|b<<16|g<<8|r); the framebuffer is
 * 0x00RRGGBB, so drawing converts once per call. */
static inline uint32_t fb_from_color(unsigned c) {
    return ((c & 0xFFu) << 16) | (c & 0xFF00u) | ((c >> 16) & 0xFFu);
}

static int g_clip_x0, g_clip_y0, g_clip_x1, g_clip_y1;
static int g_clip_active;

static void clip_reset(void) {
    g_clip_x0 = 0; g_clip_y0 = 0;
    g_clip_x1 = cwv_linux_width; g_clip_y1 = cwv_linux_height;
    g_clip_active = 0;
}

void cwv_linux_mark_dirty(void) { cwv_linux_dirty = 1; }

static inline void put_px(int x, int y, uint32_t rgb) {
    if (x < g_clip_x0 || x >= g_clip_x1 || y < g_clip_y0 || y >= g_clip_y1) return;
    if (x < 0 || y < 0 || x >= cwv_linux_width || y >= cwv_linux_height) return;
    ((uint32_t *)cwv_linux_fb)[(size_t)y * (size_t)cwv_linux_width + (size_t)x] = rgb;
}

static inline void blend_px(int x, int y, uint32_t rgb, unsigned alpha) {
    uint32_t *row;
    uint32_t dst;
    unsigned r, g, b;
    if (alpha == 0) return;
    if (x < g_clip_x0 || x >= g_clip_x1 || y < g_clip_y0 || y >= g_clip_y1) return;
    if (x < 0 || y < 0 || x >= cwv_linux_width || y >= cwv_linux_height) return;
    row = (uint32_t *)cwv_linux_fb + (size_t)y * (size_t)cwv_linux_width + (size_t)x;
    if (alpha >= 255) { *row = rgb; return; }
    dst = *row;
    r = (((rgb >> 16) & 0xFF) * alpha + ((dst >> 16) & 0xFF) * (255 - alpha)) / 255;
    g = (((rgb >> 8) & 0xFF) * alpha + ((dst >> 8) & 0xFF) * (255 - alpha)) / 255;
    b = ((rgb & 0xFF) * alpha + (dst & 0xFF) * (255 - alpha)) / 255;
    *row = (r << 16) | (g << 8) | b;
}

/* ---- textures -------------------------------------------------------- */
typedef struct LinuxTex {
    int width, height;
    int filter;
    unsigned char *rgba;      /* top-down RGBA8 */
} LinuxTex;

static void *tex_from_rgba(const unsigned char *rgba, int w, int h) {
    LinuxTex *t;
    if (!rgba || w <= 0 || h <= 0) return NULL;
    t = (LinuxTex *)calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->rgba = (unsigned char *)malloc((size_t)w * (size_t)h * 4u);
    if (!t->rgba) { free(t); return NULL; }
    memcpy(t->rgba, rgba, (size_t)w * (size_t)h * 4u);
    t->width = w;
    t->height = h;
    return t;
}

/* libpng through a memory read function, so file and buffer share one path. */
typedef struct PngMem { const unsigned char *data; size_t size, offset; } PngMem;

static void png_mem_read(png_structp png, png_bytep out, png_size_t len) {
    PngMem *m = (PngMem *)png_get_io_ptr(png);
    if (!m || m->offset + len > m->size) png_error(png, "truncated PNG");
    memcpy(out, m->data + m->offset, len);
    m->offset += len;
}

static void *tex_from_png(const unsigned char *data, unsigned long len) {
    png_structp png;
    png_infop info;
    PngMem mem;
    unsigned char *rgba = NULL, **rows = NULL;
    unsigned long y;
    int w, h, depth, ctype;

    if (!data || len < 8) return NULL;
    png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png) return NULL;
    info = png_create_info_struct(png);
    if (!info) { png_destroy_read_struct(&png, NULL, NULL); return NULL; }
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, NULL);
        free(rgba);
        free(rows);
        return NULL;
    }
    mem.data = data; mem.size = (size_t)len; mem.offset = 0;
    png_set_read_fn(png, &mem, png_mem_read);
    png_read_info(png, info);
    w = (int)png_get_image_width(png, info);
    h = (int)png_get_image_height(png, info);
    depth = png_get_bit_depth(png, info);
    ctype = png_get_color_type(png, info);
    if (w <= 0 || h <= 0) { png_destroy_read_struct(&png, &info, NULL); return NULL; }
    if (ctype == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (ctype == PNG_COLOR_TYPE_GRAY && depth < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (depth == 16) png_set_strip_16(png);
    if (ctype == PNG_COLOR_TYPE_GRAY || ctype == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);
    if (!(ctype & PNG_COLOR_MASK_ALPHA) &&
        !png_get_valid(png, info, PNG_INFO_tRNS))
        png_set_add_alpha(png, 0xFF, PNG_FILLER_AFTER);
    png_read_update_info(png, info);
    rgba = (unsigned char *)malloc((size_t)w * (size_t)h * 4u);
    rows = (unsigned char **)malloc(sizeof(unsigned char *) * (size_t)h);
    if (!rgba || !rows) { free(rgba); free(rows); png_destroy_read_struct(&png, &info, NULL); return NULL; }
    for (y = 0; y < (unsigned long)h; y++) rows[y] = rgba + (size_t)y * (size_t)w * 4u;
    png_read_image(png, rows);
    png_read_end(png, NULL);
    png_destroy_read_struct(&png, &info, NULL);
    free(rows);
    {
        void *tex = tex_from_rgba(rgba, w, h);
        free(rgba);
        return tex;
    }
}

void *cwv_tex_load_png_buffer(const void *buf, unsigned long len) {
    return tex_from_png((const unsigned char *)buf, len);
}

void *cwv_tex_load_png_file(const char *path) {
    FILE *f;
    long size;
    unsigned char *data;
    void *tex;
    if (!path) return NULL;
    f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    size = ftell(f);
    if (size <= 0) { fclose(f); return NULL; }
    rewind(f);
    data = (unsigned char *)malloc((size_t)size);
    if (!data) { fclose(f); return NULL; }
    if (fread(data, 1, (size_t)size, f) != (size_t)size) { free(data); fclose(f); return NULL; }
    fclose(f);
    tex = tex_from_png(data, (unsigned long)size);
    free(data);
    return tex;
}

void *cwv_tex_load_bmp_buffer(const void *buf, unsigned long len) {
    unsigned char *rgba = NULL;
    int w = 0, h = 0;
    void *tex;
    if (cwv_bmp_decode((const unsigned char *)buf, (size_t)len, &rgba, &w, &h) != 0)
        return NULL;
    tex = tex_from_rgba(rgba, w, h);
    free(rgba);
    return tex;
}

void *cwv_tex_load_cwi_buffer(const void *buf, unsigned long len) {
    unsigned char *rgba = NULL;
    int w = 0, h = 0;
    void *tex;
    if (cwv_cwi_decode((const unsigned char *)buf, (size_t)len, &rgba, &w, &h) != 0)
        return NULL;
    tex = tex_from_rgba(rgba, w, h);
    free(rgba);
    return tex;
}

void *cwv_tex_load_jpeg_buffer(void *buf, unsigned long len) { (void)buf; (void)len; return NULL; }
void *cwv_tex_load_jpeg_file(const char *path) { (void)path; return NULL; }

void *cwv_tex_load_rgba_buffer(const unsigned char *rgba, int width, int height) {
    return tex_from_rgba(rgba, width, height);
}

/* Seam convention (cwv_platform.h, and every other port): 1 = success,
 * 0 = failure.  This port used to return 0/-1 here, which is inverted for
 * every caller - `if (!cwv_tex_read_rgba_buffer(...))` read a successful
 * copy as a failure, so a canvas drawImage from an <img> and the WebGL
 * texImage2D DOM form both silently produced nothing on Linux. */
int cwv_tex_update_rgba_buffer(void *tex, const unsigned char *rgba, int width, int height) {
    LinuxTex *t = (LinuxTex *)tex;
    if (!t || !t->rgba || !rgba || width <= 0 || height <= 0) return 0;
    if (t->width != width || t->height != height) return 0;
    memcpy(t->rgba, rgba, (size_t)width * (size_t)height * 4u);
    return 1;
}

int cwv_tex_read_rgba_buffer(void *tex, unsigned char *rgba, int width, int height) {
    LinuxTex *t = (LinuxTex *)tex;
    if (!t || !t->rgba || !rgba || width <= 0 || height <= 0) return 0;
    if (t->width != width || t->height != height) return 0;
    memcpy(rgba, t->rgba, (size_t)width * (size_t)height * 4u);
    return 1;
}

int cwv_tex_width(void *tex) { return tex ? ((LinuxTex *)tex)->width : 0; }
int cwv_tex_height(void *tex) { return tex ? ((LinuxTex *)tex)->height : 0; }
void cwv_tex_set_filter(void *tex, int min_filter, int mag_filter) {
    LinuxTex *t = (LinuxTex *)tex;
    (void)min_filter;
    if (t) t->filter = mag_filter;
}
void cwv_tex_free(void *tex) {
    LinuxTex *t = (LinuxTex *)tex;
    if (!t) return;
    free(t->rgba);
    free(t);
}

/* ---- fonts ----------------------------------------------------------- */
/* One handle value is enough: every font draws with the shared 8x8 bitmap,
 * scaled to the requested size.  TTF support needs freetype, which this port
 * deliberately does not require yet. */
static int g_pgf_token;
static int g_font_token;

void *cwv_pgf_load_default(void) { return &g_pgf_token; }
void *cwv_font_load_file(const char *path) { (void)path; return &g_font_token; }
void  cwv_pgf_free(void *pgf) { (void)pgf; }
void  cwv_font_free(void *font) { (void)font; }

static int text_advance(float size) {
    int adv = (int)(size * 0.5f + 0.5f);
    return adv > 0 ? adv : 1;
}

int cwv_pgf_text_width(void *pgf, float size, const char *utf8) {
    int n = 0;
    const char *s = utf8;
    (void)pgf;
    if (!s) return 0;
    while (*s) { cwv_utf8_next(&s); n++; }
    return n * text_advance(size);
}

int cwv_font_text_width(void *font, unsigned size, const char *utf8) {
    return cwv_pgf_text_width(font, (float)size, utf8);
}

/* Draw one code point at (x, y) top-left, scaled from the 8x8 cell. */
static void draw_glyph(unsigned cp, int x, int y, int cell, uint32_t rgb) {
    const unsigned char *rows = cwv_font_glyph(cp);
    int gy, gx;
    if (!rows) return;
    for (gy = 0; gy < 8; gy++) {
        unsigned bits = rows[gy];
        if (!bits) continue;
        for (gx = 0; gx < 8; gx++) {
            int px, py;
            if (!(bits & (0x80u >> gx))) continue;
            /* scale the 8x8 cell up to `cell` pixels */
            for (py = 0; py < cell / 8 + 1; py++)
                for (px = 0; px < cell / 8 + 1; px++)
                    put_px(x + gx * cell / 8 + px, y + gy * cell / 8 + py, rgb);
        }
    }
}

static int draw_text_common(float x, float y, unsigned color, float size,
                            const char *utf8) {
    int cell = (int)(size + 0.5f);
    int cx = (int)x, cy = (int)y;
    const char *s = utf8;
    uint32_t rgb = fb_from_color(color);
    if (!s) return 0;
    if (cell < 8) cell = 8;
    while (*s) {
        unsigned cp = cwv_utf8_next(&s);
        draw_glyph(cp, cx, cy, cell, rgb);
        cx += text_advance(size);
    }
    cwv_linux_mark_dirty();
    return 0;
}

int cwv_pgf_draw_text(void *pgf, float x, float y, unsigned color,
                      float size, const char *utf8) {
    (void)pgf;
    return draw_text_common(x, y, color, size, utf8);
}

int cwv_font_draw_text(void *font, float x, float y, unsigned color,
                       unsigned size, const char *utf8) {
    (void)font;
    return draw_text_common(x, y, color, (float)size, utf8);
}

/* ---- primitives ------------------------------------------------------ */
void cwv_clear_screen(void) {
    if (!cwv_linux_fb) return;
    memset(cwv_linux_fb, 0, (size_t)cwv_linux_width * (size_t)cwv_linux_height * 4u);
    clip_reset();
    cwv_linux_mark_dirty();
}

void cwv_set_clip(float x, float y, float w, float h) {
    int x0 = (int)x, y0 = (int)y;
    int x1 = (int)(x + w), y1 = (int)(y + h);
    g_clip_x0 = x0 < 0 ? 0 : x0;
    g_clip_y0 = y0 < 0 ? 0 : y0;
    g_clip_x1 = x1 > cwv_linux_width ? cwv_linux_width : x1;
    g_clip_y1 = y1 > cwv_linux_height ? cwv_linux_height : y1;
    g_clip_active = 1;
}

void cwv_clip_disable(void) { clip_reset(); }

void cwv_draw_rectangle(float x, float y, float w, float h, unsigned color) {
    int x0 = (int)x, y0 = (int)y;
    int x1 = (int)(x + w + 0.5f), y1 = (int)(y + h + 0.5f);
    uint32_t rgb = fb_from_color(color);
    unsigned alpha = (color >> 24) & 0xFFu;
    int py, px;
    if (!cwv_linux_fb || x1 <= x0 || y1 <= y0) return;
    for (py = y0; py < y1; py++)
        for (px = x0; px < x1; px++)
            blend_px(px, py, rgb, alpha);
    cwv_linux_mark_dirty();
}

void cwv_draw_fill_circle(float cx, float cy, float radius, unsigned color) {
    int x0 = (int)(cx - radius), x1 = (int)(cx + radius + 1.0f);
    int y0 = (int)(cy - radius), y1 = (int)(cy + radius + 1.0f);
    uint32_t rgb = fb_from_color(color);
    unsigned alpha = (color >> 24) & 0xFFu;
    float r2 = radius * radius;
    int py, px;
    if (!cwv_linux_fb || radius <= 0.0f) return;
    for (py = y0; py < y1; py++) {
        float dy = (float)py + 0.5f - cy;
        for (px = x0; px < x1; px++) {
            float dx = (float)px + 0.5f - cx;
            if (dx * dx + dy * dy <= r2) blend_px(px, py, rgb, alpha);
        }
    }
    cwv_linux_mark_dirty();
}

/* Nearest-neighbour sample of the source, alpha-blended.  sx/sy are the
 * source scale factors (destination pixels per source pixel). */
static void blit_tex(LinuxTex *t, float dx, float dy, float tw, float th,
                     float tx, float ty, float xs, float ys) {
    int x0 = (int)dx, y0 = (int)dy;
    int dw = (int)(tw * xs + 0.5f), dh = (int)(th * ys + 0.5f);
    int px, py;
    if (!t || !cwv_linux_fb || dw <= 0 || dh <= 0) return;
    for (py = 0; py < dh; py++) {
        float sy = ty + ((float)py + 0.5f) / ys;
        int srow = (int)sy;
        if (srow < 0 || srow >= t->height) continue;
        for (px = 0; px < dw; px++) {
            float sx = tx + ((float)px + 0.5f) / xs;
            int scol = (int)sx;
            const unsigned char *p;
            if (scol < 0 || scol >= t->width) continue;
            p = t->rgba + ((size_t)srow * (size_t)t->width + (size_t)scol) * 4u;
            if (p[3] == 0) continue;
            blend_px(x0 + px, y0 + py,
                     ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2], p[3]);
        }
    }
    cwv_linux_mark_dirty();
}

void cwv_draw_texture(void *tex, float x, float y) {
    LinuxTex *t = (LinuxTex *)tex;
    if (!t) return;
    blit_tex(t, x, y, (float)t->width, (float)t->height, 0.0f, 0.0f, 1.0f, 1.0f);
}

void cwv_draw_texture_scale(void *tex, float x, float y, float xs, float ys) {
    LinuxTex *t = (LinuxTex *)tex;
    if (!t) return;
    blit_tex(t, x, y, (float)t->width, (float)t->height, 0.0f, 0.0f, xs, ys);
}

void cwv_draw_texture_part(void *tex, float x, float y,
                           float tx, float ty, float tw, float th) {
    blit_tex((LinuxTex *)tex, x, y, tw, th, tx, ty, 1.0f, 1.0f);
}

void cwv_draw_texture_part_scale(void *tex, float x, float y,
                                 float tx, float ty, float tw, float th,
                                 float xs, float ys) {
    blit_tex((LinuxTex *)tex, x, y, tw, th, tx, ty, xs, ys);
}

void cwv_draw_texture_scale_rot(void *tex, float x, float y,
                                float xs, float ys, float degrees) {
    /* Rotation is the pointer cursor only; a plain scaled draw keeps the
     * cursor visible and honest about what this port supports. */
    LinuxTex *t = (LinuxTex *)tex;
    if (!t) return;
    cwv_draw_texture_scale(tex, x - (float)t->width * xs * 0.5f,
                           y - (float)t->height * ys * 0.5f, xs, ys);
}

/* ---- on-screen keyboard --------------------------------------------- */
int cwv_ime_open(const cwv_utf16 *title, const cwv_utf16 *initial,
                 int password, int multiline,
                 cwv_utf16 *buffer, int buffer_len) {
    (void)title; (void)initial; (void)password; (void)multiline;
    (void)buffer; (void)buffer_len;
    return -1;   /* the desktop has a real keyboard */
}

int cwv_ime_poll(cwv_utf16 *buffer, int buffer_len) {
    (void)buffer; (void)buffer_len;
    return 2;
}

/* ---- console services ------------------------------------------------ */
void cwv_console_init(void) {}
void cwv_console_shutdown(void) {}

int cwv_console_open_browser(const char *url) { (void)url; return -1; }
int cwv_console_fetch(const char *url, char *body, size_t cap) {
    (void)url; (void)body; (void)cap;
    return -1;   /* no network in phase one; pages load from disk */
}
int cwv_console_fetch_bin(const char *url, unsigned char *buf, size_t cap,
                          size_t *out_len) {
    (void)url; (void)buf; (void)cap;
    if (out_len) *out_len = 0;
    return -1;
}

/* ---- audio ----------------------------------------------------------- */
/* Stubbed like the Wii port: the seam exists, output does not yet. */
int cwv_audio_platform_play(const int16_t *samples, size_t frames,
                            unsigned sample_rate, unsigned channels,
                            int loop, double volume) {
    (void)samples; (void)frames; (void)sample_rate; (void)channels;
    (void)loop; (void)volume;
    return -1;
}
void cwv_audio_platform_pause(void) {}
void cwv_audio_platform_resume(void) {}
void cwv_audio_platform_stop(void) {}
void cwv_audio_platform_set_volume(double volume) { (void)volume; }
void cwv_audio_platform_shutdown(void) {}
