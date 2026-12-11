/* cwv_forced_exit.h - the always-available way out.
 *
 * Every build needs a way to quit that does not depend on the page, the menu
 * page, or the JS engine.  On Wii there is no OS-level quit at all, and on
 * every console a hung page must never leave the user reaching for the power
 * switch.  This is the small piece of the old CWMenu that stays in the core:
 * a drawn button, hit-tested against pointer input, with no menu system
 * behind it.
 *
 * IMPORTANT - where it belongs on screen (David, 2026-12-11): it is a menu
 * control, not a page control.  Nothing here draws over the page: a port arms
 * it only while its menu is open, and disarms it when the menu closes.  The
 * native CWMenu draws its own Exit button and keeps doing so; this module is
 * the cut-down replacement for the era when the menu is an HTML page, so a
 * broken menu page still leaves a way out.  It must never be armed while the
 * user is simply browsing.
 *
 * The port owns the decision to arm it (menu open, menu page failed) and the
 * actual quit.  This module only draws, hit-tests and reports.
 */
#ifndef CWV_FORCED_EXIT_H
#define CWV_FORCED_EXIT_H

#ifdef __cplusplus
extern "C" {
#endif

/* Arm or disarm.  Armed, the button is drawn every frame at the bottom right
 * of the given viewport.  Safe to call every frame. */
void cwv_forced_exit_arm(int screen_width, int screen_height);
void cwv_forced_exit_disarm(void);
int  cwv_forced_exit_armed(void);

/* Draw the button.  Call after the page is drawn, before presenting. */
void cwv_forced_exit_draw(void);

/* Pointer input in screen coordinates.  Returns 1 when the press lands on the
 * button, so the port can quit (or open its confirmation).  `down` 1 = press,
 * 0 = release; activation happens on release over the button, like a real
 * control. */
int  cwv_forced_exit_pointer(int x, int y, int down);

/* Keyboard/gamepad activation: 1 when the caller should quit.  Ports map a
 * chord (the menu chord's fallback) onto this. */
int  cwv_forced_exit_activate(void);

#ifdef __cplusplus
}
#endif

#endif /* CWV_FORCED_EXIT_H */
