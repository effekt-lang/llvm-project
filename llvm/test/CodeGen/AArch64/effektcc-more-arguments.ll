; RUN: llc -mtriple=arm64-apple-macosx -reserve-regs-for-regalloc=X20,X21 -verify-machineinstrs < %s | FileCheck %s

; Arguments of effektcc functions that do not fit in the 22 integer registers are
; passed in the global effekt_more_arguments, not on the stack.

declare effektcc void @callee([22 x i64], i64, i64)

; Both are loaded before any is stored: this swaps the two.
define effektcc void @swap([22 x i64] %a, i64 %b, i64 %c) {
; CHECK-LABEL: swap:
; CHECK:       adrp [[AREA:x[0-9]+]], _effekt_more_arguments@PAGE
; CHECK:       ldp [[B:x[0-9]+]], [[C:x[0-9]+]], [
; CHECK:       stp [[C]], [[B]], [
; CHECK:       b _callee
  musttail call effektcc void @callee([22 x i64] %a, i64 %c, i64 %b)
  ret void
}

; A call that returns, and a narrow argument.
define effektcc i64 @call(ptr %callee, i64 %v) {
; CHECK-LABEL: call:
; CHECK-DAG:   adrp {{x[0-9]+}}, _effekt_more_arguments@PAGE
; CHECK-DAG:   mov [[SEVEN:w[0-9]+]], #7
; CHECK-DAG:   strb [[SEVEN]], [
; CHECK-DAG:   mov [[V:x[0-9]+]], x23
; CHECK-DAG:   str [[V]], [
; CHECK:       br x
  %r = call effektcc i64 %callee([22 x i64] zeroinitializer, i64 %v, i8 7)
  ret i64 %r
}

define effektcc i8 @narrow([22 x i64] %a, i64 %b, i8 %c) {
; CHECK-LABEL: narrow:
; CHECK:       ldrb w0, [
  ret i8 %c
}
