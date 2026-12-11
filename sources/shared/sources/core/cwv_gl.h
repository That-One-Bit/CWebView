/* cwv_gl.h - the software WebGL subset behind beta-enable-webgl.
 *
 * A GameMaker HTML5 export registers its texture pages and surfaces through
 * the GL object and draws every sprite with drawArrays, so without a working
 * context the canvas stays black no matter how good the 2D path is.  Measured
 * on a real export, the whole surface is 51 methods and 5 shaders (see
 * docs/GAMEMAKER_HTML5.md), and the drawing they do is textured triangles with
 * a matrix, a vertex colour and a sampler.
 *
 * So this is not a general GL: it is a fixed-function pipeline for that exact
 * shape of work, in software, in the shared core so every port gets it.  That
 * is a deliberate choice over porting a real GL driver (vitaGL on Vita, Mesa on
 * desktop): performance and tunability matter more than shader fidelity here,
 * and a 2D rasteriser we own can be tuned per console with cwv-args.
 *
 * Quality levels (`webgl-quality` cwv-arg, default 2):
 *   0  off      - the recorder only: calls are listed, nothing is drawn
 *   1  fast     - nearest sampling, integer edges, no subpixel correction
 *   2  normal   - nearest sampling, subpixel-correct edges (default)
 *   3  high     - bilinear sampling, subpixel-correct edges
 */
#ifndef CWV_GL_H
#define CWV_GL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 0..3 as above.  Read once from the cwv-args string. */
int cwv_gl_quality(void);
/* Non-zero once a canvas target has been handed over and quality > 0. */
int cwv_gl_ready(void);

/* ---- render target --------------------------------------------------- */
/* Point drawing at a canvas backing store (RGBA8, top-down).  Called when a
 * page asks for a webgl context on that canvas. */
void cwv_gl_target_canvas(unsigned char *pixels, int width, int height);
/* Back to the canvas after a framebuffer was bound. */
void cwv_gl_target_default(void);

/* ---- textures -------------------------------------------------------- */
int  cwv_gl_tex_create(void);
int  cwv_gl_tex_upload(int id, int width, int height, const unsigned char *rgba);
int  cwv_gl_tex_upload_sub(int id, int x, int y, int width, int height,
                           const unsigned char *rgba);
void cwv_gl_tex_param(int id, int pname, int value);
int  cwv_gl_tex_width(int id);
int  cwv_gl_tex_height(int id);

/* ---- buffers --------------------------------------------------------- */
int  cwv_gl_buf_create(void);
void cwv_gl_buf_data(int id, size_t size, const void *data);
void cwv_gl_buf_sub(int id, size_t offset, size_t size, const void *data);

/* ---- programs -------------------------------------------------------- */
int  cwv_gl_prog_create(void);
/* Record an attribute binding by name; the rasteriser only needs to know
 * which slot carries position, UV and colour. */
void cwv_gl_prog_attrib(int prog, int index, const char *name);
int  cwv_gl_prog_attrib_index(int prog, const char *name);
void cwv_gl_prog_uniform_vec(int prog, const char *name, const float *v, int count);
void cwv_gl_prog_uniform_mat4(int prog, const char *name, const float *m, int matrices);
void cwv_gl_use_program(int prog);

/* ---- pipeline state -------------------------------------------------- */
void cwv_gl_bind_buffer(int target, int id);
void cwv_gl_attrib_ptr(int index, int size, unsigned type, int stride, int offset);
void cwv_gl_attrib_enable(int index, int on);
void cwv_gl_bind_texture(int unit, int id);
int  cwv_gl_bound_texture(int unit);   /* the texture texImage2D writes to */
int  cwv_gl_bound_buffer(void);        /* the buffer bufferData writes to */
void cwv_gl_viewport(int x, int y, int w, int h);
void cwv_gl_scissor(int enabled, int x, int y, int w, int h);
void cwv_gl_blend(int enabled, int src_factor, int dst_factor);
void cwv_gl_clear_color(float r, float g, float b, float a);
void cwv_gl_clear(int color_mask);

/* ---- framebuffers (the runner renders to one, then composites it) ---- */
int  cwv_gl_fbo_create(void);
void cwv_gl_fbo_attach(int fbo, int texture_id);
void cwv_gl_bind_fbo(int fbo);

/* ---- drawing --------------------------------------------------------- */
void cwv_gl_draw_arrays(int mode, int first, int count);
unsigned long cwv_gl_triangles_drawn(void);
unsigned long cwv_gl_pixels_written(void);

#ifdef __cplusplus
}
#endif

#endif /* CWV_GL_H */
