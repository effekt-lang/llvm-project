; RUN: llc -mtriple=x86_64-unknown-linux-gnu -verify-machineinstrs < %s | FileCheck %s

; Arguments of effektcc functions that do not fit in registers are passed in the
; global effekt_more_arguments, not on the stack.

declare effektcc void @thirteen(i64, i64, i64, i64, i64, i64, i64, i64, i64, i64, i64, i64, i64)

; All are loaded before any is stored: this swaps the two.
define effektcc void @swap(i64 %a, i64 %b, i64 %c, i64 %d, i64 %e, i64 %f, i64 %g, i64 %h, i64 %i, i64 %j, i64 %k, i64 %l, i64 %m) {
; CHECK-LABEL: swap:
; CHECK:       movq effekt_more_arguments(%rip), [[L:%r[a-z0-9]+]]
; CHECK-NEXT:  movq effekt_more_arguments+8(%rip), [[M:%r[a-z0-9]+]]
; CHECK-DAG:   movq [[M]], effekt_more_arguments(%rip)
; CHECK-DAG:   movq [[L]], effekt_more_arguments+8(%rip)
; CHECK:       jmp thirteen
  musttail call effektcc void @thirteen(i64 %a, i64 %b, i64 %c, i64 %d, i64 %e, i64 %f, i64 %g, i64 %h, i64 %i, i64 %j, i64 %k, i64 %m, i64 %l)
  ret void
}

; A call that returns. The words of an aggregate are arguments of their own.
define effektcc i64 @call(ptr %callee, { i64, ptr } %v) {
; CHECK-LABEL: call:
; CHECK-DAG:   movq %r12, effekt_more_arguments(%rip)
; CHECK-DAG:   movl $7, effekt_more_arguments+8(%rip)
; CHECK-NOT:   effekt_more_arguments
; CHECK:       jmpq *
; CHECK:       .quad .Leffekt_eraser0-
  %r = call effektcc i64 %callee(i64 0, i64 1, i64 2, i64 3, i64 4, i64 5, i64 6, i64 7, i64 8, i64 9, { i64, ptr } %v, i8 7)
  ret i64 %r
}
