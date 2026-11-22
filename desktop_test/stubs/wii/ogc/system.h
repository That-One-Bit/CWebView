/* Mirrors libogc <ogc/system.h> for the Wii gate: only the pieces the port
 * uses.  SYS_RETURNTOMENU is the "back to the Wii Menu" reset type. */
#ifndef CWV_STUB_OGC_SYSTEM_H
#define CWV_STUB_OGC_SYSTEM_H
#define SYS_RETURNTOMENU 1
void SYS_ResetSystem(unsigned int reset, unsigned int r3, unsigned int r4);
#endif
