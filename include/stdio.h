#ifndef AICC_STDIO_H
#define AICC_STDIO_H

typedef struct __aicc_file FILE;

extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;

int printf(char *fmt, ...);
int fprintf(FILE *fp, char *fmt, ...);
int putchar(int c);
int puts(char *s);

FILE *fopen(char *path, char *mode);
int fclose(FILE *fp);
long fread(void *buf, long size, long count, FILE *fp);

#endif
