; RUN: llc -mtriple=aarch64-linux-musl -hbng -hbng-prera-sends -o - %s | FileCheck %s
; RUN: llc -mtriple=aarch64-linux-musl -o - %s | FileCheck %s --check-prefix=PLAIN

; With -hbng, x29 stays the frame pointer even where the function has none to
; set up ("frame-pointer"="none", as -fomit-frame-pointer gives): the
; coprocessor follows FP as an address base, so the register allocator must
; never use it as a scratch register, whose every write would then be sent.
; Without -hbng, a leaf function this register-hungry uses it.
; CHECK-LABEL: pressure:
; CHECK-NOT:   {{[wx]}}29
; CHECK:       ret
; PLAIN-LABEL: pressure:
; PLAIN:       {{[wx]}}29

define void @pressure(ptr %p, ptr %q) #0 {
  %a0.p = getelementptr i32, ptr %p, i64 0
  %a0 = load volatile i32, ptr %a0.p
  %a1.p = getelementptr i32, ptr %p, i64 1
  %a1 = load volatile i32, ptr %a1.p
  %a2.p = getelementptr i32, ptr %p, i64 2
  %a2 = load volatile i32, ptr %a2.p
  %a3.p = getelementptr i32, ptr %p, i64 3
  %a3 = load volatile i32, ptr %a3.p
  %a4.p = getelementptr i32, ptr %p, i64 4
  %a4 = load volatile i32, ptr %a4.p
  %a5.p = getelementptr i32, ptr %p, i64 5
  %a5 = load volatile i32, ptr %a5.p
  %a6.p = getelementptr i32, ptr %p, i64 6
  %a6 = load volatile i32, ptr %a6.p
  %a7.p = getelementptr i32, ptr %p, i64 7
  %a7 = load volatile i32, ptr %a7.p
  %a8.p = getelementptr i32, ptr %p, i64 8
  %a8 = load volatile i32, ptr %a8.p
  %a9.p = getelementptr i32, ptr %p, i64 9
  %a9 = load volatile i32, ptr %a9.p
  %a10.p = getelementptr i32, ptr %p, i64 10
  %a10 = load volatile i32, ptr %a10.p
  %a11.p = getelementptr i32, ptr %p, i64 11
  %a11 = load volatile i32, ptr %a11.p
  %a12.p = getelementptr i32, ptr %p, i64 12
  %a12 = load volatile i32, ptr %a12.p
  %a13.p = getelementptr i32, ptr %p, i64 13
  %a13 = load volatile i32, ptr %a13.p
  %a14.p = getelementptr i32, ptr %p, i64 14
  %a14 = load volatile i32, ptr %a14.p
  %a15.p = getelementptr i32, ptr %p, i64 15
  %a15 = load volatile i32, ptr %a15.p
  %a16.p = getelementptr i32, ptr %p, i64 16
  %a16 = load volatile i32, ptr %a16.p
  %a17.p = getelementptr i32, ptr %p, i64 17
  %a17 = load volatile i32, ptr %a17.p
  %a18.p = getelementptr i32, ptr %p, i64 18
  %a18 = load volatile i32, ptr %a18.p
  %a19.p = getelementptr i32, ptr %p, i64 19
  %a19 = load volatile i32, ptr %a19.p
  %a20.p = getelementptr i32, ptr %p, i64 20
  %a20 = load volatile i32, ptr %a20.p
  %a21.p = getelementptr i32, ptr %p, i64 21
  %a21 = load volatile i32, ptr %a21.p
  %a22.p = getelementptr i32, ptr %p, i64 22
  %a22 = load volatile i32, ptr %a22.p
  %a23.p = getelementptr i32, ptr %p, i64 23
  %a23 = load volatile i32, ptr %a23.p
  %a24.p = getelementptr i32, ptr %p, i64 24
  %a24 = load volatile i32, ptr %a24.p
  %a25.p = getelementptr i32, ptr %p, i64 25
  %a25 = load volatile i32, ptr %a25.p
  %a26.p = getelementptr i32, ptr %p, i64 26
  %a26 = load volatile i32, ptr %a26.p
  %a27.p = getelementptr i32, ptr %p, i64 27
  %a27 = load volatile i32, ptr %a27.p
  %a28.p = getelementptr i32, ptr %p, i64 28
  %a28 = load volatile i32, ptr %a28.p
  %a29.p = getelementptr i32, ptr %p, i64 29
  %a29 = load volatile i32, ptr %a29.p
  %a30.p = getelementptr i32, ptr %p, i64 30
  %a30 = load volatile i32, ptr %a30.p
  %a31.p = getelementptr i32, ptr %p, i64 31
  %a31 = load volatile i32, ptr %a31.p
  %a32.p = getelementptr i32, ptr %p, i64 32
  %a32 = load volatile i32, ptr %a32.p
  %a33.p = getelementptr i32, ptr %p, i64 33
  %a33 = load volatile i32, ptr %a33.p
  %b0 = add i32 %a0, %a1
  %b1 = add i32 %a1, %a2
  %b2 = add i32 %a2, %a3
  %b3 = add i32 %a3, %a4
  %b4 = add i32 %a4, %a5
  %b5 = add i32 %a5, %a6
  %b6 = add i32 %a6, %a7
  %b7 = add i32 %a7, %a8
  %b8 = add i32 %a8, %a9
  %b9 = add i32 %a9, %a10
  %b10 = add i32 %a10, %a11
  %b11 = add i32 %a11, %a12
  %b12 = add i32 %a12, %a13
  %b13 = add i32 %a13, %a14
  %b14 = add i32 %a14, %a15
  %b15 = add i32 %a15, %a16
  %b16 = add i32 %a16, %a17
  %b17 = add i32 %a17, %a18
  %b18 = add i32 %a18, %a19
  %b19 = add i32 %a19, %a20
  %b20 = add i32 %a20, %a21
  %b21 = add i32 %a21, %a22
  %b22 = add i32 %a22, %a23
  %b23 = add i32 %a23, %a24
  %b24 = add i32 %a24, %a25
  %b25 = add i32 %a25, %a26
  %b26 = add i32 %a26, %a27
  %b27 = add i32 %a27, %a28
  %b28 = add i32 %a28, %a29
  %b29 = add i32 %a29, %a30
  %b30 = add i32 %a30, %a31
  %b31 = add i32 %a31, %a32
  %b32 = add i32 %a32, %a33
  %b33 = add i32 %a33, %a0
  %q0.p = getelementptr i32, ptr %q, i64 0
  store volatile i32 %b0, ptr %q0.p
  %q1.p = getelementptr i32, ptr %q, i64 1
  store volatile i32 %b1, ptr %q1.p
  %q2.p = getelementptr i32, ptr %q, i64 2
  store volatile i32 %b2, ptr %q2.p
  %q3.p = getelementptr i32, ptr %q, i64 3
  store volatile i32 %b3, ptr %q3.p
  %q4.p = getelementptr i32, ptr %q, i64 4
  store volatile i32 %b4, ptr %q4.p
  %q5.p = getelementptr i32, ptr %q, i64 5
  store volatile i32 %b5, ptr %q5.p
  %q6.p = getelementptr i32, ptr %q, i64 6
  store volatile i32 %b6, ptr %q6.p
  %q7.p = getelementptr i32, ptr %q, i64 7
  store volatile i32 %b7, ptr %q7.p
  %q8.p = getelementptr i32, ptr %q, i64 8
  store volatile i32 %b8, ptr %q8.p
  %q9.p = getelementptr i32, ptr %q, i64 9
  store volatile i32 %b9, ptr %q9.p
  %q10.p = getelementptr i32, ptr %q, i64 10
  store volatile i32 %b10, ptr %q10.p
  %q11.p = getelementptr i32, ptr %q, i64 11
  store volatile i32 %b11, ptr %q11.p
  %q12.p = getelementptr i32, ptr %q, i64 12
  store volatile i32 %b12, ptr %q12.p
  %q13.p = getelementptr i32, ptr %q, i64 13
  store volatile i32 %b13, ptr %q13.p
  %q14.p = getelementptr i32, ptr %q, i64 14
  store volatile i32 %b14, ptr %q14.p
  %q15.p = getelementptr i32, ptr %q, i64 15
  store volatile i32 %b15, ptr %q15.p
  %q16.p = getelementptr i32, ptr %q, i64 16
  store volatile i32 %b16, ptr %q16.p
  %q17.p = getelementptr i32, ptr %q, i64 17
  store volatile i32 %b17, ptr %q17.p
  %q18.p = getelementptr i32, ptr %q, i64 18
  store volatile i32 %b18, ptr %q18.p
  %q19.p = getelementptr i32, ptr %q, i64 19
  store volatile i32 %b19, ptr %q19.p
  %q20.p = getelementptr i32, ptr %q, i64 20
  store volatile i32 %b20, ptr %q20.p
  %q21.p = getelementptr i32, ptr %q, i64 21
  store volatile i32 %b21, ptr %q21.p
  %q22.p = getelementptr i32, ptr %q, i64 22
  store volatile i32 %b22, ptr %q22.p
  %q23.p = getelementptr i32, ptr %q, i64 23
  store volatile i32 %b23, ptr %q23.p
  %q24.p = getelementptr i32, ptr %q, i64 24
  store volatile i32 %b24, ptr %q24.p
  %q25.p = getelementptr i32, ptr %q, i64 25
  store volatile i32 %b25, ptr %q25.p
  %q26.p = getelementptr i32, ptr %q, i64 26
  store volatile i32 %b26, ptr %q26.p
  %q27.p = getelementptr i32, ptr %q, i64 27
  store volatile i32 %b27, ptr %q27.p
  %q28.p = getelementptr i32, ptr %q, i64 28
  store volatile i32 %b28, ptr %q28.p
  %q29.p = getelementptr i32, ptr %q, i64 29
  store volatile i32 %b29, ptr %q29.p
  %q30.p = getelementptr i32, ptr %q, i64 30
  store volatile i32 %b30, ptr %q30.p
  %q31.p = getelementptr i32, ptr %q, i64 31
  store volatile i32 %b31, ptr %q31.p
  %q32.p = getelementptr i32, ptr %q, i64 32
  store volatile i32 %b32, ptr %q32.p
  %q33.p = getelementptr i32, ptr %q, i64 33
  store volatile i32 %b33, ptr %q33.p
  ret void
}

attributes #0 = { nounwind "frame-pointer"="none" }
