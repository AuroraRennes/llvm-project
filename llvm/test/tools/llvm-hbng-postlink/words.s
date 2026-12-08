# REQUIRES: aarch64-registered-target, ld.lld
## llvm-hbng-postlink with binary annotations: the objects' .hbngfmt bytes give
## .hbnginfo's format and are removed; each block's words run to the next
## entry's in the linked table, are moved into the sorted table's order, and
## its forms in .hbngforms start at its first instruction and word and go
## forward. A block with no words may point at the end of .hbngannot.

# RUN: echo 'SECTIONS { . = 0x10000; .text : { *(.text) } . = 0x20000; \
# RUN:   .hbngannot : { *(.hbngannot) } .hbngbbt : { *(.hbngbbt) } }' > %t.lds

# RUN: llvm-mc -filetype=obj -triple=aarch64 %s -o %t.o
# RUN: ld.lld -T %t.lds %t.o -o %t
# RUN: llvm-hbng-postlink %t -o %t.out
# RUN: llvm-readobj -x .hbngannot -x .hbngbbt -x .hbnginfo %t.out | FileCheck %s
# RUN: llvm-readelf -S %t.out | FileCheck %s --check-prefix=SECTIONS
## f's word, then g's two, then h at the end.
# CHECK:      Hex dump of section '.hbngannot':
# CHECK-NEXT: 0x00020000 00f07d01 00600020 00000000
# CHECK:      Hex dump of section '.hbngbbt':
# CHECK-NEXT: 0x0002000c 00000100 00000200 02800000 01000000
# CHECK-NEXT: 0x0002001c 08000100 04000200 02800100 02000000
# CHECK-NEXT: 0x0002002c 10000100 0c000200 01800000 00000000
## Version 2, binary annotations.
# CHECK:      Hex dump of section '.hbnginfo':
# CHECK-NEXT: 0x00000000 02000100
# SECTIONS-NOT: .hbngfmt
# SECTIONS:     .hbngforms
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

## A word count other than the block's words.
# RUN: llvm-mc -filetype=obj -triple=aarch64 --defsym WORDCOUNT=1 %s -o %t.wordcount.o
# RUN: ld.lld -T %t.lds %t.wordcount.o -o %t.wordcount
# RUN: not llvm-hbng-postlink %t.wordcount -o /dev/null 2>&1 | FileCheck %s --check-prefix=WORDCOUNT
# WORDCOUNT: error: {{.*}}: block at 0x00010008 (g): a word count of 3, 2 words before the next entry's

## A block with no words past the end of .hbngannot, and words not whole.
# RUN: llvm-mc -filetype=obj -triple=aarch64 --defsym OUTSIDE=1 %s -o %t.outside.o
# RUN: ld.lld -T %t.lds %t.outside.o -o %t.outside
# RUN: not llvm-hbng-postlink %t.outside -o /dev/null 2>&1 | FileCheck %s --check-prefix=OUTSIDE
# OUTSIDE: error: {{.*}}: block at 0x00010010 (h): annotations at 0x20010 outside .hbngannot

# RUN: llvm-mc -filetype=obj -triple=aarch64 --defsym HALF=1 %s -o %t.half.o
# RUN: ld.lld -T %t.lds %t.half.o -o %t.half
# RUN: not llvm-hbng-postlink %t.half -o /dev/null 2>&1 | FileCheck %s --check-prefix=HALF
# HALF: error: {{.*}}: block at 0x00010008 (g): 10 bytes of words at 0x20000, not aligned words

# RUN: llvm-mc -filetype=obj -triple=aarch64 --defsym NORECORD=1 %s -o %t.norecord.o
# RUN: ld.lld -T %t.lds %t.norecord.o -o %t.norecord
# RUN: not llvm-hbng-postlink %t.norecord -o /dev/null 2>&1 | FileCheck %s --check-prefix=NORECORD
# NORECORD: error: {{.*}}: block at 0x00010008 (g) has no record in .hbngforms

# RUN: llvm-mc -filetype=obj -triple=aarch64 --defsym BACKWARD=1 %s -o %t.backward.o
# RUN: ld.lld -T %t.lds %t.backward.o -o %t.backward
# RUN: not llvm-hbng-postlink %t.backward -o /dev/null 2>&1 | FileCheck %s --check-prefix=BACKWARD
# BACKWARD: error: {{.*}}: block at 0x00010000 (f): its forms in .hbngforms don't cover its instructions and words

# RUN: llvm-mc -filetype=obj -triple=aarch64 --defsym TWICE=1 %s -o %t.twice.o
# RUN: ld.lld -T %t.lds %t.twice.o -o %t.twice
# RUN: not llvm-hbng-postlink %t.twice -o /dev/null 2>&1 | FileCheck %s --check-prefix=TWICE
# TWICE: error: {{.*}}: block at 0x00010008 (g) has two records in .hbngforms

# RUN: llvm-mc -filetype=obj -triple=aarch64 --defsym NOBLOCK=1 %s -o %t.noblock.o
# RUN: ld.lld -T %t.lds %t.noblock.o -o %t.noblock
# RUN: not llvm-hbng-postlink %t.noblock -o /dev/null 2>&1 | FileCheck %s --check-prefix=NOBLOCK
# NOBLOCK: error: {{.*}}: .hbngforms names no block at 0x00010004 (f+0x4)

## A form starting at an extension word, which belongs to the word before it.
# RUN: llvm-mc -filetype=obj -triple=aarch64 --defsym EXTFORM=1 %s -o %t.extform.o
# RUN: ld.lld -T %t.lds %t.extform.o -o %t.extform
# RUN: not llvm-hbng-postlink %t.extform -o /dev/null 2>&1 | FileCheck %s --check-prefix=EXTFORM
# EXTFORM: error: {{.*}}: block at 0x00010008 (g): form 1 starts with an extension word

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

.macro forms block, starts:vararg
  .pushsection .hbngforms,"",@progbits
  .balign 4
  .word \block
  .set .Lnforms, 0
  .irp s, \starts
  .set .Lnforms, .Lnforms + 1
  .endr
  .hword .Lnforms / 2
  .irp s, \starts
  .hword \s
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

## f: mov x1, #0 (one word) then ret, one form each; g: ldr x0, [x1] and ret,
## the two in one form of two words (send, then the load); h: ret, no words.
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
.type h,%function
h:
  ret

## The words and the entries in the same order, g's then f's then h's (none),
## which the step moves into the order of the code.
.section .hbngannot,"a",@progbits
.balign 4
ga:
  .word 0x20006000      // X0 <- M[S0 .. +8]
.ifdef EXTFORM
  .word 0xe8000010      // OFFSET 16
.else
  .word 0x00000000      // X0 <- X0 | X0
.endif
.ifdef HALF
  .hword 0
.endif
fa:
  .word 0x017df000      // X1 <- Z | Z
ha:

.section .hbngfmt,"",@progbits
  .byte 1

.ifdef MANYSENDS
  entry g, ga, 2, 1, 2, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
.else
.ifdef WORDCOUNT
  entry g, ga, 2, 1, 3, 0
.else
  entry g, ga, 2, 1, 2, 0
.endif
.endif
  entry f, fa, 2, 1, 1
.ifdef OUTSIDE
  entry h, ha + 4, 1, 1, 0
.else
  entry h, ha, 1, 1, 0
.endif
  forms h, 0,0
.ifdef BACKWARD
  forms f, 1,0, 0,1
.else
  forms f, 0,0, 1,1
.endif
.ifdef EXTFORM
  forms g, 0,0, 1,1
.else
.ifndef NORECORD
  forms g, 0,0
.endif
.endif
.ifdef TWICE
  forms g, 0,0
.endif
.ifdef NOBLOCK
  forms f + 4, 0,0
.endif
.endif
