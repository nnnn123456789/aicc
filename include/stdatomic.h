#ifndef _STDATOMIC_H
#define _STDATOMIC_H

#include <stddef.h>
#include <stdint.h>

// aicc is single-threaded by design; atomics degrade to plain ops.
// The _Atomic qualifier is accepted by the parser but has no effect.

typedef enum {
    memory_order_relaxed = 0,
    memory_order_consume = 1,
    memory_order_acquire = 2,
    memory_order_release = 3,
    memory_order_acq_rel = 4,
    memory_order_seq_cst = 5,
} memory_order;

typedef _Bool              atomic_flag;
typedef _Bool              atomic_bool;
typedef char               atomic_char;
typedef signed char        atomic_schar;
typedef unsigned char      atomic_uchar;
typedef short              atomic_short;
typedef unsigned short     atomic_ushort;
typedef int                atomic_int;
typedef unsigned int       atomic_uint;
typedef long               atomic_long;
typedef unsigned long      atomic_ulong;
typedef long long          atomic_llong;
typedef unsigned long long atomic_ullong;
typedef size_t             atomic_size_t;
typedef ptrdiff_t          atomic_ptrdiff_t;
typedef intptr_t           atomic_intptr_t;
typedef uintptr_t          atomic_uintptr_t;

#define ATOMIC_VAR_INIT(v) (v)
#define ATOMIC_FLAG_INIT   0

#define atomic_init(p, v)   (*(p) = (v))
#define atomic_store(p, v)  (*(p) = (v))
#define atomic_load(p)      (*(p))
#define atomic_exchange(p, v) \
    ({ __typeof__(*(p)) _old = *(p); *(p) = (v); _old; })
#define atomic_compare_exchange_strong(p, expected, desired) \
    ({ int _ok = (*(p) == *(expected)); \
       if (_ok) *(p) = (desired); else *(expected) = *(p); _ok; })
#define atomic_compare_exchange_weak atomic_compare_exchange_strong

#define atomic_fetch_add(p, v) \
    ({ __typeof__(*(p)) _old = *(p); *(p) = _old + (v); _old; })
#define atomic_fetch_sub(p, v) \
    ({ __typeof__(*(p)) _old = *(p); *(p) = _old - (v); _old; })
#define atomic_fetch_or(p, v) \
    ({ __typeof__(*(p)) _old = *(p); *(p) = _old | (v); _old; })
#define atomic_fetch_and(p, v) \
    ({ __typeof__(*(p)) _old = *(p); *(p) = _old & (v); _old; })
#define atomic_fetch_xor(p, v) \
    ({ __typeof__(*(p)) _old = *(p); *(p) = _old ^ (v); _old; })

#define atomic_flag_test_and_set(p)     atomic_exchange((p), 1)
#define atomic_flag_clear(p)            atomic_store((p), 0)

#define atomic_thread_fence(order)      ((void)0)
#define atomic_signal_fence(order)      ((void)0)
#define atomic_is_lock_free(obj)        1

#define kill_dependency(y)              (y)

#endif
