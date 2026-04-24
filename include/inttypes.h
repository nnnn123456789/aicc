#ifndef AICC_INTTYPES_H
#define AICC_INTTYPES_H

#include <stdint.h>

// printf / scanf format-string macros. aicc stays on LP64 so the
// 64-bit and `long`-sized variants use `l` and the 32-bit ones
// plain. `i` duplicates `d` as the standard requires.
#define PRId8  "d"
#define PRIi8  "i"
#define PRIu8  "u"
#define PRIx8  "x"
#define PRIX8  "X"
#define PRId16 "d"
#define PRIi16 "i"
#define PRIu16 "u"
#define PRIx16 "x"
#define PRIX16 "X"
#define PRId32 "d"
#define PRIi32 "i"
#define PRIu32 "u"
#define PRIx32 "x"
#define PRIX32 "X"
#define PRId64 "ld"
#define PRIi64 "li"
#define PRIu64 "lu"
#define PRIx64 "lx"
#define PRIX64 "lX"
#define PRIdPTR "ld"
#define PRIiPTR "li"
#define PRIuPTR "lu"
#define PRIxPTR "lx"
#define PRIXPTR "lX"

#define SCNd8  "hhd"
#define SCNi8  "hhi"
#define SCNu8  "hhu"
#define SCNd16 "hd"
#define SCNi16 "hi"
#define SCNu16 "hu"
#define SCNd32 "d"
#define SCNi32 "i"
#define SCNu32 "u"
#define SCNd64 "ld"
#define SCNi64 "li"
#define SCNu64 "lu"
#define SCNdPTR "ld"
#define SCNiPTR "li"
#define SCNuPTR "lu"

#endif
