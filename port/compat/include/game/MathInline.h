/* PC replacement for include/game/MathInline.h: MSL's inlined sqrtf with the
 * console's fused multiply-adds (port/compat/gekko_math.c). Keep in step with
 * the original when upstream changes it. */
#ifndef GAME_MATHINLINE_H
#define GAME_MATHINLINE_H

#define sqrtf mkgp2pc_sqrtf

#endif
