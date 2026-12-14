; keshOS — Cookie
; ──────────────────────────────────────────────
; Author: Danila_Dev13
; Email: dansensey13@gmail.com
; Contact: daniladev13@gmail.com
;
; Copyright (c) 2026 SneakDeak Technologies
; ──────────────────────────────────────────────
;

bits 16
org 0

start:
    jmp short real_entry
    times 8 - ($ - $$) db 0
root: dd 0
gdtr: dw gdt_end - gdt - 1
      dd gdt
protected_target: dd protected_entry
                  dw 0x08
long_target: dd long_entry
             dw 0x18
align 8
stack_top: dq 0
processor: dq 0
ready: dd 0

real_entry:
    cli
    cld
    mov ax, cs
    mov ds, ax
    mov ss, ax
    movzx ebx, ax
    shl ebx, 4
    lgdt [gdtr]
    mov eax, cr0
    and eax, ~((1 << 30) | (1 << 29) | (1 << 3) | (1 << 2))
    or eax, 1
    mov cr0, eax
    jmp dword far [protected_target]

bits 32
protected_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov eax, cr4
    or eax, 1 << 5
    mov cr4, eax
    mov eax, [ebx + root]
    mov cr3, eax
    mov ecx, 0xc0000080
    rdmsr
    or eax, (1 << 8) | (1 << 11)
    wrmsr
    mov eax, cr0
    or eax, (1 << 31) | (1 << 16)
    mov cr0, eax
    jmp far [ebx + long_target]

bits 64
long_entry:
    lea rax, [rel high_entry]
    mov rdx, 0xffff800000000000
    add rax, rdx
    jmp rax
high_entry:
    mov rsp, [rel stack_top]
    xor ebp, ebp
    mov rdi, [rel processor]
    push rbp
    mov dword [rel ready], 1
.wait:
    pause
    mov rax, [rdi + 16]
    test rax, rax
    jz .wait
    jmp rax

align 8
gdt:
    dq 0
    dq 0x00cf9b000000ffff
    dq 0x00cf93000000ffff
    dq 0x00af9b000000ffff
gdt_end:


; ──────────────────────────────────────────────
; End of file
;
; Developed by Danila_Dev13
; SneakDeak Technologies, 2026
; ──────────────────────────────────────────────
;
