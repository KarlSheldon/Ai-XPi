.section .text
.align 11
.global aarch64_vectors
.extern aarch64_exc_handler

.macro VEC_STUB num
.align 7
    stp     x0,  x1,  [sp, #-32]!
    mov     x0, #\num
    mrs     x1, elr_el1
    bl      aarch64_exc_handler
    ldp     x0,  x1,  [sp], #32
    eret
.endm

aarch64_vectors:
    VEC_STUB 0
    VEC_STUB 1
    VEC_STUB 2
    VEC_STUB 3
    VEC_STUB 4
    VEC_STUB 5
    VEC_STUB 6
    VEC_STUB 7
    VEC_STUB 8
    VEC_STUB 9
    VEC_STUB 10
    VEC_STUB 11
    VEC_STUB 12
    VEC_STUB 13
    VEC_STUB 14
    VEC_STUB 15
