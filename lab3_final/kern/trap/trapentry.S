#include <riscv.h>

/* ----------------------------------------------------------------------------
 * 环境兼容：本机 binutils 已移除 CSR 的旧别名 `sbadaddr`，它的正式名字是
 * `stval`（编号 0x143）。这里用宏做一次等价替换，好处是下面提供的 SAVE_ALL
 * 一个字符都不用改（题目要求不得修改 SAVE_ALL）。
 * -------------------------------------------------------------------------- */
#define sbadaddr stval

    .macro SAVE_ALL

    csrw sscratch, sp

    addi sp, sp, -36 * REGBYTES
    # save x registers
    STORE x0, 0*REGBYTES(sp)
    STORE x1, 1*REGBYTES(sp)
    STORE x3, 3*REGBYTES(sp)
    STORE x4, 4*REGBYTES(sp)
    STORE x5, 5*REGBYTES(sp)
    STORE x6, 6*REGBYTES(sp)
    STORE x7, 7*REGBYTES(sp)
    STORE x8, 8*REGBYTES(sp)
    STORE x9, 9*REGBYTES(sp)
    STORE x10, 10*REGBYTES(sp)
    STORE x11, 11*REGBYTES(sp)
    STORE x12, 12*REGBYTES(sp)
    STORE x13, 13*REGBYTES(sp)
    STORE x14, 14*REGBYTES(sp)
    STORE x15, 15*REGBYTES(sp)
    STORE x16, 16*REGBYTES(sp)
    STORE x17, 17*REGBYTES(sp)
    STORE x18, 18*REGBYTES(sp)
    STORE x19, 19*REGBYTES(sp)
    STORE x20, 20*REGBYTES(sp)
    STORE x21, 21*REGBYTES(sp)
    STORE x22, 22*REGBYTES(sp)
    STORE x23, 23*REGBYTES(sp)
    STORE x24, 24*REGBYTES(sp)
    STORE x25, 25*REGBYTES(sp)
    STORE x26, 26*REGBYTES(sp)
    STORE x27, 27*REGBYTES(sp)
    STORE x28, 28*REGBYTES(sp)
    STORE x29, 29*REGBYTES(sp)
    STORE x30, 30*REGBYTES(sp)
    STORE x31, 31*REGBYTES(sp)

    # get sr, epc, badvaddr, cause
    # Set sscratch register to 0, so that if a recursive exception
    # occurs, the exception vector knows it came from the kernel
    csrrw s0, sscratch, x0
    csrr s1, sstatus
    csrr s2, sepc
    csrr s3, sbadaddr
    csrr s4, scause

    STORE s0, 2*REGBYTES(sp)
    STORE s1, 32*REGBYTES(sp)
    STORE s2, 33*REGBYTES(sp)
    STORE s3, 34*REGBYTES(sp)
    STORE s4, 35*REGBYTES(sp)
    .endm

    .macro RESTORE_ALL

    # ------------------------------------------------------------------
    # 与 SAVE_ALL 严格对应：trapframe 的 36 个槽位依次是
    #   x0..x31（槽号 = 寄存器号）、sstatus(32)、sepc(33)、badvaddr(34)、scause(35)
    # ------------------------------------------------------------------

    # 1) 先把 sstatus / sepc 写回 CSR。
    #    RISC-V 不能"内存 -> CSR"直接搬，必须先 LOAD 到通用寄存器再 csrw。
    #    这里借用 s1(x9)/s2(x18)：它们随后会从 trapframe 里被正确恢复，不会丢值。
    LOAD s1, 32*REGBYTES(sp)
    LOAD s2, 33*REGBYTES(sp)
    csrw sstatus, s1
    csrw sepc, s2

    # 2) 恢复通用寄存器。
    #    x0 硬连线为 0，不必恢复；x2(sp) 必须留到最后（见下）。
    LOAD x1, 1*REGBYTES(sp)
    LOAD x3, 3*REGBYTES(sp)
    LOAD x4, 4*REGBYTES(sp)
    LOAD x5, 5*REGBYTES(sp)
    LOAD x6, 6*REGBYTES(sp)
    LOAD x7, 7*REGBYTES(sp)
    LOAD x8, 8*REGBYTES(sp)
    LOAD x9, 9*REGBYTES(sp)
    LOAD x10, 10*REGBYTES(sp)
    LOAD x11, 11*REGBYTES(sp)
    LOAD x12, 12*REGBYTES(sp)
    LOAD x13, 13*REGBYTES(sp)
    LOAD x14, 14*REGBYTES(sp)
    LOAD x15, 15*REGBYTES(sp)
    LOAD x16, 16*REGBYTES(sp)
    LOAD x17, 17*REGBYTES(sp)
    LOAD x18, 18*REGBYTES(sp)
    LOAD x19, 19*REGBYTES(sp)
    LOAD x20, 20*REGBYTES(sp)
    LOAD x21, 21*REGBYTES(sp)
    LOAD x22, 22*REGBYTES(sp)
    LOAD x23, 23*REGBYTES(sp)
    LOAD x24, 24*REGBYTES(sp)
    LOAD x25, 25*REGBYTES(sp)
    LOAD x26, 26*REGBYTES(sp)
    LOAD x27, 27*REGBYTES(sp)
    LOAD x28, 28*REGBYTES(sp)
    LOAD x29, 29*REGBYTES(sp)
    LOAD x30, 30*REGBYTES(sp)
    LOAD x31, 31*REGBYTES(sp)

    # 3) 最后恢复 sp：整个过程都要拿 sp 当基址读 trapframe，
    #    一旦提前改写，后面所有 LOAD 都会取到错误地址。
    LOAD x2, 2*REGBYTES(sp)

    .endm

    .globl __alltraps
    .align(2)
__alltraps:
    SAVE_ALL

    # 建立汇编入口与 C 函数 trap(struct trapframe *tf) 的调用关系：
    # SAVE_ALL 之后 sp 正好指向 trapframe 的首地址，按 RISC-V 调用约定
    # 第一个参数放 a0，所以 mv a0, sp 即可。
    mv a0, sp
    jal trap

    # sp should be the same as before "jal trap"
    # trap() 是普通 C 函数，返回后 sp 未变，可以直接进入恢复流程。

    .globl __trapret
__trapret:
    RESTORE_ALL
    # return from supervisor call
    sret
