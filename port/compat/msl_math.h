/* Force-included in front of the C library's maths (src/MSL_C/math) when
 * link_census.py compiles it for the host: the functions keep apart from the
 * host library's by their names, and the CPU's own instructions are the
 * port's. */
#ifndef MKGP2PC_MSL_MATH_H
#define MKGP2PC_MSL_MATH_H
#define sin mkgp2pc_sin
#define cos mkgp2pc_cos
#define tan mkgp2pc_tan
#define asin mkgp2pc_asin
#define acos mkgp2pc_acos
#define atan mkgp2pc_atan
#define atan2 mkgp2pc_atan2
#define fmod mkgp2pc_fmod
#define exp mkgp2pc_exp
#define log mkgp2pc_log
#define pow mkgp2pc_pow
#define floor mkgp2pc_floor
#define ldexp mkgp2pc_ldexp
#define copysign mkgp2pc_copysign
#define frexp mkgp2pc_frexp
#define __kernel_sin mkgp2pc_kernel_sin
#define __kernel_cos mkgp2pc_kernel_cos
#define __kernel_tan mkgp2pc_kernel_tan
#define __kernel_rem_pio2 mkgp2pc_kernel_rem_pio2
#define __ieee754_rem_pio2 mkgp2pc_ieee754_rem_pio2
#define __ieee754_atan2 mkgp2pc_ieee754_atan2
#define __ieee754_acos mkgp2pc_ieee754_acos
#define __ieee754_asin mkgp2pc_ieee754_asin
#define __ieee754_fmod mkgp2pc_ieee754_fmod
#define __ieee754_exp mkgp2pc_ieee754_exp
#define __ieee754_log mkgp2pc_ieee754_log
#define __ieee754_pow mkgp2pc_ieee754_pow
#define errno mkgp2pc_msl_errno
double mkgp2pc_frsqrte(double x);
#define __frsqrte(x) mkgp2pc_frsqrte(x)
#define __fabs(x) __builtin_fabs(x)
#endif
