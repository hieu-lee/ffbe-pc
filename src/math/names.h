// The math functions of the phone's C library get their own names next to those of Windows.
#include <stdint.h>
#define acos g_acos
#define acosf g_acosf
#define asin g_asin
#define asinf g_asinf
#define atan g_atan
#define atanf g_atanf
#define atan2 g_atan2
#define atan2f g_atan2f
#define cos g_cos
#define cosf g_cosf
#define sin g_sin
#define sinf g_sinf
#define tan g_tan
#define tanf g_tanf
#define sincos g_sincos
#define sincosf g_sincosf
#define exp g_exp
#define expf g_expf
#define exp2f g_exp2f
#define log g_log
#define logf g_logf
#define log10 g_log10
#define log10f g_log10f
#define pow g_pow
#define powf g_powf
#define hidden
#define weak __attribute__((__weak__))
#define weak_alias(old, new)
