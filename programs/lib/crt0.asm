; Kestrel programs - startup code
; The kernel starts us with esp -> [argc][argv0][argv1]...[0][strings]
bits 32
section .text.start
global _start
extern main, exit

_start:
    ; FPU: round to double precision, so arithmetic matches other machines (and
    ; JavaScript's numbers); all exceptions masked; round to nearest
    push dword 0x027F
    fldcw [esp]
    add esp, 4
    mov eax, [esp]          ; argc
    lea ebx, [esp + 4]      ; argv
    push ebx
    push eax
    call main
    push eax
    call exit
.hang:
    jmp .hang
