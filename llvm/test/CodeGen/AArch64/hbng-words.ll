; Binary annotations: each block's words, the relocation of each LO12 word,
; the block table in the words' order and the form starts in .hbngforms. Every
; form's words are run and compared with the form (-hbng-serialize-verify).
; RUN: llc -mtriple=aarch64-linux-musl -mattr=+reserve-x18 -hbng -hbng-block-forms -hbng-annot-format=binary -hbng-serialize-verify -O2 < %s | FileCheck %s
; RUN: llc -mtriple=aarch64-linux-musl -mattr=+reserve-x18 -hbng -hbng-block-forms -hbng-annot-format=binary -O2 -filetype=obj < %s | llvm-readobj -r - | FileCheck %s --check-prefix=RELOC
; RUN: llc -mtriple=aarch64-linux-musl -mattr=+reserve-x18 -hbng -hbng-annot-format=binary -hbng-serialize-verify -O2 < %s | FileCheck %s --check-prefix=ONE

; Words, kind in the top 3 bits (llvm/Support/HBNGFormat.h); each line says
; what the word does, "then:" before its extension words (kind 7).
;
; A prologue: the argument shuffle through X8 needs no temporary; the stores
; read SP at the form's entry, FP's update reads it too, so it comes first.
; CHECK-LABEL: HBNG_frame_annot:
;   X8 <- X0 | Z
;   X0 <- X1 | Z
;   X1 <- X8 | Z
;   M[<SP> - 16 .. +8] <- X29
;   X29 <- SP | Z (SP's tag)
;   M[<SP> - 8 .. +8] <- X30
;   X30 <- Z | Z (bl)
;   <FP> <- <SP> - 16
;   <SP> <- <SP> - 16
; CHECK-NEXT:  .word 0x801f000
; CHECK-NEXT:  .word 0x5f000
; CHECK-NEXT:  .word 0x121f000
; CHECK-NEXT:  .word 0x5d3d7ff0
; CHECK-NEXT:  .word 0x1d7ff000
; CHECK-NEXT:  .word 0x5e3d7ff8
; CHECK-NEXT:  .word 0x1e7df000
; CHECK-NEXT:  .word 0x683d1ff0
; CHECK-NEXT:  .word 0x603d1ff0
; The epilogue: SP's update after the loads; FP from its send.
; CHECK-LABEL: HBNG_frame_split_0_annot:
;   X29 <- M[<SP> .. +8]
;   X30 <- M[<SP> + 8 .. +8]
;   <SP> <- <SP> + 16
;   <FP> <- S0
; CHECK-NEXT:  .word 0x3d3d6000
; CHECK-NEXT:  .word 0x3e3d6008
; CHECK-NEXT:  .word 0x603d0010
; CHECK-NEXT:  .word 0x68000000
;
; The stored value is X8's: no temporary. Three sources: two words.
; CHECK-LABEL: HBNG_reuse_annot:
;   X8 <- X0 | X1
;   X0 <- X0 | X1
;   X0 <- X0 | X2
;   M[S0 .. +8] <- X8
; CHECK-NEXT:  .word 0x8001000
; CHECK-NEXT:  .word 0x1000
; CHECK-NEXT:  .word 0x2000
; CHECK-NEXT:  .word 0x48006000
;
; s is loaded once; an INDEX word; a LO12 word with the relocation of s on
; it; the stored w8 is X8, which holds X0's entry tag.
; CHECK-LABEL: HBNG_lo12_annot:
;   X8 <- X0 | Z
;   X9 <- Z | Z
;   X11 <- M[S2 + LO12 .. +4], then:
;   LO12, written by the linker
;   X10 <- X11 | Z
;   X10 <- X10 | M[S0 + 8*S1 .. +8], then:
;   INDEX S1, shift 3
;   X12 <- Z | Z
;   X0 <- M[S3 + 4128 .. +8], then:
;   OFFSET 4128
;   M[S4 + LO12 .. +4] <- X8, then:
;   LO12
;   M[S5 .. +8] <- X10
; CHECK-NEXT:  .word 0x801f000
; CHECK-NEXT:  .word 0x97df000
; CHECK-NEXT:  .word 0x2b024000
; CHECK-NEXT:  .Ltmp0:
; CHECK-NEXT:  .reloc .Ltmp0, R_AARCH64_ADD_ABS_LO12_NC, s
; CHECK-NEXT:  .word 0xe4000000
; CHECK-NEXT:  .word 0xa2df000
; CHECK-NEXT:  .word 0x2a406000
; CHECK-NEXT:  .word 0xe0118000
; CHECK-NEXT:  .word 0xc7df000
; CHECK-NEXT:  .word 0x20036000
; CHECK-NEXT:  .word 0xe8001020
; CHECK-NEXT:  .word 0x48044000
; CHECK-NEXT:  .Ltmp1:
; CHECK-NEXT:  .reloc .Ltmp1, R_AARCH64_ADD_ABS_LO12_NC, s
; CHECK-NEXT:  .word 0xe4000000
; CHECK-NEXT:  .word 0x4a056000
;
; A 16-byte copy: V0 loaded, then stored.
; CHECK-LABEL: HBNG_copy_annot:
;   V0[0:16] <- M[S0 .. +16] per 1
;   M[S1 .. +16] <- V0[0:16] per 1
; CHECK-NEXT:  .word 0xa0008000
; CHECK-NEXT:  .word 0xc0018000
;
; Unions per group: lane-wise (groups of 4), scalar (one group of 8 and the
; upper half cleared).
; CHECK-LABEL: HBNG_lanes_annot:
;   V0[0:16] <- V0[0:16] | V1[0:16] per 4
; CHECK-NEXT:  .word 0x80001440
; CHECK-LABEL: HBNG_scalar_annot:
;   V0[0:8] <- V0[0:8] | V1[0:8] per 8, V0[8:16] <- 0
; CHECK-NEXT:  .word 0x80001370
;
; svc ends its block; an unsupported instruction is an alarm.
; CHECK-LABEL: HBNG_sys_annot:
;   X8 <- X0 | Z
;   svc
; CHECK-NEXT:  .word 0x801f000
; CHECK-NEXT:  .word 0x70000000
; CHECK-NEXT:  HBNG_sys_split_0_annot:
; CHECK-NEXT:  HBNG_alarm_annot:
;   alarm
; CHECK-NEXT:  .word 0x71000000
;
; SP realigned: an ALIGN word.
; CHECK-LABEL: HBNG_realign_annot:
;   <SP> <- S0, then:
;   ALIGN 6
; CHECK:       .word 0x60000000
; CHECK-NEXT:  .word 0xf4000006
;
; The table: instruction count with the waypoint bit, sends, then the
; instruction of each send; each block's words run to the next one's.
; CHECK-LABEL: .section .hbngbbt
; CHECK-NEXT:  .word HBNG_frame
; CHECK-NEXT:  .word HBNG_frame_annot
; CHECK-NEXT:  .hword 32774
; CHECK-NEXT:  .hword 0
; CHECK-NEXT:  .p2align 2
; CHECK:       .word HBNG_lo12_annot
; CHECK-NEXT:  .hword 32784
; CHECK-NEXT:  .hword 6
; The object's format: binary.
; CHECK:       .section .hbngfmt,"",@progbits
; CHECK-NEXT:  .byte 1
;
; Where each form starts: lo12 is two forms, the second at instruction 14
; and word 12; sys is the instructions before svc, then svc.
; CHECK-LABEL: .section .hbngforms,"",@progbits
; CHECK:       .word HBNG_lo12
; CHECK-NEXT:  .hword 2
; CHECK-NEXT:  .hword 0
; CHECK-NEXT:  .hword 0
; CHECK-NEXT:  .hword 14
; CHECK-NEXT:  .hword 12
; CHECK:       .word HBNG_sys
; CHECK-NEXT:  .hword 2
; CHECK-NEXT:  .hword 0
; CHECK-NEXT:  .hword 0
; CHECK-NEXT:  .hword 1
; CHECK-NEXT:  .hword 1
;
; RELOC:       Section ({{[0-9]+}}) .rela.hbngannot {
; RELOC-NEXT:    0x50 R_AARCH64_ADD_ABS_LO12_NC s 0x0
; RELOC-NEXT:    0x70 R_AARCH64_ADD_ABS_LO12_NC s 0x0
;
; Per instruction: each instruction its own form.
; ONE-LABEL:   HBNG_reuse_annot:
;   X8 <- X0 | X1
;   X0 <- X8 | X2
;   M[S0 .. +8] <- X8
; ONE-NEXT:    .word 0x8001000
; ONE-NEXT:    .word 0x88000
; ONE-NEXT:    .word 0x48006000
; ONE-LABEL:   .section .hbngforms,"",@progbits
; ONE:         .word HBNG_reuse
; ONE-NEXT:    .hword 5

@g = dso_local global [600 x i64] zeroinitializer
@s = internal global i32 0
declare void @h(i64, i64)

define void @frame(i64 %a, i64 %b) "frame-pointer"="all" {
  call void @h(i64 %b, i64 %a)
  ret void
}

define i64 @reuse(i64 %x, i64 %y, i64 %z, ptr %p) {
  %o = or i64 %x, %y
  store i64 %o, ptr %p
  %s = add i64 %o, %z
  ret i64 %s
}

define i64 @lo12(i64 %i, ptr %p) {
  %pi = getelementptr i64, ptr %p, i64 %i
  %v = load i64, ptr %pi
  %sv = load i32, ptr @s
  %se = sext i32 %sv to i64
  %o = or i64 %v, %se
  store i64 %o, ptr getelementptr (i8, ptr @g, i64 8)
  %t = trunc i64 %i to i32
  store i32 %t, ptr @s
  %r = load i64, ptr getelementptr (i8, ptr @g, i64 4136)
  ret i64 %r
}

define void @copy(ptr %d, ptr %s) {
  %v = load <16 x i8>, ptr %s
  store <16 x i8> %v, ptr %d
  ret void
}

define <4 x i32> @lanes(<4 x i32> %a, <4 x i32> %b) {
  %r = add <4 x i32> %a, %b
  ret <4 x i32> %r
}

define double @scalar(double %a, double %b) {
  %r = fadd double %a, %b
  ret double %r
}

define i64 @sys(i64 %n) {
  %r = call i64 asm sideeffect "svc 0", "={x0},{x8},~{memory}"(i64 %n)
  ret i64 %r
}

define double @alarm(double %x) {
  %r = call double asm "fsqrt ${0:d}, ${1:d}", "=w,w"(double %x)
  ret double %r
}

define i64 @realign() "frame-pointer"="all" {
  %a = alloca i64, align 64
  store volatile i64 1, ptr %a
  %v = load volatile i64, ptr %a
  ret i64 %v
}
