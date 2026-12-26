; RUN: llc -mtriple=x86_64-unknown-linux-gnu -verify-machineinstrs < %s | FileCheck %s
; RUN: llc -mtriple=x86_64-unknown-linux-gnu -mattr=+avx2 -verify-machineinstrs < %s | FileCheck %s --check-prefix=AVX

; Frames of effektcc functions: vectors in them, and which functions check the limit.

declare effektcc void @callee()
declare void @c()
declare void @use(ptr)

; Frames are 16-byte aligned, like those of C, above the slot for the return
; address of the call.
define effektcc <2 x i64> @vector(<2 x i64> %v) {
; CHECK-LABEL: vector:
; CHECK:       leaq -32(%r15), %r15
; CHECK:       movaps %xmm0, 8(%r15)
; CHECK:       jmp callee
; CHECK:       movaps 8(%r15), %xmm0
; CHECK:       jmpq *%r11
  call effektcc void @callee()
  ret <2 x i64> %v
}

; There is no realignment for wider vectors.
define effektcc void @wide(ptr %p) {
; AVX-LABEL: wide:
; AVX-NOT:   andq
; AVX:       vmovups %ymm0, {{.*}}(%r15)
; AVX:       jmp callee
; AVX:       vmovups {{.*}}(%r15), %ymm0
; AVX-NOT:   vmovaps {{.*}}(%r15), %ymm
; AVX:       jmpq *%r11
  %v = load <4 x i64>, ptr %p
  call effektcc void @callee()
  store <4 x i64> %v, ptr @g
  ret void
}
@g = global <4 x i64> zeroinitializer

; A vector that is live when the stack grows is saved on the C stack.
define effektcc <4 x i64> @grow(<4 x i64> %v) {
; AVX-LABEL: grow:
; AVX:       callq effektGrowStack
; AVX:       jmpq *%r11
  call effektcc void @callee()
  ret <4 x i64> %v
}

; Calls of C functions need no space on Effekt's stack.
define effektcc void @only_c() {
; CHECK-LABEL: only_c:
; CHECK-NOT:   16(%r14)
; CHECK:       callq c
; CHECK:       callq c
; CHECK:       jmpq *%r11
  call void @c()
  call void @c()
  ret void
}

; An object on the stack does.
define effektcc void @object() {
; CHECK-LABEL: object:
; CHECK:       cmpq 16(%r14), %r11
; CHECK:       callq use
  %a = alloca [4 x i64], align 16
  call void @use(ptr %a)
  ret void
}
