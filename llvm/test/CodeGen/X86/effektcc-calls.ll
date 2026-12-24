; RUN: llc -mtriple=x86_64-unknown-linux-gnu -verify-machineinstrs < %s | FileCheck %s

; Calls, returns and frame descriptors of effektcc functions. r15 is the stack
; pointer. Calls and returns are jumps, and do not move r15: the return address
; has a slot in the frame of the caller.

declare effektcc i64 @callee(i64)
declare effektcc void @many(i64, i64, i64, i64, i64, i64, i64, i64, i64, i64, i64)

; The limit is checked for the frame and what calls need below it. The value
; live across the call is in the frame. The offsets of its sharer and eraser are
; right before the return address.
define effektcc i64 @frame(i64 %x, ptr %object) {
; CHECK-LABEL: frame:
; CHECK:       leaq -48(%r15), %r11
; CHECK-NEXT:  cmpq 16(%r14), %r11
; CHECK-NEXT:  jb [[GROW:.LBB[0-9_]+]]
; CHECK-NOT:   %rsp
; CHECK:       leaq [[AFTER:.Ltmp[0-9]+]](%rip), %r11
; CHECK-NEXT:  movq %r11, (%r15)
; CHECK-NEXT:  jmp callee
; CHECK-NEXT:  .quad [[SHARER:.Leffekt_sharer[0-9]*]]-[[AFTER]]
; CHECK-NEXT:  .quad [[ERASER:.Leffekt_eraser[0-9]*]]-[[AFTER]]
; CHECK-NEXT:  [[AFTER]]:
; CHECK-NOT:   %rsp
; CHECK:       movq (%r15), %r11
; CHECK-NEXT:  jmpq *%r11
; Growing: the live arguments that C does not preserve would be saved on the C
; stack, but here there are none.
; CHECK:       [[GROW]]:
; CHECK-NOT:   %rsp
; CHECK:       movq %r14, %rdi
; CHECK-NEXT:  movq %r15, %rsi
; CHECK-NEXT:  movl ${{[0-9]+}}, %edx
; CHECK-NEXT:  callq effektGrowStack
; CHECK-NEXT:  movq %rax, %r14
; CHECK-NEXT:  movq %rdx, %r15
; CHECK-NEXT:  jmp
; The sharer and the eraser. Only freeing an object is a call.
; CHECK:       [[SHARER]]:
; CHECK-NEXT:  movq [[OFFSET:[0-9]+]](%rdi), %rsi
; CHECK-NEXT:  testq %rsi, %rsi
; CHECK-NEXT:  je [[SHARED:.Ltmp[0-9]+]]
; CHECK-NEXT:  incq (%rsi)
; CHECK-NEXT:  [[SHARED]]:
; CHECK:       addq -16(%rax), %rax
; CHECK-NEXT:  jmpq *%rax
; CHECK-NEXT:  [[ERASER]]:
; CHECK-NEXT:  movq [[OFFSET]](%rdi), %rsi
; CHECK-NEXT:  testq %rsi, %rsi
; CHECK-NEXT:  je [[ERASED:.Ltmp[0-9]+]]
; CHECK-NEXT:  movq (%rsi), %rax
; CHECK-NEXT:  testq %rax, %rax
; CHECK-NEXT:  je [[FREE:.Ltmp[0-9]+]]
; CHECK-NEXT:  decq %rax
; CHECK-NEXT:  movq %rax, (%rsi)
; CHECK-NEXT:  [[ERASED]]:
; CHECK:       addq -8(%rax), %rax
; CHECK-NEXT:  jmpq *%rax
; CHECK-NEXT:  [[FREE]]:
; CHECK-NEXT:  pushq %rdi
; CHECK-NEXT:  movq %rsi, %rdi
; CHECK-NEXT:  callq effekt_frame_erase_object
; CHECK-NEXT:  popq %rdi
; CHECK-NEXT:  jmp [[ERASED]]
  %r = call effektcc i64 @callee(i64 %x) [ "deopt"(i64 1, ptr %object) ]
  %p = ptrtoint ptr %object to i64
  %s = add i64 %r, %p
  ret i64 %s
}

; Eleven integer arguments go in registers, r11, r14 and r15 are not among them, and
; a tail call neither needs a frame nor a check.
define effektcc void @arguments(ptr %f, i64 %a) {
; CHECK-LABEL: arguments:
; CHECK-NOT:   r14
; CHECK-NOT:   %r11
; CHECK:       jmp indirect
  musttail call effektcc void @indirect(ptr %f, i64 %a)
  ret void
}
define effektcc void @indirect(ptr %f, i64 %a) {
; CHECK-LABEL: indirect:
; CHECK:       jmpq *%r
  musttail call effektcc void %f(ptr %f, i64 %a)
  ret void
}

define effektcc void @full(i64 %a, i64 %b, i64 %c, i64 %d, i64 %e, i64 %f, i64 %g, i64 %h, i64 %i, i64 %j, i64 %k) {
; CHECK-LABEL: full:
; CHECK-NOT:   jmpq
; CHECK:       jmp many
  musttail call effektcc void @many(i64 %k, i64 %j, i64 %i, i64 %h, i64 %g, i64 %f, i64 %e, i64 %d, i64 %c, i64 %b, i64 %a)
  ret void
}

declare ptr @llvm.addressofreturnaddress.p0()
define effektcc ptr @return_address() {
; CHECK-LABEL: return_address:
; CHECK:       movq %r15, %rax
; CHECK-NEXT:  movq (%r15), %r11
; CHECK-NEXT:  jmpq *%r11
  %a = call ptr @llvm.addressofreturnaddress.p0()
  ret ptr %a
}

declare ptr @llvm.x86.effekt.get.stack()
declare void @llvm.x86.effekt.set.stack(ptr)
define effektcc ptr @stack(ptr %new) {
; CHECK-LABEL: stack:
; CHECK:       movq %r14, %rax
; CHECK-NEXT:  movq %rbx, %r14
; CHECK-NEXT:  movq (%r15), %r11
; CHECK-NEXT:  jmpq *%r11
  %old = call ptr @llvm.x86.effekt.get.stack()
  call void @llvm.x86.effekt.set.stack(ptr %new)
  ret ptr %old
}

; The target of an indirect call
define effektcc i64 @indirect_call(ptr %f, i64 %x) {
; CHECK-LABEL: indirect_call:
; CHECK:       movq %r11, (%r15)
; CHECK-NEXT:  jmpq *%r
  %r = call effektcc i64 %f(i64 %x)
  %s = add i64 %r, 1
  ret i64 %s
}

declare effektcc void @use(ptr)

; The address of a slot, and of the return address, in the frame with the slot
; for the return address of the call
define effektcc i64 @addresses() {
; CHECK-LABEL: addresses:
; CHECK:       leaq -[[FRAME:[0-9]+]](%r15), %r15
; CHECK:       leaq 8(%r15), %rbx
; CHECK:       movq %r11, (%r15)
; CHECK-NEXT:  jmp use
; CHECK:       leaq [[FRAME]](%r15), %rax
; CHECK:       leaq [[FRAME]](%r15), %r15
; CHECK-NEXT:  movq (%r15), %r11
; CHECK-NEXT:  jmpq *%r11
  %slot = alloca i64
  call effektcc void @use(ptr %slot) [ "deopt"() ]
  %a = call ptr @llvm.addressofreturnaddress.p0()
  %i = ptrtoint ptr %a to i64
  ret i64 %i
}

; Words of the result that are poison
define effektcc { i64, ptr, i64 } @poison(i64 %x) {
; CHECK-LABEL: poison:
; CHECK:       movq (%r15), %r11
; CHECK-NEXT:  jmpq *%r11
  %r = insertvalue { i64, ptr, i64 } poison, i64 %x, 0
  ret { i64, ptr, i64 } %r
}
