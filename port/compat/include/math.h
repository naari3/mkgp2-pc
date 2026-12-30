/* PC replacement for include/libc/math.h: same declarations; the inlined MSL
 * sqrtf is a function of the port with the console's arithmetic, and sin and
 * the like are renamed by gekko_math.h. Keep in step with
 * include/libc/math.h when upstream changes it. */
#ifndef _MATH_H_
#define _MATH_H_

#define M_PI 3.14159265358979323846f

#define NAN       (0.0f / 0.0f)
#define HUGE_VALF (1.0f / 0.0f)
#define INFINITY  (1.0f / 0.0f)

double fabs(double x);
double sin(double x);
double cos(double x);

float sinf(float x);
float cosf(float x);
float tanf(float x);
float acosf(float x);
float powf(float base, float exponent);

double ldexp(double x, int exp);

double scalbn(double x, int n);

double copysign(double x, double y);

#ifdef __MWERKS__
#pragma cplusplus on
#endif

double floor(double x);

/* the MSL inline function (frsqrte and three Newton steps with fused
 * multiply-adds): gekko_math.c */
#define sqrtf mkgp2pc_sqrtf
/* upstream declares `float sqrt(float)` here for GXDraw.o only; the name
 * would clash with the real double sqrt, so it is renamed on PC. */
#define sqrt_f32 mkgp2pc_sqrtf

#ifdef __MWERKS__
#define fabs(x) __fabs(x)
#define fabsf(x) __fabsf(x)
#else
double fabs(double x);
float fabsf(float x);
#endif

long __fpclassifyf(float x);
long __fpclassifyd(double x);

#define FP_NAN       1
#define FP_INFINITE  2
#define FP_ZERO      3
#define FP_NORMAL    4
#define FP_SUBNORMAL 5

#define fpclassify(x) (sizeof(x) == sizeof(float) ? __fpclassifyf((float)(x)) : __fpclassifyd((double)(x)))
#define isfinite(x) ((fpclassify(x) > FP_INFINITE))

static inline float fmodf(float x, float m)
{
    float a = fabsf(m);
    float b = fabsf(x);
    if (a > b)
        return x;
    else
    {
        long long c = (long long)(x / m);
        return x - m * c;
    }
}

#ifdef __MWERKS__
#pragma cplusplus reset
#endif

#endif
