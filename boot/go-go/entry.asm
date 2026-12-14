; keshOS — Cookie
; ──────────────────────────────────────────────
; Author: Danila_Dev13
; Email: dansensey13@gmail.com
; Contact: daniladev13@gmail.com
;
; Copyright (c) 2026 SneakDeak Technologies
; ──────────────────────────────────────────────
;

bits 64
section .text
global enter_kernel
global jump_to_kernel
extern start_processors

enter_kernel:
    cli
    cld
    mov r10, rcx
    mov r11, rdx
    mov rcx, 0xc0000080
    rdmsr
    or eax, 1 << 11
    wrmsr
    mov rcx, r10
    mov rdx, r11
    mov r11, cr4
    and r11, ~(1 << 7)
    mov cr4, r11
    mov r11, 0xffff800000000000
    lea rax, [rel .high]
    add rax, r11
    mov cr3, rcx
    jmp rax
.high:
    mov rsp, rdx
    sub rsp, 32
    mov rdx, rcx
    mov rcx, r8
    mov r8, r9
    call start_processors
    ud2

jump_to_kernel:
    mov rsp, rcx
    xor ebp, ebp
    push rbp
    jmp rdx

section .rdata
global ap_image_start
global ap_image_end
ap_image_start:
    incbin "ap.bin"
ap_image_end:


; ──────────────────────────────────────────────
; End of file
;
; Developed by Danila_Dev13
; SneakDeak Technologies, 2026
; ──────────────────────────────────────────────
;
