/* cwv_linux_internal.h - shared between the X11 window and the platform seam.
 *
 * The Linux port is a software renderer: the engine draws into one 32-bit
 * XRGB8888 framebuffer, and the window layer pushes that buffer to an X11
 * window with XPutImage.  That keeps the seam identical in shape to the
 * Windows software path while adding no dependency beyond libX11 and libpng.
 */
#ifndef CWV_LINUX_INTERNAL_H
#define CWV_LINUX_INTERNAL_H

#ifdef __cplusplus
extern "C" {
#endif

/* Allocated by the window layer before the host is created.  Pixels are
 * 0x00RRGGBB, one uint32 per pixel, top-down: the same layout XPutImage
 * expects for a 24-bit depth ZPixmap on a little-endian machine. */
extern unsigned char *cwv_linux_fb;
extern int cwv_linux_width;
extern int cwv_linux_height;

/* Set when the framebuffer changed since the last XPutImage. */
extern int cwv_linux_dirty;

void cwv_linux_mark_dirty(void);

#ifdef __cplusplus
}
#endif

#endif /* CWV_LINUX_INTERNAL_H */
