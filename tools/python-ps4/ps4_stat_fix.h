#ifndef PS4_STAT_FIX_H
#define PS4_STAT_FIX_H

/* The PS4 kernel writes FreeBSD's 120-byte stat with a 16-bit st_mode.
 * The OpenOrbis v0.5.4 release asset still declares mode_t as 32 bits,
 * which shifts st_size onto the kernel's st_blocks field.  This prefix
 * header is used only when building CPython (C, no libc++ ABI). */
#ifndef __ASSEMBLER__
#define __NEED_mode_t
typedef unsigned short mode_t;
#define __DEFINED_mode_t
#endif

#endif
