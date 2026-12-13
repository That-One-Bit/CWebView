/* cwv_gl.c - see cwv_gl.h.
 *
 * Fixed-function software pipeline for the triangle work a GameMaker HTML5
 * export does: read position/UV/colour attributes, transform by the program's
 * matrix, sample one texture, blend into the target.  No shader compilation, no
 * extensions, no general GL.  Everything is fixed-size tables so nothing here
 * allocates per frame.
 */
#include "cwv_gl.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cwv_platform.h"
#include "cwv_renderer.h"   /* cwv_args_raw() */
#include "cwv_log.h"

#define CWV_GL_MAX_TEX 64
#define CWV_GL_MAX_BUF 64
#define CWV_GL_MAX_PROG 16
#define CWV_GL_MAX_FBO 16
#define CWV_GL_MAX_ATTRIB 16

/* GL enums used by the pipeline (the JS layer passes these through). */
#define GL_FLOAT          0x1406
#define GL_UNSIGNED_BYTE  0x1401
#define GL_TRIANGLES      0x0004
#define GL_TRIANGLE_STRIP 0x0005
#define GL_LINEAR         0x2601
#define GL_NEAREST        0x2600
#define GL_ONE            1
#define GL_ZERO           0
#define GL_SRC_ALPHA      0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_DEPTH_BUFFER_BIT   0x0100
#define GL_COLOR_BUFFER_BIT   0x4000

typedef struct {
    int used;
    int w, h;
    unsigned char *rgba;
    int min_filter, mag_filter;
    int wrap_s, wrap_t;
} GlTex;

typedef struct {
    int used;
    size_t size;
    unsigned char *data;
} GlBuf;

typedef struct {
    int used;
    int attrib_vertex, attrib_uv, attrib_color;   /* slot index or -1 */
    float matrix[16];
    int matrix_set;
    float color[4];
    int color_set;
    int sampler_unit;
} GlProg;

typedef struct {
    int used;
    int texture;      /* colour attachment */
} GlFbo;

typedef struct {
    int enabled;
    int buffer;       /* buffer id */
    int size;
    unsigned type;
    int stride, offset;
} GlAttrib;

static GlTex  g_tex[CWV_GL_MAX_TEX];
static GlBuf  g_buf[CWV_GL_MAX_BUF];
static GlProg g_prog[CWV_GL_MAX_PROG];
static GlFbo  g_fbo[CWV_GL_MAX_FBO];
static GlAttrib g_attrib[CWV_GL_MAX_ATTRIB];

static unsigned char *g_target;     /* RGBA8 destination */
static unsigned char *g_canvas_pixels;   /* the canvas, to restore on FBO 0 */
static int g_canvas_w, g_canvas_h;
static int g_target_w, g_target_h;
static int g_target_tex = -1;       /* >=0 when drawing into a framebuffer */

static int g_vp_x, g_vp_y, g_vp_w, g_vp_h;
static int g_sc_enabled, g_sc_x, g_sc_y, g_sc_w, g_sc_h;
static int g_blend_enabled = 1, g_blend_src = GL_SRC_ALPHA,
           g_blend_dst = GL_ONE_MINUS_SRC_ALPHA;
static float g_clear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
static int g_prog_current = -1;
static int g_bound_buffer = -1;      /* ARRAY_BUFFER */
static int g_bound_elem_buffer = -1; /* ELEMENT_ARRAY_BUFFER */
static int g_tex_unit[4] = { -1, -1, -1, -1 };
static unsigned long g_tris, g_pixels;
static int g_quality = -2;          /* -2 = not read yet */
/* Where the vertex attributes live.  These exports hand over positions in
 * pixels and a view matrix, not a full clip-space projection, so the honest
 * default is "work it out from the first triangle".  webgl-space=clip|pixels
 * overrides it when a particular export differs. */
static int g_space = -1;            /* -1 auto, 0 clip, 1 pixels */

/* ---- quality from cwv-args ------------------------------------------- */
/* Parsed here rather than in the argument table so a port can expose the knob
 * without every console needing to know about it. */
static int parse_space(void) {
    const char *args = cwv_args_raw();
    const char *p = args;
    if (!p) return -1;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!strncmp(p, "webgl-space=", 12)) {
            p += 12;
            if (!strncmp(p, "pixels", 6)) return 1;
            if (!strncmp(p, "clip", 4)) return 0;
        }
        while (*p && *p != ' ' && *p != '\t') p++;
    }
    return -1;
}

static int parse_quality(void) {
    const char *args = cwv_args_raw();
    const char *p = args;
    int q = 2;                       /* normal */
    if (!p) return q;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!strncmp(p, "webgl-quality=", 14)) {
            p += 14;
            if (!strncmp(p, "off", 3)) q = 0;
            else if (!strncmp(p, "fast", 4)) q = 1;
            else if (!strncmp(p, "normal", 6)) q = 2;
            else if (!strncmp(p, "high", 4)) q = 3;
            else if (*p >= '0' && *p <= '3') q = *p - '0';
        }
        while (*p && *p != ' ' && *p != '\t') p++;
    }
    return q;
}

int cwv_gl_quality(void) {
    if (g_quality == -2) g_quality = parse_quality();
    return g_quality;
}

static int vertex_space(void) {
    if (g_space == -1) {
        g_space = parse_space();
        if (g_space == -1) g_space = -2;   /* still undecided: auto */
    }
    return g_space;
}

int cwv_gl_ready(void) {
    return cwv_gl_quality() > 0 && g_target && g_target_w > 0 && g_target_h > 0;
}

/* ---- targets --------------------------------------------------------- */
void cwv_gl_target_canvas(unsigned char *pixels, int width, int height) {
    /* One line in CWV.log says whether the pipeline is live and how it is
     * tuned, which is the first thing to check when a canvas stays black. */
    cwv_log_write("webgl: software pipeline quality=%d target=%dx%d",
                  cwv_gl_quality(), width, height);
    g_canvas_pixels = pixels;
    g_canvas_w = width;
    g_canvas_h = height;
    g_target = pixels;
    g_target_w = width;
    g_target_h = height;
    g_target_tex = -1;
    g_vp_x = 0; g_vp_y = 0; g_vp_w = width; g_vp_h = height;
    g_sc_enabled = 0;
}

void cwv_gl_target_default(void) {
    /* "Default framebuffer" means the canvas this context was created on, not
     * nothing: the runner renders to a surface FBO and then binds 0 to
     * composite it, and losing the target there hides the whole frame. */
    g_target_tex = -1;
    g_target = g_canvas_pixels;
    g_target_w = g_canvas_w;
    g_target_h = g_canvas_h;
}

/* ---- textures -------------------------------------------------------- */
int cwv_gl_tex_create(void) {
    int i;
    for (i = 1; i < CWV_GL_MAX_TEX; i++) {
        if (!g_tex[i].used) {
            memset(&g_tex[i], 0, sizeof(g_tex[i]));
            g_tex[i].used = 1;
            g_tex[i].min_filter = GL_NEAREST;
            g_tex[i].mag_filter = GL_NEAREST;
            return i;
        }
    }
    return -1;
}

int cwv_gl_tex_upload(int id, int width, int height, const unsigned char *rgba) {
    GlTex *t;
    if (id <= 0 || id >= CWV_GL_MAX_TEX || width <= 0 || height <= 0) return -1;
    t = &g_tex[id];
    if (!t->used) return -1;
    if (t->w != width || t->h != height) {
        unsigned char *buf = (unsigned char *)malloc((size_t)width * (size_t)height * 4u);
        if (!buf) return -1;
        free(t->rgba);
        t->rgba = buf;
        t->w = width;
        t->h = height;
    }
    if (rgba) memcpy(t->rgba, rgba, (size_t)width * (size_t)height * 4u);
    else memset(t->rgba, 0, (size_t)width * (size_t)height * 4u);
    return 0;
}

int cwv_gl_tex_upload_sub(int id, int x, int y, int width, int height,
                          const unsigned char *rgba) {
    GlTex *t;
    int row;
    if (id <= 0 || id >= CWV_GL_MAX_TEX || !rgba || width <= 0 || height <= 0)
        return -1;
    t = &g_tex[id];
    if (!t->used || !t->rgba) return -1;
    for (row = 0; row < height; row++) {
        int dy = y + row;
        if (dy < 0 || dy >= t->h) continue;
        if (x < 0 || x + width > t->w) continue;
        memcpy(t->rgba + ((size_t)dy * (size_t)t->w + (size_t)x) * 4u,
               rgba + (size_t)row * (size_t)width * 4u, (size_t)width * 4u);
    }
    return 0;
}

void cwv_gl_tex_param(int id, int pname, int value) {
    if (id <= 0 || id >= CWV_GL_MAX_TEX || !g_tex[id].used) return;
    if (pname == 0x2801) g_tex[id].min_filter = value;        /* MIN_FILTER */
    else if (pname == 0x2800) g_tex[id].mag_filter = value;   /* MAG_FILTER */
    else if (pname == 0x2802) g_tex[id].wrap_s = value;       /* WRAP_S */
    else if (pname == 0x2803) g_tex[id].wrap_t = value;       /* WRAP_T */
}

int cwv_gl_tex_width(int id) {
    return (id > 0 && id < CWV_GL_MAX_TEX && g_tex[id].used) ? g_tex[id].w : 0;
}
int cwv_gl_tex_height(int id) {
    return (id > 0 && id < CWV_GL_MAX_TEX && g_tex[id].used) ? g_tex[id].h : 0;
}

/* ---- buffers --------------------------------------------------------- */
int cwv_gl_buf_create(void) {
    int i;
    for (i = 1; i < CWV_GL_MAX_BUF; i++) {
        if (!g_buf[i].used) {
            g_buf[i].used = 1;
            g_buf[i].size = 0;
            g_buf[i].data = NULL;
            return i;
        }
    }
    return -1;
}

void cwv_gl_buf_data(int id, size_t size, const void *data) {
    unsigned char *buf;
    if (id <= 0 || id >= CWV_GL_MAX_BUF || !g_buf[id].used || size == 0) return;
    buf = (unsigned char *)malloc(size);
    if (!buf) return;
    if (data) memcpy(buf, data, size);
    else memset(buf, 0, size);
    free(g_buf[id].data);
    g_buf[id].data = buf;
    g_buf[id].size = size;
}

void cwv_gl_buf_sub(int id, size_t offset, size_t size, const void *data) {
    if (id <= 0 || id >= CWV_GL_MAX_BUF || !g_buf[id].used || !g_buf[id].data)
        return;
    if (!data || offset + size > g_buf[id].size) return;
    memcpy(g_buf[id].data + offset, data, size);
}

/* ---- programs -------------------------------------------------------- */
int cwv_gl_prog_create(void) {
    int i;
    for (i = 1; i < CWV_GL_MAX_PROG; i++) {
        if (!g_prog[i].used) {
            memset(&g_prog[i], 0, sizeof(g_prog[i]));
            g_prog[i].used = 1;
            g_prog[i].attrib_vertex = -1;
            g_prog[i].attrib_uv = -1;
            g_prog[i].attrib_color = -1;
            g_prog[i].sampler_unit = 0;
            return i;
        }
    }
    return -1;
}

/* The runner names its attributes; matching on the name is what lets a
 * fixed-function pipeline stand in for a compiled shader. */
static int attrib_role(const char *name) {
    if (!name) return 0;
    if (!strcmp(name, "vertex") || !strcmp(name, "in_Position") ||
        !strcmp(name, "a_position") || !strcmp(name, "position")) return 1;
    if (!strcmp(name, "UV") || !strcmp(name, "in_TextureCoord") ||
        !strcmp(name, "a_texcoord") || !strcmp(name, "texcoord") ||
        !strcmp(name, "v_texcoord")) return 2;
    if (!strcmp(name, "color") || !strcmp(name, "in_Colour") ||
        !strcmp(name, "in_Color") || !strcmp(name, "a_color") ||
        !strcmp(name, "colour")) return 3;
    return 0;
}

void cwv_gl_prog_attrib(int prog, int index, const char *name) {
    int role;
    if (prog <= 0 || prog >= CWV_GL_MAX_PROG || !g_prog[prog].used) return;
    if (index < 0 || index >= CWV_GL_MAX_ATTRIB) return;
    role = attrib_role(name);
    if (role == 1) g_prog[prog].attrib_vertex = index;
    else if (role == 2) g_prog[prog].attrib_uv = index;
    else if (role == 3) g_prog[prog].attrib_color = index;
}

int cwv_gl_prog_attrib_index(int prog, const char *name) {
    int role, slot;
    if (prog <= 0 || prog >= CWV_GL_MAX_PROG || !g_prog[prog].used) return -1;
    role = attrib_role(name);
    if (role == 0) return 3;          /* unused by the fixed-function pipeline */

    /* The runner may never call bindAttribLocation and simply asks for the
     * location, so assign a stable distinct slot on first ask.  Returning the
     * same index for every name (the old behaviour) had all three attributes
     * overwrite one slot, which reads UVs as positions and collapses every
     * triangle to nothing. */
    slot = (role == 1) ? g_prog[prog].attrib_vertex
         : (role == 2) ? g_prog[prog].attrib_uv
                       : g_prog[prog].attrib_color;
    if (slot < 0) {
        slot = role - 1;              /* vertex=0, uv=1, colour=2 */
        if (role == 1) g_prog[prog].attrib_vertex = slot;
        else if (role == 2) g_prog[prog].attrib_uv = slot;
        else g_prog[prog].attrib_color = slot;
    }
    return slot;
}

void cwv_gl_prog_uniform_vec(int prog, const char *name, const float *v, int count) {
    if (prog <= 0 || prog >= CWV_GL_MAX_PROG || !g_prog[prog].used || !v) return;
    if (!name) return;
    /* The 2D pipeline only needs the tint colour and the sampler unit; every
     * other uniform in these shaders (lights, fog, alpha test) is left alone. */
    if (!strcmp(name, "color") || !strcmp(name, "u_color") || !strcmp(name, "in_Colour")) {
        int i;
        for (i = 0; i < 4 && i < count; i++) g_prog[prog].color[i] = v[i];
        g_prog[prog].color_set = 1;
    }
}

void cwv_gl_prog_uniform_mat4(int prog, const char *name, const float *m, int matrices) {
    static int logged_matrix;
    if (prog <= 0 || prog >= CWV_GL_MAX_PROG || !g_prog[prog].used || !m) return;
    {
        static int logged_real;
        int flat = 1, q;
        for (q = 0; q < 16 && q < matrices * 16; q++) {
            float want = (q % 5 == 0) ? 1.0f : 0.0f;
            if (m[q] < want - 1e-6f || m[q] > want + 1e-6f) { flat = 0; break; }
        }
        if (!flat && !logged_real) {
            logged_real = 1;
            cwv_log_write("webgl: first non-identity matrix uniform '%s' (%d matrices)",
                          name ? name : "", matrices);
            for (q = 0; q < matrices && q < 8; q++) {
                const float *b = m + 16 * q;
                cwv_log_write("webgl:   m[%d] = [%.4f %.4f %.4f %.4f] [%.4f %.4f %.4f %.4f] "
                              "[%.4f %.4f %.4f %.4f] [%.4f %.4f %.4f %.4f]",
                              q, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
                              b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
            }
        }
    }
    if (!logged_matrix) {
        /* How the runner feeds its matrix uniform decides the clip mapping, so
         * record the shape of the first call once: how many matrices, and the
         * translation terms that say which one is the projection. */
        int k;
        logged_matrix = 1;
        cwv_log_write("webgl: uniformMatrix4fv name='%s' matrices=%d", name ? name : "", matrices);
        for (k = 0; k < matrices && k < 4; k++) {
            const float *q = m + 16 * k;
            cwv_log_write("webgl:   m[%d] = [%.4f %.4f %.4f %.4f] [%.4f %.4f %.4f %.4f] "
                          "[%.4f %.4f %.4f %.4f] [%.4f %.4f %.4f %.4f]",
                          k, q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7],
                          q[8], q[9], q[10], q[11], q[12], q[13], q[14], q[15]);
        }
    }
    if (matrices <= 1) {
        memcpy(g_prog[prog].matrix, m, sizeof(float) * 16);
    } else {
        /* The runner passes matrices[0..n] in one call and the shader
         * multiplies them in order; multiply them here the same way. */
        int k, i, j;
        float acc[16], tmp[16];
        /* The shader multiplies matrices[n-1] * ... * matrices[0] * v, so the
         * rightmost matrix is the one applied first.  Composing left to right
         * (the obvious loop) produces the inverse order and throws geometry
         * off-screen the moment the matrices are not identity. */
        memcpy(acc, m + 16 * (matrices - 1), sizeof(float) * 16);
        for (k = matrices - 2; k >= 0; k--) {
            const float *b = m + 16 * k;
            /* Column-major storage, like GL: element (row i, col j) lives at
             * j*4+i.  Multiplying as if the array were row-major transposes the
             * result, which puts every triangle off-screen. */
            for (i = 0; i < 4; i++) {
                for (j = 0; j < 4; j++) {
                    tmp[j * 4 + i] = acc[0 * 4 + i] * b[j * 4 + 0] +
                                     acc[1 * 4 + i] * b[j * 4 + 1] +
                                     acc[2 * 4 + i] * b[j * 4 + 2] +
                                     acc[3 * 4 + i] * b[j * 4 + 3];
                }
            }
            memcpy(acc, tmp, sizeof(acc));
        }
        memcpy(g_prog[prog].matrix, acc, sizeof(acc));
    }
    g_prog[prog].matrix_set = 1;
}

void cwv_gl_use_program(int prog) {
    if (prog >= 0 && prog < CWV_GL_MAX_PROG) g_prog_current = prog;
}

/* ---- state ----------------------------------------------------------- */
/* ARRAY_BUFFER and ELEMENT_ARRAY_BUFFER are SEPARATE binding points in
 * WebGL, and the runner relies on that: it keeps its vertex buffers bound on
 * ARRAY_BUFFER while it touches index buffers on ELEMENT_ARRAY_BUFFER.  One
 * shared slot meant an element-buffer bind silently re-pointed the vertex
 * stream, so vertexAttribPointer() and bufferSubData() could end up writing
 * or reading a different buffer than the one that was bound at the time. */
#define CWV_GL_TARGET_ELEMENT 0x8893   /* GL_ELEMENT_ARRAY_BUFFER */
void cwv_gl_bind_buffer(int target, int id) {
    if ((unsigned)target == CWV_GL_TARGET_ELEMENT) g_bound_elem_buffer = id;
    else g_bound_buffer = id;
}

void cwv_gl_attrib_ptr(int index, int size, unsigned type, int stride, int offset) {
    if (index < 0 || index >= CWV_GL_MAX_ATTRIB) return;
    g_attrib[index].buffer = g_bound_buffer;
    g_attrib[index].size = size;
    g_attrib[index].type = type;
    g_attrib[index].stride = stride;
    g_attrib[index].offset = offset;
}

void cwv_gl_attrib_enable(int index, int on) {
    if (index < 0 || index >= CWV_GL_MAX_ATTRIB) return;
    g_attrib[index].enabled = on;
}

void cwv_gl_bind_texture(int unit, int id) {
    if (unit >= 0 && unit < 4) g_tex_unit[unit] = id;
}

int cwv_gl_bound_texture(int unit) {
    return (unit >= 0 && unit < 4) ? g_tex_unit[unit] : -1;
}

int cwv_gl_bound_buffer(void) { return g_bound_buffer; }

void cwv_gl_viewport(int x, int y, int w, int h) {
    g_vp_x = x; g_vp_y = y; g_vp_w = w; g_vp_h = h;
}

void cwv_gl_scissor(int enabled, int x, int y, int w, int h) {
    g_sc_enabled = enabled;
    g_sc_x = x; g_sc_y = y; g_sc_w = w; g_sc_h = h;
}

void cwv_gl_blend(int enabled, int src_factor, int dst_factor) {
    g_blend_enabled = enabled;
    g_blend_src = src_factor;
    g_blend_dst = dst_factor;
}

void cwv_gl_clear_color(float r, float g, float b, float a) {
    g_clear[0] = r; g_clear[1] = g; g_clear[2] = b; g_clear[3] = a;
}

void cwv_gl_clear(int color_mask) {
    int y, x;
    unsigned char r, g, b, a;
    if (!g_target || !(color_mask & GL_COLOR_BUFFER_BIT)) return;
    r = (unsigned char)(g_clear[0] * 255.0f + 0.5f);
    g = (unsigned char)(g_clear[1] * 255.0f + 0.5f);
    b = (unsigned char)(g_clear[2] * 255.0f + 0.5f);
    a = (unsigned char)(g_clear[3] * 255.0f + 0.5f);
    for (y = 0; y < g_target_h; y++) {
        unsigned char *row = g_target + (size_t)y * (size_t)g_target_w * 4u;
        for (x = 0; x < g_target_w; x++) {
            row[x * 4 + 0] = r;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = b;
            row[x * 4 + 3] = a;
        }
    }
}

/* ---- framebuffers ---------------------------------------------------- */
int cwv_gl_fbo_create(void) {
    int i;
    for (i = 1; i < CWV_GL_MAX_FBO; i++) {
        if (!g_fbo[i].used) {
            g_fbo[i].used = 1;
            g_fbo[i].texture = -1;
            return i;
        }
    }
    return -1;
}

void cwv_gl_fbo_attach(int fbo, int texture_id) {
    if (fbo <= 0 || fbo >= CWV_GL_MAX_FBO || !g_fbo[fbo].used) return;
    g_fbo[fbo].texture = texture_id;
}

void cwv_gl_bind_fbo(int fbo) {
    if (fbo <= 0) {                     /* back to the canvas */
        cwv_gl_target_default();
        return;
    }
    if (fbo >= CWV_GL_MAX_FBO || !g_fbo[fbo].used) return;
    {
        int tex = g_fbo[fbo].texture;
        if (tex <= 0 || tex >= CWV_GL_MAX_TEX || !g_tex[tex].used || !g_tex[tex].rgba)
            return;
        g_target = g_tex[tex].rgba;
        g_target_w = g_tex[tex].w;
        g_target_h = g_tex[tex].h;
        g_target_tex = tex;
    }
}

/* ---- vertex fetch ---------------------------------------------------- */
/* Read one attribute for one vertex as up to four floats.  Supports the two
 * types these exports actually use: float and normalised unsigned byte. */
static int fetch_attrib(int index, int vertex, float *out) {
    GlAttrib *a;
    GlBuf *b;
    size_t base;
    const unsigned char *p;
    int i;
    out[0] = out[1] = out[2] = 0.0f;
    out[3] = 1.0f;
    if (index < 0 || index >= CWV_GL_MAX_ATTRIB) return 0;
    a = &g_attrib[index];
    if (!a->enabled || a->buffer <= 0 || a->buffer >= CWV_GL_MAX_BUF) return 0;
    b = &g_buf[a->buffer];
    if (!b->used || !b->data) return 0;
    {
        int stride = a->stride > 0 ? a->stride
                                  : a->size * (a->type == GL_UNSIGNED_BYTE ? 1 : 4);
        base = (size_t)a->offset + (size_t)vertex * (size_t)stride;
    }
    if (base + (size_t)a->size * 4u > b->size) {
        /* Some callers set the pointer before the buffer grows; a short read
         * must not walk off the allocation. */
        return 0;
    }
    p = b->data + base;
    if (a->type == GL_UNSIGNED_BYTE) {
        for (i = 0; i < a->size && i < 4; i++) out[i] = (float)p[i] / 255.0f;
        return 1;
    }
    for (i = 0; i < a->size && i < 4; i++) {
        float v;
        memcpy(&v, p + (size_t)i * 4u, sizeof(v));
        out[i] = v;
    }
    return 1;
}

/* ---- rasterisation --------------------------------------------------- */
typedef struct {
    float x, y;       /* screen space */
    float u, v;       /* texture coords */
    float r, g, b, a; /* vertex colour */
} GlVert;

static void blend_pixel(unsigned char *dst, float r, float g, float b, float a) {
    float dr, dg, db, da;
    if (!g_blend_enabled) {
        dst[0] = (unsigned char)(r * 255.0f + 0.5f);
        dst[1] = (unsigned char)(g * 255.0f + 0.5f);
        dst[2] = (unsigned char)(b * 255.0f + 0.5f);
        dst[3] = (unsigned char)(a * 255.0f + 0.5f);
        return;
    }
    {
        float sa = a, da_f = 1.0f;
        if (g_blend_src == GL_ONE) sa = 1.0f;
        else if (g_blend_src == GL_ZERO) sa = 0.0f;
        if (g_blend_dst == GL_ZERO) da_f = 0.0f;
        else if (g_blend_dst == GL_ONE) da_f = 1.0f;
        else da_f = 1.0f - a;          /* ONE_MINUS_SRC_ALPHA */
        dr = (float)dst[0] / 255.0f;
        dg = (float)dst[1] / 255.0f;
        db = (float)dst[2] / 255.0f;
        da = (float)dst[3] / 255.0f;
        dst[0] = (unsigned char)((r * sa + dr * da_f) * 255.0f + 0.5f);
        dst[1] = (unsigned char)((g * sa + dg * da_f) * 255.0f + 0.5f);
        dst[2] = (unsigned char)((b * sa + db * da_f) * 255.0f + 0.5f);
        dst[3] = (unsigned char)((a * sa + da * da_f) * 255.0f + 0.5f);
    }
}

static void sample_texture(int texid, float u, float v, float *rgba) {
    GlTex *t;
    rgba[0] = rgba[1] = rgba[2] = 1.0f;
    rgba[3] = 1.0f;
    if (texid <= 0 || texid >= CWV_GL_MAX_TEX) return;
    t = &g_tex[texid];
    if (!t->used || !t->rgba || t->w <= 0 || t->h <= 0) return;
    {
        int bilinear = cwv_gl_quality() >= 3 ||
                       t->mag_filter == GL_LINEAR;
        float fx = u * (float)t->w - 0.5f;
        float fy = v * (float)t->h - 0.5f;
        if (bilinear) {
            int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
            float tx = fx - (float)x0, ty = fy - (float)y0;
            int xs[2], ys[2], i, j;
            float acc[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            xs[0] = x0; xs[1] = x0 + 1;
            ys[0] = y0; ys[1] = y0 + 1;
            for (j = 0; j < 2; j++) {
                for (i = 0; i < 2; i++) {
                    int sx = xs[i], sy = ys[j];
                    float wgt = (i ? tx : 1.0f - tx) * (j ? ty : 1.0f - ty);
                    const unsigned char *p;
                    if (sx < 0) sx = 0;
                    if (sy < 0) sy = 0;
                    if (sx >= t->w) sx = t->w - 1;
                    if (sy >= t->h) sy = t->h - 1;
                    p = t->rgba + ((size_t)sy * (size_t)t->w + (size_t)sx) * 4u;
                    acc[0] += (float)p[0] / 255.0f * wgt;
                    acc[1] += (float)p[1] / 255.0f * wgt;
                    acc[2] += (float)p[2] / 255.0f * wgt;
                    acc[3] += (float)p[3] / 255.0f * wgt;
                }
            }
            rgba[0] = acc[0]; rgba[1] = acc[1];
            rgba[2] = acc[2]; rgba[3] = acc[3];
        } else {
            int sx = (int)floorf(fx + 0.5f), sy = (int)floorf(fy + 0.5f);
            const unsigned char *p;
            if (sx < 0) sx = 0;
            if (sy < 0) sy = 0;
            if (sx >= t->w) sx = t->w - 1;
            if (sy >= t->h) sy = t->h - 1;
            p = t->rgba + ((size_t)sy * (size_t)t->w + (size_t)sx) * 4u;
            rgba[0] = (float)p[0] / 255.0f;
            rgba[1] = (float)p[1] / 255.0f;
            rgba[2] = (float)p[2] / 255.0f;
            rgba[3] = (float)p[3] / 255.0f;
        }
    }
}

static void raster_triangle(const GlVert *v0, const GlVert *v1, const GlVert *v2,
                            int texid, const float *tint) {
    float area, minxf, maxxf, minyf, maxyf;
    int minx, maxx, miny, maxy, x, y;

    area = (v1->x - v0->x) * (v2->y - v0->y) - (v2->x - v0->x) * (v1->y - v0->y);
    if (fabsf(area) < 1e-6f) return;

    minxf = v0->x; maxxf = v0->x;
    if (v1->x < minxf) minxf = v1->x;
    if (v2->x < minxf) minxf = v2->x;
    if (v1->x > maxxf) maxxf = v1->x;
    if (v2->x > maxxf) maxxf = v2->x;
    minyf = v0->y; maxyf = v0->y;
    if (v1->y < minyf) minyf = v1->y;
    if (v2->y < minyf) minyf = v2->y;
    if (v1->y > maxyf) maxyf = v1->y;
    if (v2->y > maxyf) maxyf = v2->y;

    minx = (int)floorf(minxf); maxx = (int)ceilf(maxxf);
    miny = (int)floorf(minyf); maxy = (int)ceilf(maxyf);
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > g_target_w - 1) maxx = g_target_w - 1;
    if (maxy > g_target_h - 1) maxy = g_target_h - 1;
    if (minx < g_vp_x) minx = g_vp_x;
    if (miny < g_vp_y) miny = g_vp_y;
    if (maxx > g_vp_x + g_vp_w - 1) maxx = g_vp_x + g_vp_w - 1;
    if (maxy > g_vp_y + g_vp_h - 1) maxy = g_vp_y + g_vp_h - 1;
    if (g_sc_enabled) {
        if (minx < g_sc_x) minx = g_sc_x;
        if (miny < g_sc_y) miny = g_sc_y;
        if (maxx > g_sc_x + g_sc_w - 1) maxx = g_sc_x + g_sc_w - 1;
        if (maxy > g_sc_y + g_sc_h - 1) maxy = g_sc_y + g_sc_h - 1;
    }

    for (y = miny; y <= maxy; y++) {
        unsigned char *row = g_target + (size_t)y * (size_t)g_target_w * 4u;
        for (x = minx; x <= maxx; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float w0, w1, w2, sum, b0, b1, b2;
            float u, v, r, g, b, a;
            w0 = (v1->x - px) * (v2->y - py) - (v2->x - px) * (v1->y - py);
            w1 = (v2->x - px) * (v0->y - py) - (v0->x - px) * (v2->y - py);
            w2 = (v0->x - px) * (v1->y - py) - (v1->x - px) * (v0->y - py);
            if (area > 0.0f) { if (w0 < 0 || w1 < 0 || w2 < 0) continue; }
            else { if (w0 > 0 || w1 > 0 || w2 > 0) continue; }
            sum = w0 + w1 + w2;
            if (sum == 0.0f) continue;
            b0 = w0 / sum; b1 = w1 / sum; b2 = w2 / sum;
            u = v0->u * b0 + v1->u * b1 + v2->u * b2;
            v = v0->v * b0 + v1->v * b1 + v2->v * b2;
            r = v0->r * b0 + v1->r * b1 + v2->r * b2;
            g = v0->g * b0 + v1->g * b1 + v2->g * b2;
            b = v0->b * b0 + v1->b * b1 + v2->b * b2;
            a = v0->a * b0 + v1->a * b1 + v2->a * b2;
            if (texid > 0) {
                float t[4];
                sample_texture(texid, u, v, t);
                r *= t[0]; g *= t[1]; b *= t[2]; a *= t[3];
            }
            if (tint) {
                r *= tint[0]; g *= tint[1]; b *= tint[2]; a *= tint[3];
            }
            if (a <= 0.0f) continue;
            blend_pixel(row + (size_t)x * 4u, r, g, b, a);
            g_pixels++;
        }
    }
}

/* Build one screen-space vertex from the bound attributes. */
static int build_vertex(int vertex, const GlProg *prog, GlVert *out) {
    float pos[4], uv[4], col[4];
    float x, y, z, w;
    static int logged_raw;
    if (!fetch_attrib(prog->attrib_vertex, vertex, pos)) return 0;
    if (!logged_raw) {
        logged_raw = 1;
        cwv_log_write("webgl: first vertex raw pos=(%.3f,%.3f,%.3f) matrix_set=%d",
                      pos[0], pos[1], pos[2], prog->matrix_set);
    }
    x = pos[0]; y = pos[1]; z = pos[2]; w = 1.0f;
    if (prog->matrix_set) {
        const float *m = prog->matrix;
        float nx = m[0] * x + m[4] * y + m[8] * z + m[12];
        float ny = m[1] * x + m[5] * y + m[9] * z + m[13];
        float nz = m[2] * x + m[6] * y + m[10] * z + m[14];
        float nw = m[3] * x + m[7] * y + m[11] * z + m[15];
        x = nx; y = ny; z = nz; w = nw;
        (void)z;
    }
    if (w == 0.0f) w = 1.0f;
    x /= w; y /= w;

    if (vertex_space() == -2) {
        /* Decide from the first transformed vertex: a result inside the clip
         * box means the export really does send clip space, anything else means
         * the positions were pixels and the matrix was a view transform. */
        if (fabsf(x) <= 1.5f && fabsf(y) <= 1.5f) {
            g_space = 0;
            cwv_log_write("webgl: vertex space = clip (ndc %.2f,%.2f)", x, y);
        } else {
            g_space = 1;
            cwv_log_write("webgl: vertex space = pixels (ndc %.1f,%.1f from raw %.1f,%.1f)",
                          x, y, pos[0], pos[1]);
        }
    }

    if (g_space == 1) {
        /* Pixel space, top-left origin: the matrix is a view transform that
         * would only be meaningful together with a projection the export does
         * not send, so draw where the numbers say. */
        out->x = pos[0];
        out->y = pos[1];
    } else {
        out->x = (float)g_vp_x + (x * 0.5f + 0.5f) * (float)g_vp_w;
        out->y = (float)g_vp_y + (1.0f - (y * 0.5f + 0.5f)) * (float)g_vp_h;
    }
    if (prog->attrib_uv >= 0 && fetch_attrib(prog->attrib_uv, vertex, uv)) {
        out->u = uv[0]; out->v = uv[1];
    } else {
        static int nlog;
        if (nlog < 3) {
            int sl = prog->attrib_uv;
            nlog++;
            cwv_log_write("webgl: uv fetch FAILED slot=%d vertex=%d enabled=%d "
                          "buffer=%d bufsize=%lu size=%d type=0x%x stride=%d offset=%d",
                          sl, vertex, g_attrib[sl].enabled, g_attrib[sl].buffer,
                          (unsigned long)(g_attrib[sl].buffer > 0 &&
                                          g_attrib[sl].buffer < CWV_GL_MAX_BUF
                                          ? g_buf[g_attrib[sl].buffer].size : 0),
                          g_attrib[sl].size, g_attrib[sl].type,
                          g_attrib[sl].stride, g_attrib[sl].offset);
        }
        out->u = 0.0f; out->v = 0.0f;
    }
    if (prog->attrib_color >= 0 && fetch_attrib(prog->attrib_color, vertex, col)) {
        out->r = col[0]; out->g = col[1]; out->b = col[2]; out->a = col[3];
    } else {
        out->r = out->g = out->b = out->a = 1.0f;
    }
    return 1;
}

void cwv_gl_draw_arrays(int mode, int first, int count) {
    GlProg *prog;
    static int logged, logged_px;
    int texid;
    const float *tint;
    int i;
    GlVert v[3];

    if (!logged) {
        /* First draw of the session: say what arrived, so a zero-triangle run
         * explains itself instead of looking like a dead pipeline. */
        logged = 1;
        cwv_log_write("webgl: first drawArrays mode=0x%x first=%d count=%d prog=%d ready=%d",
                      mode, first, count, g_prog_current, cwv_gl_ready());
    }
    if (!cwv_gl_ready()) return;
    if (g_prog_current <= 0 || g_prog_current >= CWV_GL_MAX_PROG) return;
    prog = &g_prog[g_prog_current];
    if (!prog->used) return;
    if (count < 3) return;
    texid = g_tex_unit[prog->sampler_unit];
    tint = prog->color_set ? prog->color : NULL;

    if (mode == GL_TRIANGLES) {
        for (i = 0; i + 2 < count; i += 3) {
            if (!build_vertex(first + i, prog, &v[0])) continue;
            if (!build_vertex(first + i + 1, prog, &v[1])) continue;
            if (!build_vertex(first + i + 2, prog, &v[2])) continue;
            if (!logged_px) {
                /* Where the first triangle actually lands: a triangle that
                 * rasterises to nothing is either degenerate or off-screen, and
                 * these numbers say which. */
                logged_px = 1;
                cwv_log_write("webgl: first triangle (%.1f,%.1f) (%.1f,%.1f) (%.1f,%.1f) "
                              "uv(%.4f,%.4f) (%.4f,%.4f) (%.4f,%.4f) "
                              "colour(%.2f,%.2f,%.2f,%.2f) viewport %d,%d %dx%d",
                              v[0].x, v[0].y, v[1].x, v[1].y, v[2].x, v[2].y,
                              v[0].u, v[0].v, v[1].u, v[1].v, v[2].u, v[2].v,
                              v[0].r, v[0].g, v[0].b, v[0].a,
                              g_vp_x, g_vp_y, g_vp_w, g_vp_h);
            }
            raster_triangle(&v[0], &v[1], &v[2], texid, tint);
            g_tris++;
        }
    } else if (mode == GL_TRIANGLE_STRIP) {
        for (i = 0; i + 2 < count; i++) {
            int a = first + i, b = first + i + 1, c = first + i + 2;
            if (!build_vertex(a, prog, &v[0])) continue;
            if (!build_vertex(b, prog, &v[1])) continue;
            if (!build_vertex(c, prog, &v[2])) continue;
            if (i & 1) raster_triangle(&v[0], &v[2], &v[1], texid, tint);
            else raster_triangle(&v[0], &v[1], &v[2], texid, tint);
            g_tris++;
        }
    }
}

unsigned long cwv_gl_triangles_drawn(void) { return g_tris; }
unsigned long cwv_gl_pixels_written(void) { return g_pixels; }
