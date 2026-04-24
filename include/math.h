#ifndef AICC_MATH_H
#define AICC_MATH_H

// Minimal <math.h>. The declarations below cover the most common
// libm surface; aicc itself doesn't implement these functions —
// they come in at link time when you pass `-lm` to cc (on Darwin
// libm is usually implicit, so linking "just works").

double sin(double x);
double cos(double x);
double tan(double x);
double asin(double x);
double acos(double x);
double atan(double x);
double atan2(double y, double x);

double sinh(double x);
double cosh(double x);
double tanh(double x);

double exp(double x);
double exp2(double x);
double log(double x);
double log2(double x);
double log10(double x);
double log1p(double x);
double expm1(double x);

double pow(double x, double y);
double sqrt(double x);
double cbrt(double x);
double hypot(double x, double y);

double floor(double x);
double ceil(double x);
double round(double x);
double trunc(double x);
double fabs(double x);
double fmod(double x, double y);
double remainder(double x, double y);
double copysign(double x, double y);
double nextafter(double x, double y);

double frexp(double x, int *exp);
double ldexp(double x, int exp);
double modf(double x, double *iptr);

int   isnan(double x);
int   isinf(double x);
int   isfinite(double x);

// float-precision variants.
float sinf(float x);
float cosf(float x);
float tanf(float x);
float sqrtf(float x);
float powf(float x, float y);
float fabsf(float x);
float floorf(float x);
float ceilf(float x);

// Commonly-used constants.
#define M_PI        3.14159265358979323846
#define M_E         2.71828182845904523536
#define M_SQRT2     1.41421356237309504880
#define M_LN2       0.69314718055994530942
#define M_LN10      2.30258509299404568402
#define HUGE_VAL    (1.0 / 0.0)
#define INFINITY    (1.0 / 0.0)
#define NAN         (0.0 / 0.0)

#endif
