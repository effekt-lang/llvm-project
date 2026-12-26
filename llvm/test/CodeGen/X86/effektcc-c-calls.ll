; RUN: llc -mtriple=x86_64-unknown-linux-gnu -verify-machineinstrs < %s | FileCheck %s

; C calls from effektcc functions run on the C stack.

declare i64 @c(i64)
declare i64 @c8(i64, i64, i64, i64, i64, i64, i64, i64)
declare i64 @variadic(ptr, ...)
declare void @stop() noreturn

; No switch is needed. There is no frame.
define effektcc i64 @call(i64 %x) {
; CHECK-LABEL: call:
; CHECK-NOT:   16(%r14)
; CHECK-NOT:   %rsp
; CHECK:       callq c
; CHECK-NEXT:  movq (%r15), %r11
; CHECK-NEXT:  jmpq *%r11
  %r = call i64 @c(i64 %x)
  ret i64 %r
}

; What C does not preserve is kept in the frame, on Effekt's stack.
define effektcc i64 @busy(i64 %a, i64 %b, i64 %c, i64 %d, i64 %e) {
; CHECK-LABEL: busy:
; CHECK:       movq %rdi, (%r15)
; CHECK-NOT:   %rsp
; CHECK:       callq c
; CHECK:       imulq (%r15), %rax
; Growing saves it on the C stack.
; CHECK:       leaq -16(%rsp), %rsp
; CHECK-NEXT:  movq %rdi, (%rsp)
; CHECK:       callq effektGrowStack
; CHECK:       movq (%rsp), %rdi
; CHECK-NEXT:  leaq 16(%rsp), %rsp
  %r = call i64 @c(i64 1)
  %1 = mul i64 %r, %a
  %2 = xor i64 %1, %b
  %3 = mul i64 %2, %c
  %4 = xor i64 %3, %d
  %5 = mul i64 %4, %e
  ret i64 %5
}

; Arguments on the stack are written relative to the C stack.
define effektcc i64 @stack_arguments(i64 %x) {
; CHECK-LABEL: stack_arguments:
; CHECK:       effekt_c_stack
; CHECK:       leaq -32(%rsp), %rsp
; CHECK-NEXT:  callq c8
; CHECK-NEXT:  leaq 32(%rsp), %rsp
  %r = call i64 @c8(i64 1, i64 2, i64 3, i64 4, i64 5, i64 6, i64 %x, i64 8)
  ret i64 %r
}

; A C call in tail position is no tail call.
define effektcc i64 @no_tail(ptr %f, i64 %x) {
; CHECK-LABEL: no_tail:
; CHECK:       callq *%r
; CHECK:       movq (%r15), %r11
; CHECK-NEXT:  jmpq *%r11
  %r = tail call i64 %f(i64 %x)
  ret i64 %r
}

define effektcc i64 @varargs(ptr %format) {
; CHECK-LABEL: varargs:
; CHECK:       movb $1, %al
; CHECK:       callq variadic
  %r = call i64 (ptr, ...) @variadic(ptr %format, double 1.0)
  ret i64 %r
}

define effektcc void @noreturn() {
; CHECK-LABEL: noreturn:
; CHECK:       # %bb.0:
; CHECK-NEXT:  callq stop
  call void @stop()
  unreachable
}
