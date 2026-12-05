; Kestrel programs - startup code
; The kernel starts us with esp -> [argc][argv0][argv1]...[0][strings]
bits 32
section .text.start
global _start
extern main, exit

_start:
    mov eax, [esp]          ; argc
    lea ebx, [esp + 4]      ; argv
    push ebx
    push eax
    call main
    push eax
    call exit
.hang:
    jmp .hang
