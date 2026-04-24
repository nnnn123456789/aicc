#ifndef AICC_STDDEF_H
#define AICC_STDDEF_H

typedef long size_t;
typedef long ssize_t;
typedef long ptrdiff_t;
typedef int  wchar_t;

#define NULL 0

// The classic offsetof encoding works because aicc folds a
// pointer-arithmetic chain rooted at the null pointer to its
// integer byte offset at codegen time.
#define offsetof(T, m) ((size_t)&(((T *)0)->m))

#endif
