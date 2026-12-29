@ Assembly half of the port core. All code here runs in ordinary user mode.
    .arm
    .align 2
    .text
    .macro fn name
    .global \name
    .type \name, %function
\name:
    .endm


@ Resume a saved register set (r0 = Regs*). PC bit 0 selects Thumb.
fn resume_regs
    ldr r2, [r0, #64]
    msr cpsr_f, r2
    ldr r3, [r0, #52]
    ldr r1, [r0, #60]
    str r1, [r3, #-4]!
    ldr lr, [r0, #56]
    mov sp, r3
    ldmia r0, {r0-r12}
    ldr pc, [sp], #4

@ Exception entry, on its own stack: r0 = exception info, r1 = Regs*.
fn trap_entry
    mov r4, r1
    bic sp, sp, #7
    bl plat_trap                    @ does not return if the fault is a real one
    mov r0, r4
    b resume_regs

@ Give a pending interrupt a chance, then return to lr. Keeps every register.
fn poll_point
    push {r0}
    mov r0, #0
@ From a stub: r0 = Site*, the real r0 is on the stack. Same as a caught access, without the kernel.
fn soft_entry
    push {r1}
    ldr r1, =soft_regs
    str r2, [r1, #8]
    add r1, r1, #12
    stmia r1, {r3-r12}
    sub r4, r1, #12
    ldr r2, [sp], #4
    str r2, [r4, #4]
    ldr r2, [sp], #4
    str r2, [r4]
    str sp, [r4, #52]
    str lr, [r4, #56]
    mrs r2, cpsr
    str r2, [r4, #64]
    ldr sp, =soft_stack_top
    mov r1, r0
    mov r0, r4
    bl soft_trap
    mov r0, r4
    b resume_regs

@ Interrupt entry: running on the game's interrupt stack.
fn irq_stub
    bl irq_main
    b resume_regs

@ --- Replacements for the game's own OS routines ---
fn os_irq_disable                   @ returns the old mask, clobbers r0-r1 like the original
    ldr r1, =core_mask
    mov r0, #0x80
    swp r0, r0, [r1]
    bx lr
fn os_irq_enable
    mov r0, #0
fn os_irq_restore                   @ clobbers r0-r2 like the original
    ldr r1, =core_mask
    and r2, r0, #0x80
    swp r0, r2, [r1]
    cmp r2, #0
    bxne lr
    ldr r1, =core_kick
    ldr r1, [r1]
    cmp r1, #0
    bxeq lr
    b poll_point
fn os_mode
    ldr r0, =core_mode
    ldr r0, [r0]
    bx lr
fn os_wait_irq
    push {r4, lr}
    bl wait_irq
    mov r0, #0
    pop {r4, lr}
    b poll_point
fn os_icache
    push {r4, lr}
    bl core_icache
    pop {r4, pc}
fn os_dtcm
    ldr r0, =0x027E0000
    bx lr

@ int OS_SaveContext(ctx): returns 0 now, and 1 when the thread is resumed later.
fn os_save_context
    push {r0, lr}
    bl math_save
    pop {r0, lr}
    mrs r1, cpsr
    and r1, r1, #0xF8000000
    orr r1, r1, #0x1F
    ldr r2, =core_mask
    ldr r2, [r2]
    orr r1, r1, r2
    str r1, [r0]
    mov r1, #1
    str r1, [r0, #4]
    add r1, r0, #0x14
    stmia r1, {r4-r12}
    str sp, [r0, #0x38]
    str lr, [r0, #0x3C]
    ldr r1, =1f + 4
    str r1, [r0, #0x40]
    mov r0, #0
1:  bx lr
fn os_load_context
    ldr sp, =load_stack_top
    bl load_context
    b resume_regs

@ Inside the game's card read loop: r1 = card address, r8 = destination page.
fn fast_card_page
    mov r0, r1
    mov r1, r8
    bl card_page
    ldr pc, =0x0211E394

@ The game's "draw a round shadow here" (Thumb, 020AC23C: r0 = place, r1 = size 2-4) starts with a jump to this.
fn shadow_hook
    push {r0, r1, r4, lr}
    bl sky_shadows
    pop {r0, r1, r4, lr}
@ then the original
    ldr r3, =shadow_start
    bx r3
    .thumb
    .thumb_func
shadow_start:                       @ its first four instructions, which the jump replaced
    push {r4, r5, lr}
    sub sp, #12
    mov r5, r0
    mov r4, r1
    ldr r3, =0x020AC245
    bx r3
    .ltorg
    .arm
    .align 2

@ In the player's input step, where a held direction becomes a strength and an angle: r4 = player, r5 = running.
fn stick_hook
    push {r3, lr}
    mov r0, r4
    mov r1, r5
    bl stick_walk
    mov r5, r0
    pop {r3, lr}
    bx lr

@ call_on(function, argument): run it on a large stack of its own (the game's stacks are tiny). Never nested.
fn call_on
    push {r4, lr}
    mov r4, sp
    ldr sp, =big_stack_top
    mov r2, r0
    mov r0, r1
    blx r2
    mov sp, r4
    pop {r4, pc}

@ Start the game: r0 = entry, r1 = stack.
fn enter_game
    mov sp, r1
    mov lr, #0
    bx r0
    .ltorg

    .bss
    .align 3
    .space 0x400
load_stack_top:
soft_regs:
    .space 72
    .space 0x2000
soft_stack_top:
    .space 0x10000
big_stack_top:

    .text
    .align 2
@ Stacks of fruit (fruit.c). A routine of the game starts with a jump here; the C function answers, or says -1: then the original.
    .macro game_hook name, answer, back, a, b, c, d
fn \name
    push {r0-r3, ip, lr}
    mov r3, sp
    bl \answer
    cmn r0, #1
    bne hook_answered
    pop {r0-r3, ip, lr}
    ldr r3, =\name\()_start
    bx r3
    .thumb
    .thumb_func
\name\()_start:                     @ its first four instructions, which the jump replaced
    \a
    \b
    \c
    \d
    ldr r3, =\back
    bx r3
    .ltorg
    .arm
    .align 2
    .endm
hook_answered:
    add sp, sp, #20
    pop {pc}
    game_hook price_hook, fruit_price, 0x0204BE79, "push {r4, lr}", "sub sp, #16", "mov r4, r0", "add r0, sp, #0"
    game_hook use_hook, fruit_use, 0x02296FC1, "push {r4, lr}", "sub sp, #8", "mov r1, r0", "add r1, #0xB1"
    game_hook do_hook, fruit_do, 0x02296DC5, "push {lr}", "sub sp, #4", "add r0, sp, #0", "strh r2, [r0]"
    game_hook left_hook, fruit_left, 0x02296E79, "push {r4-r7, lr}", "sub sp, #12", "mov r7, r0", "mov r5, r1"
    game_hook put_hook, fruit_put, 0x02297361, "push {r4, r5, lr}", "sub sp, #4", "mov r5, r0", "mov r4, r2"
@ This one is handed something in r3 too, so its jump is longer: six instructions.
fn merge_hook
    push {r0-r3, ip, lr}
    mov r3, sp
    bl fruit_merge
    cmn r0, #1
    bne hook_answered
    pop {r0-r3, ip, lr}
    push {r4-r7, lr}
    sub sp, sp, #12
    mov r7, r1
    mov r5, r3
    cmp r2, #0
    ldrne r3, =0x022969D1
    ldreq r3, =0x022969C9
    bx r3
    .ltorg
