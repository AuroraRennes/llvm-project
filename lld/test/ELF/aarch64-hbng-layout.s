# REQUIRES: aarch64
## The HBNG block table and annotations are placed after .bss, in a read-only
## PT_LOAD of their own, so that their size does not move code or data.

# RUN: llvm-mc -filetype=obj -triple=aarch64 %s -o %t.o
# RUN: ld.lld %t.o -o %t
# RUN: llvm-readelf -S -l %t | FileCheck %s

# CHECK:      .rodata    PROGBITS
# CHECK-NEXT: .text      PROGBITS
# CHECK-NEXT: .data      PROGBITS
# CHECK-NEXT: .bss       NOBITS
# CHECK-NEXT: .hbngannot PROGBITS {{[0-9a-f]+}} {{[0-9a-f]+}} {{[0-9a-f]+}} 00 A 0 0 4
# CHECK-NEXT: .hbngbbt   PROGBITS {{[0-9a-f]+}} {{[0-9a-f]+}} {{[0-9a-f]+}} 00 A 0 0 4
# CHECK-NEXT: .hbngforms PROGBITS 0000000000000000

# CHECK:      Section to Segment mapping:
# CHECK-NEXT:   Segment Sections...
# CHECK-NEXT:    00
# CHECK-NEXT:    01 .rodata {{$}}
# CHECK-NEXT:    02 .text {{$}}
# CHECK-NEXT:    03 .data .bss {{$}}
# CHECK-NEXT:    04 .hbngannot .hbngbbt {{$}}

	.globl	_start
	.text
_start:
	ret

	.section .rodata,"a",@progbits
	.byte	1

	.data
	.byte	2

	.bss
	.zero	0x1000

	.section .hbngannot,"a",@progbits
	.p2align 2
start_annot:
	.word	0

	.section .hbngbbt,"a",@progbits
	.p2align 2
	.word	_start, start_annot
	.hword	0x8001, 0, 1

	.section .hbngforms,"",@progbits
	.word	_start
