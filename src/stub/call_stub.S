/* Generic remote-call stub for the HS6621CG.
 *
 * Calls any function on the target with four register arguments and two
 * stack arguments, stores the return value, and stops at a breakpoint.
 * Every parameter sits in the literal pool and is patched by the debugger.
 *
 * Used to drive the stock firmware's own routines, e.g.
 *   lcd_set_window(x0,y0,x1,y1)                      @ 0x0042BEC4
 *   lcd_send(0x55000000, 0, mode, 0x2C, buf, len)    @ 0x0042BF30
 *   flash_read(0x53000000, 0, addr, buf, len)        @ 0x00109998
 */
    .syntax unified
    .thumb
    .text
    .global _start
_start:
    cpsid   i

    ldr     r0, p_done
    movs    r1, #0
    str     r1, [r0]            /* clear the done-marker first */

    ldr     r0, p_a0
    ldr     r1, p_a1
    ldr     r2, p_a2
    ldr     r3, p_a3
    ldr     r4, p_s0
    ldr     r5, p_s1
    ldr     r6, p_fn
    sub     sp, sp, #8
    str     r4, [sp]
    str     r5, [sp, #4]
    blx     r6
    add     sp, sp, #8

    ldr     r1, p_ret
    str     r0, [r1]            /* return value */
    ldr     r0, p_done
    ldr     r1, p_magic
    str     r1, [r0]
    bkpt    #0
1:  b       1b

    .align  2
p_a0:    .word 0
p_a1:    .word 0
p_a2:    .word 0
p_a3:    .word 0
p_s0:    .word 0
p_s1:    .word 0
p_fn:    .word 0
p_ret:   .word 0x200007F4
p_done:  .word 0x200007F0
p_magic: .word 0xD09E0002
