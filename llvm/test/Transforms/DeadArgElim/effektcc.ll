; RUN: opt -passes=deadargelim -S < %s | FileCheck %s

; Guaranteed tail calls between effektcc functions need no matching parameters,
; so dead arguments are removed from their callers and callees. The return type
; stays.

declare effektcc { i64, ptr } @external(i64)

; %dead is only passed around the loop.
define internal effektcc { i64, ptr } @loop(i64 %x, ptr %dead) {
; CHECK-LABEL: define internal effektcc { i64, ptr } @loop(i64 %x) {
; CHECK:         musttail call effektcc { i64, ptr } @loop(i64 %y)
; CHECK:         musttail call effektcc { i64, ptr } @external(i64 %x)
  %c = icmp eq i64 %x, 0
  br i1 %c, label %done, label %next
next:
  %y = sub i64 %x, 1
  %r = musttail call effektcc { i64, ptr } @loop(i64 %y, ptr %dead)
  ret { i64, ptr } %r
done:
  %e = musttail call effektcc { i64, ptr } @external(i64 %x)
  ret { i64, ptr } %e
}

; The address of this one is taken: it stays as it is.
define internal effektcc { i64, ptr } @address_taken(i64 %x, ptr %dead) {
; CHECK-LABEL: define internal effektcc { i64, ptr } @address_taken(i64 %x, ptr %dead) {
; CHECK:         musttail call effektcc { i64, ptr } @loop(i64 %x)
  %r = musttail call effektcc { i64, ptr } @loop(i64 %x, ptr %dead)
  ret { i64, ptr } %r
}

define effektcc { i64, ptr } @entry(ptr %p) {
; CHECK-LABEL: define effektcc { i64, ptr } @entry(
; CHECK:         call effektcc { i64, ptr } @loop(i64 10) [ "deopt"(i64 1, ptr %p) ]
; CHECK:         musttail call effektcc { i64, ptr } %f(i64 1, ptr %p)
  %r = call effektcc { i64, ptr } @loop(i64 10, ptr %p) [ "deopt"(i64 1, ptr %p) ]
  %a = extractvalue { i64, ptr } %r, 0
  store i64 %a, ptr %p
  store ptr @address_taken, ptr @g
  %f = load volatile ptr, ptr @g
  %s = musttail call effektcc { i64, ptr } %f(i64 1, ptr %p)
  ret { i64, ptr } %s
}
@g = global ptr null
