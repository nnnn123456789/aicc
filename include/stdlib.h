#ifndef AICC_STDLIB_H
#define AICC_STDLIB_H

#include <stddef.h>

void *malloc(long size);
void *calloc(long count, long size);
void *realloc(void *p, long size);
void free(void *p);
void exit(int code);

long strtol(char *str, char **end, int base);
double strtod(char *str, char **end);
int atoi(char *s);
int mkstemps(char *tmpl, int suffixlen);
char *getenv(char *name);
#endif
