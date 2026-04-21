#ifndef AICC_STDARG_H
#define AICC_STDARG_H

// On Darwin/arm64 every variadic argument is passed on the stack in an
// 8-byte slot; a va_list is just a pointer walking that slot array.
typedef char *va_list;

// va_start, va_arg, va_end are recognised directly by aicc and do not
// actually need macro definitions here. Including stdarg.h is still
// useful for the typedef.

#endif
