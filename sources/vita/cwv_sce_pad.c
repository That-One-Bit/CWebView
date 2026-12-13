/* cwv_sce_pad.c - reserve the tail of the first loadable segment.
 *
 * vita-elf-create appends the SCE module block at the end of the first loadable
 * segment and needs about 3.7KB of free space there. When the executable grew
 * (adding core/cwv_gl.c was enough) the second segment started inside that
 * window and the tool aborted with "Cannot allocate 3764 bytes for SCE data at
 * end of segment 0; segment 1 overlaps".
 *
 * Growing the linker's page alignment to buy that room is not an option: it
 * makes libelf refuse to rewrite the ELF ("Layout error: overlapping
 * sections"). So instead this block reserves one page of read-only space with
 * page alignment, which ends exactly on a page boundary. Whatever follows it
 * therefore starts on a fresh page, and the SCE data always has a whole page to
 * sit in, no matter how much the code grows later.
 *
 * It costs 4KB of image and nothing at runtime. If a future toolchain starts
 * placing .scepad after .data instead of before it, the block becomes dead
 * weight rather than a hazard, and the overlap error would return with a clear
 * message; see HANDOFF.md before changing it.
 */
#if defined(__vita__)

const unsigned char cwv_sce_pad[4096]
    __attribute__((used, section(".scepad"), aligned(4096))) = { 0 };

#endif
