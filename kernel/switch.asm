; Kestrel OS - task switching
bits 32
section .text

; void task_switch(uint32_t *old_esp, uint32_t new_esp)
; Saves the callee-saved registers on the current kernel stack, stores the
; stack pointer in *old_esp, then resumes the task whose stack is new_esp.
global task_switch
task_switch:
    mov eax, [esp + 4]
    mov edx, [esp + 8]
    push ebp
    push ebx
    push esi
    push edi
    mov [eax], esp
    mov esp, edx
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

; A new user program's first switch "returns" here, with an iret frame
; (eip, cs, eflags, esp, ss) waiting on the stack: drop to ring 3.
global user_enter
user_enter:
    mov ax, 0x23
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    iret
