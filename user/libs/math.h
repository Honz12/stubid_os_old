#ifndef STUBID_MATH_H
#define STUBID_MATH_H

#define M_E        2.7182818284590452354
#define M_PI       3.14159265358979323846
#define M_PI_2     1.57079632679489661923
#define M_PI_4     0.78539816339744830962
#define M_SQRT2    1.41421356237309504880

static inline double fabs(double x){ return x < 0.0 ? -x : x; }
static inline float fabsf(float x){ return x < 0.0f ? -x : x; }
static inline double fmin(double a,double b){ return a<b?a:b; }
static inline double fmax(double a,double b){ return a>b?a:b; }
static inline float fminf(float a,float b){ return a<b?a:b; }
static inline float fmaxf(float a,float b){ return a>b?a:b; }

static inline float sqrtf(float x){ return __builtin_sqrtf(x); }
static inline double sqrt(double x){ return __builtin_sqrt(x); }

#endif
