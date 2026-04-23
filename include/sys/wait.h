#ifndef AICC_SYS_WAIT_H
#define AICC_SYS_WAIT_H

#include <unistd.h>

pid_t waitpid(pid_t pid, int *status, int options);

// Darwin packs status so that the low byte is the exit code or
// signal number. WIFEXITED is true when bits 0..6 are zero.
#define WIFEXITED(s)   ((((s) & 127) == 0))
#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define WIFSIGNALED(s) ((((s) & 127) != 0) && ((s) & 127) != 127)
#define WTERMSIG(s)    ((s) & 127)

#endif
