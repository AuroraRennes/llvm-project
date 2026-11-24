; An isb ends the annotation block: an address register sent before it is
; sent again after it.
; RUN: llc -mtriple=aarch64-linux-musl -hbng -hbng-prera-sends -O2 -verify-machineinstrs < %s | FileCheck %s

; CHECK-LABEL: isb:
; CHECK:       str x0, {{\[}}[[P:x[0-9]+]]{{\]}}
; CHECK-NEXT:  ldr {{x[0-9]+}}, [x0]
; CHECK-NEXT:  isb
; CHECK-NEXT:  HBNG_isb_split_0:
; CHECK-NEXT:  str x0, {{\[}}[[P]]{{\]}}
; CHECK-NEXT:  ldr {{x[0-9]+}}, [x0, #8]
define i64 @isb(ptr %p) {
  %a = load i64, ptr %p
  call void @llvm.aarch64.isb(i32 15)
  %q = getelementptr i8, ptr %p, i64 8
  %b = load i64, ptr %q
  %s = add i64 %a, %b
  ret i64 %s
}

; CHECK-LABEL: asm_isb:
; CHECK:       str x0, {{\[}}[[P:x[0-9]+]]{{\]}}
; CHECK-NEXT:  ldr {{x[0-9]+}}, [x0]
; CHECK:       isb
; CHECK:       HBNG_asm_isb_split_0:
; CHECK-NEXT:  str x0, {{\[}}[[P]]{{\]}}
; CHECK-NEXT:  ldr {{x[0-9]+}}, [x0, #8]
define i64 @asm_isb(ptr %p) {
  %a = load i64, ptr %p
  call void asm sideeffect "isb", "~{memory}"()
  %q = getelementptr i8, ptr %p, i64 8
  %b = load i64, ptr %q
  %s = add i64 %a, %b
  ret i64 %s
}

declare void @llvm.aarch64.isb(i32)
