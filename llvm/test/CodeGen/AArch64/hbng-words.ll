; Binary annotations: each block's words and the word count in the block
; table. Every form's words are run and compared with the form
; (-hbng-serialize-verify).
; RUN: llc -mtriple=aarch64-linux-musl -mattr=+reserve-x18 -hbng -hbng-block-forms -hbng-annot-format=binary -hbng-serialize-verify -O2 < %s | FileCheck %s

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
; The table: instruction count with the waypoint bit, sends, words, then
; the instruction of each send.
; CHECK-LABEL: .section .hbngbbt
; CHECK-NEXT:  .word HBNG_frame
; CHECK-NEXT:  .word HBNG_frame_annot
; CHECK-NEXT:  .hword 32774
; CHECK-NEXT:  .hword 0
; CHECK-NEXT:  .hword 9
; The object's format: binary.
; CHECK:       .section .hbngfmt,"",@progbits
; CHECK-NEXT:  .byte 1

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
