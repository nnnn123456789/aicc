#ifndef AICC_STDLIB_H
#define AICC_STDLIB_H

#define NULL 0

void *malloc(long size);
void *calloc(long count, long size);
void *realloc(void *p, long size);
void free(void *p);
void exit(int code);

long strtol(char *str, char **end, int base);
int atoi(char *s);
#endif
