; Kestrel C library: setjmp and longjmp
bits 32
section .text
global setjmp, longjmp

setjmp:                     ; int setjmp(jmp_buf env)
    mov eax, [esp + 4]
    mov [eax], ebx
    mov [eax + 4], esi
    mov [eax + 8], edi
    mov [eax + 12], ebp
    lea ecx, [esp + 4]      ; the stack as it will be after we return
    mov [eax + 16], ecx
    mov ecx, [esp]          ; where to return to
    mov [eax + 20], ecx
    xor eax, eax
    ret

longjmp:                    ; void longjmp(jmp_buf env, int val)
    mov edx, [esp + 4]
    mov eax, [esp + 8]
    test eax, eax
    jnz .ok
    inc eax                 ; longjmp(env, 0) returns 1
.ok:
    mov ebx, [edx]
    mov esi, [edx + 4]
    mov edi, [edx + 8]
    mov ebp, [edx + 12]
    mov esp, [edx + 16]
    jmp [edx + 20]
