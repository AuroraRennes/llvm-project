# REQUIRES: aarch64-registered-target, ld.lld
## llvm-hbng-postlink with binary annotations: the objects' .hbngfmt bytes give
## .hbnginfo's format and are removed; each block's words lie in .hbngannot.

# RUN: echo 'SECTIONS { . = 0x10000; .text : { *(.text) } . = 0x20000; \
# RUN:   .hbngannot : { *(.hbngannot) } .hbngbbt : { *(.hbngbbt) } }' > %t.lds

# RUN: llvm-mc -filetype=obj -triple=aarch64 %s -o %t.o
# RUN: ld.lld -T %t.lds %t.o -o %t
# RUN: llvm-hbng-postlink %t -o %t.out
# RUN: llvm-readobj -x .hbnginfo %t.out | FileCheck %s
# RUN: llvm-readelf -S %t.out | FileCheck %s --check-prefix=SECTIONS
## Version 2, binary annotations.
# CHECK:      Hex dump of section '.hbnginfo':
# CHECK-NEXT: 0x00000000 02000100
# SECTIONS-NOT: .hbngfmt

## One object with text annotations among binary ones.
# RUN: llvm-mc -filetype=obj -triple=aarch64 --defsym TEXT=1 %s -o %t.text.o
# RUN: ld.lld -T %t.lds %t.o %t.text.o -o %t.mixed
# RUN: not llvm-hbng-postlink %t.mixed -o /dev/null 2>&1 | FileCheck %s --check-prefix=MIXED
# MIXED: error: {{.*}}: objects with text and binary annotations

## A word count with text annotations.
# RUN: ld.lld -T %t.lds %t.text.o -o %t.textwords
# RUN: not llvm-hbng-postlink %t.textwords -o /dev/null 2>&1 | FileCheck %s --check-prefix=TEXTWORDS
# TEXTWORDS: error: {{.*}}: block at 0x00010000 (f) has a word count with text annotations

# RUN: llvm-mc -filetype=obj -triple=aarch64 --defsym OUTSIDE=1 %s -o %t.outside.o
# RUN: ld.lld -T %t.lds %t.outside.o -o %t.outside
# RUN: not llvm-hbng-postlink %t.outside -o /dev/null 2>&1 | FileCheck %s --check-prefix=OUTSIDE
# OUTSIDE: error: {{.*}}: block at 0x00010008 (g): 2 words at 0x20004 outside .hbngannot

## A block with more sends than the value codes name.
# RUN: llvm-mc -filetype=obj -triple=aarch64 --defsym MANYSENDS=1 %s -o %t.manysends.o
# RUN: ld.lld -T %t.lds %t.manysends.o -o %t.manysends
# RUN: not llvm-hbng-postlink %t.manysends -o /dev/null 2>&1 | FileCheck %s --check-prefix=MANYSENDS
# MANYSENDS: error: {{.*}}: block at 0x00010008 (g) has 33 sends, more than 32

.macro entry block, annot, count, waypoint, words, sends:vararg
  .pushsection .hbngbbt,"a",@progbits
  .balign 4
  .word \block
  .word \annot
  .hword (\count) | ((\waypoint) << 15)
  .set .Lnsends, 0
  .irp s, \sends
  .ifnb \s
  .set .Lnsends, .Lnsends + 1
  .endif
  .endr
  .hword .Lnsends
  .hword \words
  .irp s, \sends
  .ifnb \s
  .hword \s
  .endif
  .endr
  .balign 4
  .popsection
.endm

.ifdef TEXT
.text
.globl f
.type f,%function
f:
  mov x1, #0
  ret
.section .hbngannot,"a",@progbits
fa:
  .ascii "@0\nX1 <- 0\n@4\nEND\n"
  entry f, fa, 2, 1, 1
.section .hbngfmt,"",@progbits
  .byte 0
.else

## f: mov x1, #0 (one word) then ret; g: ldr x0, [x1] and ret, two words
## (send, then the load).
.text
.globl _start
.type _start,%function
_start:
.type f,%function
f:
  mov x1, #0
  ret
.type g,%function
g:
  ldr x0, [x1]
  ret

.section .hbngannot,"a",@progbits
.balign 4
fa:
  .word 0x017df000      // X1 <- Z | Z
ga:
  .word 0x20006000      // X0 <- M[S0 .. +8]
.ifndef OUTSIDE
  .word 0x00000000      // X0 <- X0 | X0
.endif

.section .hbngfmt,"",@progbits
  .byte 1

  entry f, fa, 2, 1, 1
.ifdef MANYSENDS
  entry g, ga, 2, 1, 2, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
.else
  entry g, ga, 2, 1, 2, 0
.endif
.endif
