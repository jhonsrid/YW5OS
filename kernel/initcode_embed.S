/*
 * initcode_embed.S - Embed the initcode binary into the kernel
 */

.section .rodata
.globl initcode
.globl initcode_end

initcode:
    .incbin "bin/initcode.bin"
initcode_end:
