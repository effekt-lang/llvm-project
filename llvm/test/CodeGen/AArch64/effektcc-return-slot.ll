; RUN: llc -mtriple=arm64-apple-macosx -reserve-regs-for-regalloc=X20,X21 -verify-machineinstrs < %s | FileCheck %s

; A frame has a slot for the return address of the calls in it, at its low end:
; calls and returns do not move x21. A function that only tail calls has none.

declare effektcc i64 @g(i64)

define effektcc i64 @calls(i64 %x) {
; CHECK-LABEL: _calls:
; CHECK:       sub x21, x21, #16
; CHECK:       adr x16, [[RET:Ltmp[0-9]+]]
; CHECK-NEXT:  str x16, [x21]
; CHECK-NEXT:  b _g
; CHECK:       [[RET]]:
; CHECK:       ldr {{x[0-9]+}}, [x21, #8]
; CHECK:       add x21, x21, #16
; CHECK:       ldr x16, [x21]
; CHECK-NEXT:  br x16
  %y = call effektcc i64 @g(i64 %x) [ "deopt"() ]
  %z = add i64 %x, %y
  ret i64 %z
}

define effektcc i64 @tail(i64 %x) {
; CHECK-LABEL: _tail:
; CHECK-NOT:   x21
; CHECK:       b _g
  %y = musttail call effektcc i64 @g(i64 %x)
  ret i64 %y
}
