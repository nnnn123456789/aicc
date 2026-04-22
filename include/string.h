#ifndef AICC_STRING_H
#define AICC_STRING_H

#include <stddef.h>

long strlen(char *s);
int strcmp(char *a, char *b);
int strncmp(char *a, char *b, long n);
int memcmp(void *a, void *b, long n);
void *memcpy(void *dst, void *src, long n);
void *memset(void *dst, int c, long n);
char *strcpy(char *dst, char *src);
char *strcat(char *dst, char *src);
char *strchr(char *s, int c);
char *strrchr(char *s, int c);
char *strdup(char *s);
char *strndup(char *s, long n);

#endif
