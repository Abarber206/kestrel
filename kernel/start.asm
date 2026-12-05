; Kestrel OS - kernel entry point (loaded at 0x100000)
; Stage 2 jumps here in 32-bit protected mode with EBX = boot info.
bits 32

section .text.start
global _start
extern kmain
extern __bss_start, __bss_end

_start:
    cli
    mov esp, stack_top
    mov esi, ebx                ; keep boot info pointer

    ; zero .bss (it is not stored in the kernel image)
    mov edi, __bss_start
    mov ecx, __bss_end
    sub ecx, edi
    xor eax, eax
    cld
    rep stosb

    push esi
    call kmain
.hang:
    cli
    hlt
    jmp .hang

section .bss
align 16
global stack_top
stack_bottom:
    resb 65536
stack_top:
