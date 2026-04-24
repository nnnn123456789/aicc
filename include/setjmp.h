#ifndef AICC_SETJMP_H
#define AICC_SETJMP_H

// On arm64 Darwin jmp_buf is 14 callee-saved x-regs + fp + lr + sp + pc
// + 8 callee-saved d-regs = 26 longs (208 bytes). aicc headroom: 64.
typedef long jmp_buf[64];

int  setjmp(jmp_buf env);
void longjmp(jmp_buf env, int val);

#endif
