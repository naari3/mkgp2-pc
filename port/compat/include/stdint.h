/* PC stand-in for <stdint.h>: the game's own include/libc/stdint.h only has
 * uintptr_t, and a unit that asks for the fixed-width names outside
 * Metrowerks gets them here, with the types of include/MSL_C/cstdint
 * (32 bits is `long`, as in the game's build; the port is a 32-bit program,
 * docs/port/64bit.md). */
#ifndef _STDINT_H_
#define _STDINT_H_

#include "MSL_C/cstdint"

#endif
