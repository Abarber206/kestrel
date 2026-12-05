; Kestrel OS - interrupt entry stubs
; Every stub pushes (error code, vector) and jumps to isr_common, which
; saves the CPU state as a `struct regs` and calls isr_handler(regs*).
; isr_handler returns the regs pointer to resume (lets a future
; scheduler switch tasks by returning a different stack).
bits 32
extern isr_handler

%macro ISR_NOERR 1
isr%1:
    push dword 0
    push dword %1
    jmp isr_common
%endmacro

%macro ISR_ERR 1
isr%1:
    push dword %1
    jmp isr_common
%endmacro

section .text

; CPU exceptions 0-31 (8, 10-14, 17, 21, 29, 30 push an error code)
ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

; hardware IRQs 0-15 -> vectors 32-47
%assign i 32
%rep 16
ISR_NOERR i
%assign i i+1
%endrep

; system calls from user programs
global isr128
ISR_NOERR 128

isr_common:
    pusha
    push ds
    push es
    push fs
    push gs
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    cld
    push esp                    ; struct regs *
    call isr_handler
    mov esp, eax                ; resume the frame we were given back
    pop gs
    pop fs
    pop es
    pop ds
    popa
    add esp, 8                  ; drop vector + error code
    iret

section .data
global isr_table
isr_table:
%assign i 0
%rep 48
    dd isr %+ i
%assign i i+1
%endrep
