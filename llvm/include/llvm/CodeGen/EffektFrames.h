//===- EffektFrames.h - Frames of effektcc functions ------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// What the targets share in putting the frames of effektcc functions on
// Effekt's stack (see AArch64EffektFrames.cpp and X86EffektFrames.cpp).
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CODEGEN_EFFEKTFRAMES_H
#define LLVM_CODEGEN_EFFEKTFRAMES_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/MC/MCRegister.h"
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace llvm {

class LivePhysRegs;
class MachineBasicBlock;
class MachineFunction;
class MachineInstr;
class MCStreamer;
class MCSymbol;

/// The offset of the limit in a StackValue {rc, sp, limit, prompt, rest} of
/// Effekt's runtime: the lowest address the frames of the stack may use.
constexpr unsigned EffektStackLimitOffset = 16;

/// A call between effektcc functions that carries a frame descriptor: a
/// statepoint (from a call with a "deopt" bundle) to an effektcc function.
bool isEffektStatepoint(const MachineInstr &MI);

/// Adds the registers live right before Start to Live, which is empty.
void addEffektLiveBefore(LivePhysRegs &Live, MachineInstr &Start);

/// A place where an effektcc function has to check that Size bytes fit on
/// Effekt's stack below its stack pointer: right before Start.
struct EffektLimitCheck {
  MachineInstr *Start;
  uint64_t Size;
};

/// Removes CFI, which would describe the native stack, and returns the checks
/// an effektcc function needs: before each prologue, for the frame and what the
/// calls in it need below it (Below bytes), and before each call that no check
/// dominates, for them. Runs after prologue and epilogue insertion. A check
/// changes Flags, so it is an error if they are live there.
SmallVector<EffektLimitCheck, 4>
prepareEffektLimitChecks(MachineFunction &MF, uint64_t Below, MCRegister Flags);

/// Splits the block of Start before it, for a check at its end, and returns the
/// rest, to which it falls through, and a new block at the end of the function,
/// which is to grow the stack and go on with the rest.
std::pair<MachineBasicBlock *, MachineBasicBlock *>
splitForEffektLimitCheck(MachineInstr &Start);

/// The sharers and erasers of the frames that the calls of a function return
/// to, one of each per layout.
class EffektFrameRoutines {
public:
  /// Emits what precedes the return address of a call: the offsets from it to
  /// the sharer and to the eraser of the frame, then its label, Ret.
  /// SlotInFrame: whether LLVM's frame has the slot for the return address, at
  /// its low end; for the sharers, the frame starts after it.
  void emitDescriptor(MCStreamer &OS, const MachineInstr &MI, MCSymbol *Ret,
                      bool SlotInFrame);

  /// Calls Emit for each sharer and eraser, at the end of the function, and
  /// forgets them. An entry stands for a value in the frame, as
  /// (offset << 2) | kind.
  void
  emitRoutines(function_ref<void(MCSymbol *Symbol, ArrayRef<uint64_t> Entries,
                                 uint64_t FrameSize, bool Share)>
                   Emit);

private:
  // the entries, then the frame size
  using Layout = std::vector<uint64_t>;
  std::map<Layout, std::pair<MCSymbol *, MCSymbol *>> Routines;
};

} // namespace llvm

#endif // LLVM_CODEGEN_EFFEKTFRAMES_H
