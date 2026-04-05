/*
 * initcode_embed.S - Embed the initcode binary into the kernel
 */

.section .rodata
.globl initcode
.globl initcode_end

initcode:
    .incbin "user/initcode.bin"
initcode_end:
