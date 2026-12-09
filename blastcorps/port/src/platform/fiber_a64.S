/* Fibers for the POSIX host layer on aarch64 (plat_host_posix.c): the context switch.  Bionic has no
 * ucontext functions (getcontext/makecontext/swapcontext), and libultra's threads only need the
 * callee-saved state of AAPCS64 switched, as Windows fibers do.
 *
 * HostCtx (plat_host_posix.c): x19..x28, x29 (fp), x30 (lr), sp, d8..d15: 21 words.
 *
 *   void host_ctx_switch(HostCtx *from, const HostCtx *to)   save into FROM, resume TO
 *   host_ctx_start                                            a new context's first lr: fn(arg)
 *                                                            with fn in x20, arg in x19 */
    .text
    .p2align 2
    .global host_ctx_switch
    .type host_ctx_switch, %function
host_ctx_switch:
    stp x19, x20, [x0, #0]
    stp x21, x22, [x0, #16]
    stp x23, x24, [x0, #32]
    stp x25, x26, [x0, #48]
    stp x27, x28, [x0, #64]
    stp x29, x30, [x0, #80]
    mov x9, sp
    str x9, [x0, #96]
    stp d8, d9, [x0, #104]
    stp d10, d11, [x0, #120]
    stp d12, d13, [x0, #136]
    stp d14, d15, [x0, #152]
    ldp x19, x20, [x1, #0]
    ldp x21, x22, [x1, #16]
    ldp x23, x24, [x1, #32]
    ldp x25, x26, [x1, #48]
    ldp x27, x28, [x1, #64]
    ldp x29, x30, [x1, #80]
    ldr x9, [x1, #96]
    mov sp, x9
    ldp d8, d9, [x1, #104]
    ldp d10, d11, [x1, #120]
    ldp d12, d13, [x1, #136]
    ldp d14, d15, [x1, #152]
    ret
    .size host_ctx_switch, . - host_ctx_switch

    .global host_ctx_start
    .type host_ctx_start, %function
host_ctx_start:
    mov x29, #0
    mov x30, #0
    mov x0, x19
    blr x20
    brk #0
    .size host_ctx_start, . - host_ctx_start

    .section .note.GNU-stack, "", %progbits
