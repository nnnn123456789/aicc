#ifndef AICC_STDIO_H
#define AICC_STDIO_H

#include <stddef.h>

typedef struct __aicc_file FILE;

// Darwin's real libc symbols. The stderr/stdout/stdin names that user
// code writes become macros expanding to these.
extern FILE *__stdinp;
extern FILE *__stdoutp;
extern FILE *__stderrp;
#define stdin  __stdinp
#define stdout __stdoutp
#define stderr __stderrp

int printf(char *fmt, ...);
int fprintf(FILE *fp, char *fmt, ...);
int sprintf(char *buf, char *fmt, ...);
int snprintf(char *buf, long size, char *fmt, ...);
int vprintf(char *fmt, char *ap);
int vfprintf(FILE *fp, char *fmt, char *ap);
int vsnprintf(char *buf, long size, char *fmt, char *ap);
int sscanf(char *s, char *fmt, ...);
int putchar(int c);
int puts(char *s);

FILE *fopen(char *path, char *mode);
FILE *freopen(char *path, char *mode, FILE *fp);
int fclose(FILE *fp);
int fflush(FILE *fp);
long fread(void *buf, long size, long count, FILE *fp);
int fseek(FILE *fp, long off, int whence);
long ftell(FILE *fp);
void perror(char *msg);

#endif
