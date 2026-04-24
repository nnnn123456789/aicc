#ifndef AICC_UNISTD_H
#define AICC_UNISTD_H

#include <stddef.h>

typedef int pid_t;

pid_t fork(void);
int   execlp(char *file, char *arg0, ...);
int   close(int fd);
int   unlink(char *path);
int   _exit(int status);
int   isatty(int fd);

#endif
