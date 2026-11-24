; Binary annotations: each block's words. Every form's words are run and
; compared with the form (-hbng-serialize-verify).
; RUN: llc -mtriple=aarch64-linux-musl -mattr=+reserve-x18 -hbng -hbng-block-forms -hbng-annot-format=binary -hbng-serialize-verify -O2 < %s | FileCheck %s

; Words, kind in the top 3 bits (llvm/Support/HBNGFormat.h); each line says
; what the word does, "then:" before its extension words (kind 7).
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
; The object's format: binary.
; CHECK:       .section .hbngfmt,"",@progbits
; CHECK-NEXT:  .byte 1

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
