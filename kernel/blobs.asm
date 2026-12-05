; Binary blobs linked into the kernel
section .rodata
global realmode_blob, realmode_blob_end
realmode_blob:
    incbin "build/realmode.bin"
realmode_blob_end:
