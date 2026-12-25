; RUN: llc -mtriple=arm64-apple-macosx -reserve-regs-for-regalloc=X20,X21 < %s | FileCheck %s

; Effekt's current stack is x20, its stack pointer x21.

declare ptr @llvm.effekt.get.stack()
declare void @llvm.effekt.set.stack(ptr)
declare ptr @llvm.effekt.get.sp()
declare void @llvm.effekt.set.sp(ptr)

define ptr @stack() {
; CHECK-LABEL: stack:
; CHECK: mov x0, x20
; CHECK-NEXT: ret
  %stack = call ptr @llvm.effekt.get.stack()
  ret ptr %stack
}

define ptr @sp() {
; CHECK-LABEL: sp:
; CHECK: mov x0, x21
; CHECK-NEXT: ret
  %sp = call ptr @llvm.effekt.get.sp()
  ret ptr %sp
}

define void @set(ptr %stack, ptr %sp) {
; CHECK-LABEL: set:
; CHECK-DAG: mov x20, x0
; CHECK-DAG: mov x21, x1
; CHECK: ret
  call void @llvm.effekt.set.stack(ptr %stack)
  call void @llvm.effekt.set.sp(ptr %sp)
  ret void
}
