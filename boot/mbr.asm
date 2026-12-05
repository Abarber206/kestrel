; =====================================================================
;  Kestrel OS - stage 1 boot sector (MBR)
;  Loaded by the BIOS at 0x7C00. Loads stage 2 (32 sectors from LBA 1)
;  to 0x8000 using INT 13h extensions and jumps to it.
; =====================================================================
bits 16
org 0x7C00

start:
    jmp short real_start
    nop
    times 87 db 0              ; BPB space: some BIOSes patch this when
                               ; booting from USB, so keep code out of it

real_start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    sti
    jmp 0x0000:.flush          ; normalise CS:IP to 0000:7Cxx
.flush:
    mov [boot_drive], dl

    ; Make sure the BIOS supports LBA (extended) disk reads
    mov ah, 0x41
    mov bx, 0x55AA
    mov dl, [boot_drive]
    int 0x13
    jc no_ext
    cmp bx, 0xAA55
    jne no_ext

    ; Read stage 2
    mov si, dap
    mov ah, 0x42
    mov dl, [boot_drive]
    int 0x13
    jc disk_err

    mov dl, [boot_drive]
    jmp 0x0000:0x8000

no_ext:
    mov si, msg_noext
    jmp fail
disk_err:
    mov si, msg_disk
fail:
    call print
.hang:
    hlt
    jmp .hang

print:
    lodsb
    test al, al
    jz .done
    mov ah, 0x0E
    mov bx, 0x0007
    int 0x10
    jmp print
.done:
    ret

boot_drive: db 0

align 4
dap:
    db 0x10, 0                 ; size of packet, reserved
    dw 32                      ; sectors to read
    dw 0x8000, 0x0000          ; buffer offset, segment
    dq 1                       ; starting LBA

msg_noext: db "Kestrel: this BIOS cannot do LBA disk reads", 0
msg_disk:  db "Kestrel: disk read error", 0

    times 440-($-$$) db 0
    dd 0x4C54534B              ; disk signature "KSTL"
    dw 0

; ---- partition table: one active entry covering the kernel area ----
part1:
    db 0x80                    ; bootable
    db 0xFE, 0xFF, 0xFF        ; CHS start (use LBA instead)
    db 0xDA                    ; type: non-filesystem data
    db 0xFE, 0xFF, 0xFF        ; CHS end
    dd 64                      ; first LBA
    dd 0                       ; sector count (patched by mkimage.py)
    times 48 db 0              ; entries 2-4 unused
    dw 0xAA55
