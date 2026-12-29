@ PC-bench platform: every platform call becomes an SVC the bench answers.
    .arm
    .text
    .macro call name num
    .global \name
    .type \name, %function
\name: svc #\num
    bx lr
    .endm
    call plat_sync_icache 0x70
    call plat_sync_code 0x70
    .global plat_check
plat_check: bx lr
    call plat_wait 0x71
    call plat_frames 0x72
    call plat_ticks 0x73
    call plat_clock 0x74
    call plat_log 0x75
    call plat_fail 0x76
    call plat_loaded 0x77
    call plat_save 0x78
    call plat_audio 0x79
    call plat_tween 0x7a
    .global _start
_start:
    bl core_load
    bl plat_loaded
    bl core_run
