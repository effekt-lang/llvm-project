; RUN: llc -mtriple=arm64-apple-macosx -reserve-regs-for-regalloc=X20,X21 -verify-machineinstrs < %s | FileCheck %s

; The sharer and the eraser of a frame count references in place, and call only
; to free an object, out of line. The kinds are 1 for an object, which may be
; null, 2 for a resumption, and 0 for a value of unknown kind.

declare effektcc void @g()
declare void @use(ptr, ptr, ptr)

define effektcc void @f(ptr %object, ptr %resumption) {
; CHECK-LABEL: f:
; CHECK:       {{^}}Leffekt_sharer0:
; CHECK:       ldr x1, [x0, #[[OBJECT:[0-9]+]]]
; CHECK-NEXT:  cbz x1, [[DONE:Ltmp[0-9]+]]
; CHECK-NEXT:  ldr x2, [x1]
; CHECK-NEXT:  add x2, x2, #1
; CHECK-NEXT:  str x2, [x1]
; CHECK-NEXT:  [[DONE]]:
; CHECK-NEXT:  ldr x1, [x0{{.*}}]
; CHECK-NEXT:  ldr x2, [x1]
; CHECK-NEXT:  add x2, x2, #1
; CHECK-NEXT:  str x2, [x1]
; CHECK-NOT:   bl
; CHECK:       br x1
; CHECK:       {{^}}Leffekt_eraser0:
; CHECK:       ldr x1, [x0, #[[OBJECT]]]
; CHECK-NEXT:  cbz x1, [[DONE:Ltmp[0-9]+]]
; CHECK-NEXT:  ldr x2, [x1]
; CHECK-NEXT:  cbz x2, [[FREE:Ltmp[0-9]+]]
; CHECK-NEXT:  sub x2, x2, #1
; CHECK-NEXT:  str x2, [x1]
; CHECK-NEXT:  [[DONE]]:
; CHECK-NEXT:  stp x0, x30, [sp, #-16]!
; CHECK-NEXT:  ldr x0, [x0{{.*}}]
; CHECK-NEXT:  bl _effekt_frame_erase_resumption
; CHECK-NEXT:  ldp x0, x30, [sp], #16
; CHECK:       br x1
; CHECK-NEXT:  [[FREE]]:
; CHECK-NEXT:  stp x0, x30, [sp, #-16]!
; CHECK-NEXT:  mov x0, x1
; CHECK-NEXT:  bl _effekt_frame_erase_object
; CHECK-NEXT:  ldp x0, x30, [sp], #16
; CHECK-NEXT:  b [[DONE]]
  call effektcc void @g() [ "deopt"(i64 1, ptr %object, i64 2, ptr %resumption) ]
  call void @use(ptr %object, ptr %resumption, ptr null)
  ret void
}
