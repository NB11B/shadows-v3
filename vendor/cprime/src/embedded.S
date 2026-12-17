.section .rodata
.balign 8
.global runtime_begin, runtime_end
.hidden runtime_begin, runtime_end
runtime_begin:
.incbin "build/runtime.o"
runtime_end:
.section .note.GNU-stack,"",@progbits
.section .rodata
.global dtbr_source
.hidden dtbr_source
dtbr_source:
.incbin "stdlib/dtbr.cprime"
.byte 0
