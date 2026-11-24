; A block has at most 32 sends: one with 80 (default sends) or 44 (sends
; before register allocation) is ended before its 33rd, without the waypoint
; bit, and its sends and forms start again. Every form's words are checked.
; RUN: llc -mtriple=aarch64-linux-musl -mattr=+reserve-x18 -hbng -hbng-block-forms -hbng-annot-format=binary -hbng-serialize-verify -O2 < %s | FileCheck %s
; RUN: llc -mtriple=aarch64-linux-musl -hbng -hbng-prera-sends -hbng-block-forms -hbng-annot-format=binary -hbng-serialize-verify -O2 < %s | FileCheck %s --check-prefix=PRERA

; Instruction count with the waypoint bit, sends, words.
; CHECK-LABEL: .section .hbngbbt
; CHECK:       .word HBNG_many_annot
; CHECK-NEXT:  .hword 61
; CHECK-NEXT:  .hword 32
; CHECK:       .word HBNG_many_split_0_annot
; CHECK-NEXT:  .hword 60
; CHECK-NEXT:  .hword 32
; CHECK:       .word HBNG_many_split_1_annot
; CHECK-NEXT:  .hword 32809
; CHECK-NEXT:  .hword 16

; PRERA-LABEL: .section .hbngbbt
; PRERA:       .word HBNG_many_annot
; PRERA-NEXT:  .hword {{[0-9]$|[0-9][0-9]$|[0-9][0-9][0-9]$}}
; PRERA-NEXT:  .hword {{[0-9]$|[12][0-9]$|3[0-2]$}}
; PRERA:       .word HBNG_many_split_0_annot
; PRERA-NEXT:  .hword {{[0-9]$|[0-9][0-9]$|[0-9][0-9][0-9]$}}
; PRERA-NEXT:  .hword {{[0-9]$|[12][0-9]$|3[0-2]$}}
; PRERA-LABEL: .section .hbngfmt

define i64 @many(ptr %b) {
  %g0 = getelementptr ptr, ptr %b, i64 0
  %p0 = load ptr, ptr %g0
  %v0 = load i64, ptr %p0
  %g1 = getelementptr ptr, ptr %b, i64 1
  %p1 = load ptr, ptr %g1
  %v1 = load i64, ptr %p1
  %g2 = getelementptr ptr, ptr %b, i64 2
  %p2 = load ptr, ptr %g2
  %v2 = load i64, ptr %p2
  %g3 = getelementptr ptr, ptr %b, i64 3
  %p3 = load ptr, ptr %g3
  %v3 = load i64, ptr %p3
  %g4 = getelementptr ptr, ptr %b, i64 4
  %p4 = load ptr, ptr %g4
  %v4 = load i64, ptr %p4
  %g5 = getelementptr ptr, ptr %b, i64 5
  %p5 = load ptr, ptr %g5
  %v5 = load i64, ptr %p5
  %g6 = getelementptr ptr, ptr %b, i64 6
  %p6 = load ptr, ptr %g6
  %v6 = load i64, ptr %p6
  %g7 = getelementptr ptr, ptr %b, i64 7
  %p7 = load ptr, ptr %g7
  %v7 = load i64, ptr %p7
  %g8 = getelementptr ptr, ptr %b, i64 8
  %p8 = load ptr, ptr %g8
  %v8 = load i64, ptr %p8
  %g9 = getelementptr ptr, ptr %b, i64 9
  %p9 = load ptr, ptr %g9
  %v9 = load i64, ptr %p9
  %g10 = getelementptr ptr, ptr %b, i64 10
  %p10 = load ptr, ptr %g10
  %v10 = load i64, ptr %p10
  %g11 = getelementptr ptr, ptr %b, i64 11
  %p11 = load ptr, ptr %g11
  %v11 = load i64, ptr %p11
  %g12 = getelementptr ptr, ptr %b, i64 12
  %p12 = load ptr, ptr %g12
  %v12 = load i64, ptr %p12
  %g13 = getelementptr ptr, ptr %b, i64 13
  %p13 = load ptr, ptr %g13
  %v13 = load i64, ptr %p13
  %g14 = getelementptr ptr, ptr %b, i64 14
  %p14 = load ptr, ptr %g14
  %v14 = load i64, ptr %p14
  %g15 = getelementptr ptr, ptr %b, i64 15
  %p15 = load ptr, ptr %g15
  %v15 = load i64, ptr %p15
  %g16 = getelementptr ptr, ptr %b, i64 16
  %p16 = load ptr, ptr %g16
  %v16 = load i64, ptr %p16
  %g17 = getelementptr ptr, ptr %b, i64 17
  %p17 = load ptr, ptr %g17
  %v17 = load i64, ptr %p17
  %g18 = getelementptr ptr, ptr %b, i64 18
  %p18 = load ptr, ptr %g18
  %v18 = load i64, ptr %p18
  %g19 = getelementptr ptr, ptr %b, i64 19
  %p19 = load ptr, ptr %g19
  %v19 = load i64, ptr %p19
  %g20 = getelementptr ptr, ptr %b, i64 20
  %p20 = load ptr, ptr %g20
  %v20 = load i64, ptr %p20
  %g21 = getelementptr ptr, ptr %b, i64 21
  %p21 = load ptr, ptr %g21
  %v21 = load i64, ptr %p21
  %g22 = getelementptr ptr, ptr %b, i64 22
  %p22 = load ptr, ptr %g22
  %v22 = load i64, ptr %p22
  %g23 = getelementptr ptr, ptr %b, i64 23
  %p23 = load ptr, ptr %g23
  %v23 = load i64, ptr %p23
  %g24 = getelementptr ptr, ptr %b, i64 24
  %p24 = load ptr, ptr %g24
  %v24 = load i64, ptr %p24
  %g25 = getelementptr ptr, ptr %b, i64 25
  %p25 = load ptr, ptr %g25
  %v25 = load i64, ptr %p25
  %g26 = getelementptr ptr, ptr %b, i64 26
  %p26 = load ptr, ptr %g26
  %v26 = load i64, ptr %p26
  %g27 = getelementptr ptr, ptr %b, i64 27
  %p27 = load ptr, ptr %g27
  %v27 = load i64, ptr %p27
  %g28 = getelementptr ptr, ptr %b, i64 28
  %p28 = load ptr, ptr %g28
  %v28 = load i64, ptr %p28
  %g29 = getelementptr ptr, ptr %b, i64 29
  %p29 = load ptr, ptr %g29
  %v29 = load i64, ptr %p29
  %g30 = getelementptr ptr, ptr %b, i64 30
  %p30 = load ptr, ptr %g30
  %v30 = load i64, ptr %p30
  %g31 = getelementptr ptr, ptr %b, i64 31
  %p31 = load ptr, ptr %g31
  %v31 = load i64, ptr %p31
  %g32 = getelementptr ptr, ptr %b, i64 32
  %p32 = load ptr, ptr %g32
  %v32 = load i64, ptr %p32
  %g33 = getelementptr ptr, ptr %b, i64 33
  %p33 = load ptr, ptr %g33
  %v33 = load i64, ptr %p33
  %g34 = getelementptr ptr, ptr %b, i64 34
  %p34 = load ptr, ptr %g34
  %v34 = load i64, ptr %p34
  %g35 = getelementptr ptr, ptr %b, i64 35
  %p35 = load ptr, ptr %g35
  %v35 = load i64, ptr %p35
  %g36 = getelementptr ptr, ptr %b, i64 36
  %p36 = load ptr, ptr %g36
  %v36 = load i64, ptr %p36
  %g37 = getelementptr ptr, ptr %b, i64 37
  %p37 = load ptr, ptr %g37
  %v37 = load i64, ptr %p37
  %g38 = getelementptr ptr, ptr %b, i64 38
  %p38 = load ptr, ptr %g38
  %v38 = load i64, ptr %p38
  %g39 = getelementptr ptr, ptr %b, i64 39
  %p39 = load ptr, ptr %g39
  %v39 = load i64, ptr %p39
  %s1 = add i64 %v0, %v1
  %s2 = add i64 %s1, %v2
  %s3 = add i64 %s2, %v3
  %s4 = add i64 %s3, %v4
  %s5 = add i64 %s4, %v5
  %s6 = add i64 %s5, %v6
  %s7 = add i64 %s6, %v7
  %s8 = add i64 %s7, %v8
  %s9 = add i64 %s8, %v9
  %s10 = add i64 %s9, %v10
  %s11 = add i64 %s10, %v11
  %s12 = add i64 %s11, %v12
  %s13 = add i64 %s12, %v13
  %s14 = add i64 %s13, %v14
  %s15 = add i64 %s14, %v15
  %s16 = add i64 %s15, %v16
  %s17 = add i64 %s16, %v17
  %s18 = add i64 %s17, %v18
  %s19 = add i64 %s18, %v19
  %s20 = add i64 %s19, %v20
  %s21 = add i64 %s20, %v21
  %s22 = add i64 %s21, %v22
  %s23 = add i64 %s22, %v23
  %s24 = add i64 %s23, %v24
  %s25 = add i64 %s24, %v25
  %s26 = add i64 %s25, %v26
  %s27 = add i64 %s26, %v27
  %s28 = add i64 %s27, %v28
  %s29 = add i64 %s28, %v29
  %s30 = add i64 %s29, %v30
  %s31 = add i64 %s30, %v31
  %s32 = add i64 %s31, %v32
  %s33 = add i64 %s32, %v33
  %s34 = add i64 %s33, %v34
  %s35 = add i64 %s34, %v35
  %s36 = add i64 %s35, %v36
  %s37 = add i64 %s36, %v37
  %s38 = add i64 %s37, %v38
  %s39 = add i64 %s38, %v39
  ret i64 %s39
}
