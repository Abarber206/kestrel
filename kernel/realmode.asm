; =====================================================================
;  Kestrel OS - BIOS call thunk
;  Lets the 32-bit kernel call a real-mode BIOS interrupt (used for
;  INT 13h disk access on real PCs, where the boot USB stick or AHCI
;  disk is only reachable through the BIOS).
;
;  Assembled as a flat binary and copied to 0x8000 at boot. The kernel
;  fills in `regs` and `intno`, then calls 0x8000. We switch off paging,
;  drop to 16-bit protected mode, then real mode, run the interrupt,
;  and climb back. The caller must have interrupts off and the PIC set
;  to the BIOS's layout.
; =====================================================================
bits 32
org 0x8000

start:
    jmp near realmode_call
    times 16-($-$$) db 0

regs:                           ; offset 16: must match struct bios_regs
r_eax:   dd 0
r_ebx:   dd 0
r_ecx:   dd 0
r_edx:   dd 0
r_esi:   dd 0
r_edi:   dd 0
r_ebp:   dd 0
r_ds:    dw 0
r_es:    dw 0
r_flags: dd 0
intno:   db 0                   ; offset 52
    align 4
saved_esp: dd 0
saved_cr0: dd 0
saved_cr3: dd 0
k_gdtr:    dw 0
           dd 0
k_idtr:    dw 0
           dd 0
rm_idtr:   dw 0x3FF
           dd 0

realmode_call:
    pushad
    mov [saved_esp], esp
    sgdt [k_gdtr]
    sidt [k_idtr]
    mov eax, cr3
    mov [saved_cr3], eax
    mov eax, cr0
    mov [saved_cr0], eax
    and eax, 0x7FFEFFFF         ; paging and write-protect off
    mov cr0, eax
    xor eax, eax
    mov cr3, eax
    jmp 0x30:pm16               ; 16-bit code segment (kernel GDT entry 6)

bits 16
pm16:
    mov ax, 0x38                ; 16-bit data segment (entry 7)
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov eax, cr0
    and al, 0xFE                ; leave protected mode
    mov cr0, eax
    jmp 0x0000:rm16

rm16:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov sp, 0x7C00
    lidt [rm_idtr]
    mov al, [intno]
    mov [int_insn + 1], al      ; patch the INT instruction
    jmp short .go
.go:
    mov eax, [r_eax]
    mov ebx, [r_ebx]
    mov ecx, [r_ecx]
    mov edx, [r_edx]
    mov esi, [r_esi]
    mov edi, [r_edi]
    mov ebp, [r_ebp]
    mov es, [r_es]
    push word [r_ds]
    pop ds
    sti
int_insn:
    int 0x13
    cli
    mov [cs:r_eax], eax
    mov [cs:r_ebx], ebx
    mov [cs:r_ecx], ecx
    mov [cs:r_edx], edx
    mov [cs:r_esi], esi
    mov [cs:r_edi], edi
    mov [cs:r_ebp], ebp
    mov [cs:r_ds], ds
    mov [cs:r_es], es
    pushfd
    pop dword [cs:r_flags]

    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    call ensure_a20             ; the kernel lives above 1 MiB

    o32 lgdt [k_gdtr]
    mov eax, [saved_cr0]
    and eax, 0x7FFFFFFF         ; protected mode, paging still off
    or eax, 1
    mov cr0, eax
    jmp dword 0x08:pm32_back

; make sure the A20 line is still on (some BIOS calls switch it off)
ensure_a20:
    push ds
    push es
    xor ax, ax
    mov ds, ax
    not ax
    mov es, ax
    mov al, [ds:0x0500]
    mov ah, [es:0x0510]
    mov byte [ds:0x0500], 0x00
    mov byte [es:0x0510], 0xFF
    cmp byte [ds:0x0500], 0xFF
    mov [es:0x0510], ah
    mov [ds:0x0500], al
    pop es
    pop ds
    jne .ok
    in al, 0x92                 ; wrapped around: switch A20 back on
    or al, 2
    and al, 0xFE
    out 0x92, al
.ok:
    ret

bits 32
pm32_back:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, [saved_esp]
    lidt [k_idtr]
    mov eax, [saved_cr3]
    mov cr3, eax
    mov eax, [saved_cr0]
    mov cr0, eax                ; paging back on
    jmp .flush
.flush:
    popad
    ret
