; =====================================================================
;  Kestrel OS - stage 2 loader
;  Runs in 16-bit real mode at 0x8000. It:
;    1. reads the BIOS memory map (E820)
;    2. copies the BIOS 8x16 font
;    3. loads the kernel to 1 MiB (via a low buffer + INT 15h AH=87h)
;    4. enables the A20 line
;    5. picks and sets a VESA linear-framebuffer graphics mode
;    6. switches to 32-bit protected mode and jumps to the kernel
;
;  Boot info handed to the kernel lives at 0x5000 (see kernel.h).
; =====================================================================
bits 16
org 0x8000

BOOTINFO    equ 0x5000
MMAP_ADDR   equ 0x6000
VBE_INFO    equ 0x7000
MODE_INFO   equ 0x7400
FONT_ADDR   equ 0x4000
LOAD_SEG    equ 0x2000          ; 0x20000 bounce buffer
CHUNK       equ 64              ; sectors per read (32 KiB)

stage2_start:
    jmp near s2_main
    times 4-($-$$) db 0
kernel_sectors: dd 0            ; offset 4: patched by mkimage.py
kernel_lba:     dd 64           ; offset 8

s2_main:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov [boot_drive], dl

    mov si, msg_hello
    call print

    ; clear the boot info block
    mov di, BOOTINFO
    mov cx, 64
    xor ax, ax
    rep stosw

    call get_memory_map
    call get_bios_font
    call load_kernel
    call enable_a20
    call find_vbe_mode
    call set_vbe_mode           ; screen is graphical after this

    ; ---- enter protected mode ----
    cli
    lgdt [gdt_desc]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:pm_entry

; ---------------------------------------------------------------------
; E820 memory map -> MMAP_ADDR, count in bootinfo
; ---------------------------------------------------------------------
get_memory_map:
    xor ebx, ebx
    mov di, MMAP_ADDR
    xor bp, bp
.loop:
    mov eax, 0xE820
    mov edx, 0x534D4150
    mov ecx, 24
    mov dword [di+20], 1
    int 0x15
    jc .done
    cmp eax, 0x534D4150
    jne .done
    mov eax, [di+8]
    or eax, [di+12]
    jz .skip                    ; ignore zero-length entries
    inc bp
    add di, 24
    cmp bp, 64
    jae .done
.skip:
    test ebx, ebx
    jnz .loop
.done:
    movzx eax, bp
    mov [BOOTINFO+24], eax
    mov dword [BOOTINFO+28], MMAP_ADDR
    ret

; ---------------------------------------------------------------------
; Copy the BIOS 8x16 font (256 chars x 16 bytes) to FONT_ADDR
; ---------------------------------------------------------------------
get_bios_font:
    push ds
    push es
    push bp
    mov ax, 0x1130
    mov bh, 0x06
    int 0x10                    ; ES:BP -> font
    push es
    pop ds
    mov si, bp
    xor ax, ax
    mov es, ax
    mov di, FONT_ADDR
    mov cx, 1024
    cld
    rep movsd
    pop bp
    pop es
    pop ds
    mov dword [BOOTINFO+40], FONT_ADDR
    ret

; ---------------------------------------------------------------------
; Load kernel_sectors sectors from kernel_lba to 0x100000
; ---------------------------------------------------------------------
load_kernel:
    mov eax, [kernel_sectors]
    mov [BOOTINFO+36], eax
    mov [remaining], eax
    mov eax, [kernel_lba]
    mov [cur_lba], eax
    mov dword [dest_addr], 0x100000
    mov si, msg_loading
    call print
.next:
    mov eax, [remaining]
    test eax, eax
    jz .done
    cmp eax, CHUNK
    jbe .size_ok
    mov eax, CHUNK
.size_ok:
    mov [chunk], ax

    ; read chunk into the bounce buffer
    mov [dap2.count], ax
    mov word [dap2.off], 0
    mov word [dap2.seg], LOAD_SEG
    mov eax, [cur_lba]
    mov [dap2.lba], eax
    mov dword [dap2.lba+4], 0
    mov si, dap2
    mov ah, 0x42
    mov dl, [boot_drive]
    int 0x13
    jc .disk_err

    ; copy it above 1 MiB with INT 15h AH=87h
    mov eax, LOAD_SEG * 16
    mov [mv_src+2], ax
    shr eax, 16
    mov [mv_src+4], al
    mov [mv_src+7], ah
    mov eax, [dest_addr]
    mov [mv_dst+2], ax
    shr eax, 16
    mov [mv_dst+4], al
    mov [mv_dst+7], ah
    movzx ecx, word [chunk]
    shl cx, 8                   ; sectors * 256 words
    push es
    xor ax, ax
    mov es, ax
    mov si, move_gdt
    mov ah, 0x87
    int 0x15
    pop es
    jc .move_err

    movzx eax, word [chunk]
    add [cur_lba], eax
    sub [remaining], eax
    shl eax, 9
    add [dest_addr], eax
    mov al, '.'
    call putc
    jmp .next
.done:
    mov si, msg_crlf
    call print
    ret
.disk_err:
    mov si, msg_disk
    jmp fatal
.move_err:
    mov si, msg_move
    jmp fatal

; ---------------------------------------------------------------------
; A20 line
; ---------------------------------------------------------------------
check_a20:                      ; AX = 1 if enabled
    push ds
    push es
    push si
    push di
    xor ax, ax
    mov ds, ax
    not ax
    mov es, ax
    mov si, 0x0500
    mov di, 0x0510
    mov al, [ds:si]
    push ax
    mov al, [es:di]
    push ax
    mov byte [ds:si], 0x00
    mov byte [es:di], 0xFF
    cmp byte [ds:si], 0xFF
    pop ax
    mov [es:di], al
    pop ax
    mov [ds:si], al
    mov ax, 0
    je .exit
    mov ax, 1
.exit:
    pop di
    pop si
    pop es
    pop ds
    ret

enable_a20:
    call check_a20
    cmp ax, 1
    je .done
    mov ax, 0x2401              ; ask the BIOS
    int 0x15
    call check_a20
    cmp ax, 1
    je .done
    in al, 0x92                 ; "fast A20"
    test al, 2
    jnz .kbc
    or al, 2
    and al, 0xFE
    out 0x92, al
    call check_a20
    cmp ax, 1
    je .done
.kbc:                           ; keyboard controller method
    call kbc_wait
    mov al, 0xD1
    out 0x64, al
    call kbc_wait
    mov al, 0xDF
    out 0x60, al
    call kbc_wait
    call check_a20
    cmp ax, 1
    je .done
    mov si, msg_a20
    jmp fatal
.done:
    ret

kbc_wait:
    mov cx, 0xFFFF
.w: in al, 0x64
    test al, 2
    loopnz .w
    ret

; ---------------------------------------------------------------------
; VESA: find a direct-colour linear framebuffer mode
; ---------------------------------------------------------------------
find_vbe_mode:
    mov di, VBE_INFO
    mov dword [di], 'VBE2'
    mov ax, 0x4F00
    int 0x10
    cmp ax, 0x004F
    jne .fail
    mov si, mode_prefs
.try:
    mov ax, [si]
    test ax, ax
    jz .fail
    mov [want_w], ax
    mov ax, [si+2]
    mov [want_h], ax
    mov al, [si+4]
    mov [want_bpp], al
    push si
    call scan_modes
    pop si
    jnc .found
    add si, 6
    jmp .try
.fail:
    mov si, msg_vbe
    jmp fatal
.found:
    ret

mode_prefs:                     ; width, height, bpp, pad
    dw 800, 600
    db 32, 0
    dw 800, 600
    db 24, 0
    dw 1024, 768
    db 32, 0
    dw 1024, 768
    db 24, 0
    dw 640, 480
    db 32, 0
    dw 640, 480
    db 24, 0
    dw 0

scan_modes:                     ; CF clear if found
    push es
    mov ax, [VBE_INFO+16]       ; VideoModePtr segment
    mov fs, ax
    mov si, [VBE_INFO+14]       ; VideoModePtr offset
.next:
    mov cx, [fs:si]
    cmp cx, 0xFFFF
    je .notfound
    add si, 2
    push si
    push cx
    xor ax, ax
    mov es, ax
    mov di, MODE_INFO
    mov ax, 0x4F01
    int 0x10
    pop cx
    pop si
    cmp ax, 0x004F
    jne .next
    mov ax, [MODE_INFO]         ; attributes: supported, graphics, LFB
    and ax, 0x0091
    cmp ax, 0x0091
    jne .next
    mov ax, [MODE_INFO+18]
    cmp ax, [want_w]
    jne .next
    mov ax, [MODE_INFO+20]
    cmp ax, [want_h]
    jne .next
    mov al, [MODE_INFO+25]
    cmp al, [want_bpp]
    jne .next
    mov al, [MODE_INFO+27]      ; memory model 6 = direct colour
    cmp al, 6
    jne .next
    mov [vbe_mode], cx
    pop es
    clc
    ret
.notfound:
    pop es
    stc
    ret

set_vbe_mode:
    mov eax, [MODE_INFO+40]     ; PhysBasePtr
    mov [BOOTINFO+4], eax
    movzx eax, word [MODE_INFO+16]
    cmp byte [VBE_INFO+5], 3    ; VBE 3.0+ has LinBytesPerScanLine
    jb .pitch
    movzx edx, word [MODE_INFO+50]
    test edx, edx
    jz .pitch
    mov eax, edx
.pitch:
    mov [BOOTINFO+8], eax
    movzx eax, word [MODE_INFO+18]
    mov [BOOTINFO+12], eax
    movzx eax, word [MODE_INFO+20]
    mov [BOOTINFO+16], eax
    movzx eax, byte [MODE_INFO+25]
    mov [BOOTINFO+20], eax
    movzx eax, byte [boot_drive]
    mov [BOOTINFO+32], eax
    movzx eax, word [vbe_mode]
    mov [BOOTINFO+44], eax
    mov al, [MODE_INFO+32]      ; red field position
    mov [BOOTINFO+48], al
    mov al, [MODE_INFO+34]      ; green
    mov [BOOTINFO+49], al
    mov al, [MODE_INFO+36]      ; blue
    mov [BOOTINFO+50], al
    mov dword [BOOTINFO], 0x4C54534B   ; magic "KSTL"

    mov bx, [vbe_mode]
    or bx, 0x4000               ; use linear framebuffer
    mov ax, 0x4F02
    int 0x10
    cmp ax, 0x004F
    jne .fail
    ret
.fail:
    mov si, msg_vbeset
    jmp fatal

; ---------------------------------------------------------------------
; helpers
; ---------------------------------------------------------------------
print:
    lodsb
    test al, al
    jz .done
    call putc
    jmp print
.done:
    ret

putc:
    push bx
    mov ah, 0x0E
    mov bx, 0x0007
    int 0x10
    pop bx
    ret

fatal:
    call print
.hang:
    cli
    hlt
    jmp .hang

; ---------------------------------------------------------------------
; 32-bit entry
; ---------------------------------------------------------------------
bits 32
pm_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x90000
    mov ebx, BOOTINFO
    mov eax, 0x100000
    jmp eax

; ---------------------------------------------------------------------
; data
; ---------------------------------------------------------------------
align 8
gdt:
    dq 0
    dq 0x00CF9A000000FFFF       ; 0x08: 32-bit code, 0-4 GiB
    dq 0x00CF92000000FFFF       ; 0x10: 32-bit data, 0-4 GiB
gdt_end:
gdt_desc:
    dw gdt_end - gdt - 1
    dd gdt

align 8
move_gdt:                       ; descriptor table for INT 15h AH=87h
    times 16 db 0
mv_src:
    dw 0xFFFF, 0
    db 0, 0x93, 0, 0
mv_dst:
    dw 0xFFFF, 0
    db 0, 0x93, 0, 0
    times 16 db 0

align 4
dap2:
    db 0x10, 0
.count: dw 0
.off:   dw 0
.seg:   dw 0
.lba:   dq 0

boot_drive: db 0
chunk:      dw 0
vbe_mode:   dw 0
want_w:     dw 0
want_h:     dw 0
want_bpp:   db 0
align 4
remaining:  dd 0
cur_lba:    dd 0
dest_addr:  dd 0

msg_hello:   db "Kestrel loader", 13, 10, 0
msg_loading: db "Loading kernel", 0
msg_crlf:    db 13, 10, 0
msg_disk:    db 13, 10, "Disk read error while loading the kernel.", 0
msg_move:    db 13, 10, "Could not copy the kernel above 1 MiB.", 0
msg_a20:     db "Could not enable the A20 line.", 0
msg_vbe:     db "No usable VESA graphics mode (need 640x480 or better, 24/32-bit).", 0
msg_vbeset:  db "Setting the VESA graphics mode failed.", 0
