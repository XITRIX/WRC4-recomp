/* WRC4 standalone portability helpers for upstream F3DAudio.c.
 * This is not FAudio's internal header. No mixer or platform backend is needed.
 */
#ifndef WRC4_F3DAUDIO_PORTABILITY_H
#define WRC4_F3DAUDIO_PORTABILITY_H
#include <assert.h>
#include <math.h>
#include <string.h>
#define FAUDIO_E_INVALID_CALL 0x88960001u
#define FAudio_assert assert
#define FAudio_acosf acosf
#define FAudio_atan2f atan2f
#define FAudio_cosf cosf
#define FAudio_fabsf fabsf
#define FAudio_sinf sinf
#define FAudio_sqrtf sqrtf
#define FAudio_max(a,b) ((a) > (b) ? (a) : (b))
#define FAudio_clamp(value,lo,hi) fminf(fmaxf((value),(lo)),(hi))
#define FAudio_zero(destination,size) memset((destination),0,(size))
#define ALIGN(type,alignment) type __attribute__((aligned(alignment)))
#endif
