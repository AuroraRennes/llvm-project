; A block with no successor that its last instruction doesn't stop (a call that
; doesn't return, a trap) ends in a udf outside its entry, so that it is not
; taken to continue into the code that comes next.
; RUN: llc -mtriple=aarch64-linux-musl -mattr=+reserve-x18 -hbng -O2 < %s | FileCheck %s
; RUN: llc -mtriple=aarch64-linux-musl -mattr=+reserve-x18 -O2 < %s | FileCheck %s --check-prefix=PLAIN

; At the end of the function, after a split.
; CHECK-LABEL: exit_last:
; CHECK:       ret
; CHECK:       bl puts
; CHECK-NEXT:  HBNG_exit_last_n_2_split_0:
; CHECK-NEXT:  mov w0, w19
; CHECK-NEXT:  bl exit
; CHECK-NEXT:  udf #0
; CHECK-NEXT:  .Lfunc_end0:

; In the middle of the function, before another block.
; CHECK-LABEL: exit_middle:
; CHECK:       ret
; CHECK:       HBNG_exit_middle_n_3:
; CHECK-NEXT:  bl exit
; CHECK-NEXT:  udf #0
; CHECK-NEXT:  .LBB1_4:
; CHECK-NEXT:  HBNG_exit_middle_n_4:
; CHECK-NEXT:  bl abort
; CHECK-NEXT:  udf #0
; CHECK-NEXT:  .Lfunc_end1:

; CHECK-LABEL: trap:
; CHECK-NEXT:  .cfi_startproc
; CHECK-NEXT:  // %bb.0:
; CHECK-NEXT:  HBNG_trap:
; CHECK-NEXT:  brk #0x1
; CHECK-NEXT:  udf #0
; CHECK-NEXT:  .Lfunc_end2:

; The entries count the instructions without the udf: 2 and 1 with the
; waypoint bit, 1 without for the trap.
; CHECK-LABEL: .section .hbngbbt
; CHECK:       .word HBNG_exit_last_n_2_split_0
; CHECK-NEXT:  .word HBNG_exit_last_n_2_split_0_annot
; CHECK-NEXT:  .hword 32770
; CHECK:       .word HBNG_exit_middle_n_3
; CHECK-NEXT:  .word HBNG_exit_middle_n_3_annot
; CHECK-NEXT:  .hword 32769
; CHECK:       .word HBNG_exit_middle_n_4
; CHECK-NEXT:  .word HBNG_exit_middle_n_4_annot
; CHECK-NEXT:  .hword 32769
; CHECK:       .word HBNG_trap
; CHECK-NEXT:  .word HBNG_trap_annot
; CHECK-NEXT:  .hword 1{{$}}

; PLAIN-NOT: udf

define i32 @exit_last(i32 %a) {
entry:
  %c = icmp sgt i32 %a, 5
  br i1 %c, label %done, label %fail

done:
  ret i32 1

fail:
  call void @puts(ptr null)
  call void @exit(i32 %a)
  unreachable
}

define i32 @exit_middle(i32 %a) {
entry:
  %c = icmp sgt i32 %a, 5
  br i1 %c, label %fail, label %next

next:
  %d = icmp eq i32 %a, 0
  br i1 %d, label %abort, label %done

fail:
  call void @exit(i32 %a)
  unreachable

abort:
  call void @abort()
  unreachable

done:
  ret i32 1
}

define void @trap() {
  call void @llvm.trap()
  unreachable
}

declare void @exit(i32) noreturn
declare void @puts(ptr)
declare void @abort() noreturn
declare void @llvm.trap()
