//===- EffektFrames.cpp - Frames of effektcc functions --------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "llvm/CodeGen/EffektFrames.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/CodeGen/LivePhysRegs.h"
#include "llvm/CodeGen/MachineDominators.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/StackMaps.h"
#include "llvm/CodeGen/TargetSubtargetInfo.h"
#include "llvm/IR/CallingConv.h"
#include "llvm/IR/Function.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCExpr.h"
#include "llvm/MC/MCStreamer.h"

using namespace llvm;

bool llvm::isEffektStatepoint(const MachineInstr &MI) {
  return MI.getOpcode() == TargetOpcode::STATEPOINT &&
         StatepointOpers(&MI).getCallingConv() == CallingConv::Effekt;
}

// The entries of the frame descriptor of an effekt statepoint, after prologue
// and epilogue insertion: per pair of deopt operands, the offset of a value in
// the frame and its kind, as (offset << 2) | kind. Values that are null are
// left out: there is nothing to share or erase.
static std::vector<uint64_t> frameDescriptor(const MachineInstr &MI) {
  StatepointOpers SOpers(&MI);
  unsigned I = SOpers.getNumDeoptArgsIdx();
  uint64_t NumDeopt = MI.getOperand(I).getImm();
  ++I;
  if (NumDeopt % 2 != 0)
    report_fatal_error("effektcc: deopt operands come in pairs");

  // the next location: a constant, or an offset in the frame, which is direct
  // (a slot) or indirect (a spilled value)
  auto Next = [&](bool &IsConstant) -> int64_t {
    const MachineOperand &Kind = MI.getOperand(I);
    if (!Kind.isImm())
      report_fatal_error("effektcc: a value of a frame is not on the stack");
    switch (Kind.getImm()) {
    case StackMaps::ConstantOp:
      IsConstant = true;
      I += 2;
      return MI.getOperand(I - 1).getImm();
    case StackMaps::DirectMemRefOp:
      IsConstant = false;
      I += 3;
      return MI.getOperand(I - 1).getImm();
    case StackMaps::IndirectMemRefOp:
      IsConstant = false;
      I += 4;
      return MI.getOperand(I - 1).getImm();
    default:
      report_fatal_error("effektcc: unexpected deopt operand");
    }
  };

  std::vector<uint64_t> Entries;
  for (uint64_t Pair = 0; Pair < NumDeopt / 2; ++Pair) {
    bool IsConstant;
    int64_t Kind = Next(IsConstant);
    if (!IsConstant)
      report_fatal_error(
          "effektcc: the kind of a deopt operand is not a constant");
    int64_t Offset = Next(IsConstant);
    if (!IsConstant)
      Entries.push_back(uint32_t(((Offset + (Kind >> 2)) << 2) | (Kind & 3)));
  }
  return Entries;
}

void llvm::addEffektLiveBefore(LivePhysRegs &Live, MachineInstr &Start) {
  Live.addLiveOuts(*Start.getParent());
  for (MachineInstr &MI : llvm::reverse(*Start.getParent())) {
    Live.stepBackward(MI);
    if (&MI == &Start)
      break;
  }
}

SmallVector<EffektLimitCheck, 4>
llvm::prepareEffektLimitChecks(MachineFunction &MF, uint64_t Below,
                               MCRegister Flags) {
  bool HasCalls = false;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : llvm::make_early_inc_range(MBB)) {
      HasCalls |= isEffektStatepoint(MI);
      if (MI.isCFIInstruction())
        MI.eraseFromParent();
    }
  if (!HasCalls)
    Below = 0;

  // Before the first instruction of each block with a prologue: the stack
  // adjustment of a prologue may have been folded into a later instruction,
  // past some that set the flags; nothing before the prologue moves the stack
  // pointer.
  SmallVector<EffektLimitCheck, 4> Checks;
  uint64_t FrameSize = MF.getFrameInfo().getStackSize();
  if (FrameSize > 0)
    for (MachineBasicBlock &MBB : MF)
      if (llvm::any_of(MBB, [](const MachineInstr &MI) {
            return MI.getFlag(MachineInstr::FrameSetup);
          }))
        Checks.push_back({&MBB.front(), FrameSize + Below});

  // Outside the frame, the stack pointer is where it was at entry, so a check
  // covers the calls it dominates.
  if (HasCalls) {
    MachineDominatorTree MDT(MF);
    for (MachineBasicBlock *MBB :
         ReversePostOrderTraversal<MachineFunction *>(&MF))
      for (MachineInstr &MI : *MBB)
        if (isEffektStatepoint(MI) &&
            llvm::none_of(Checks, [&](const EffektLimitCheck &Check) {
              return MDT.dominates(Check.Start, &MI);
            }))
          Checks.push_back({&MI, Below});
  }

  for (const EffektLimitCheck &Check : Checks) {
    LivePhysRegs Live(*MF.getSubtarget().getRegisterInfo());
    addEffektLiveBefore(Live, *Check.Start);
    if (!Live.available(MF.getRegInfo(), Flags))
      report_fatal_error("effektcc: the flags are live where Effekt's stack "
                         "limit is checked in " +
                         MF.getName());
  }
  return Checks;
}

std::pair<MachineBasicBlock *, MachineBasicBlock *>
llvm::splitForEffektLimitCheck(MachineInstr &Start) {
  MachineBasicBlock &MBB = *Start.getParent();
  MachineFunction &MF = *MBB.getParent();
  MachineBasicBlock *Rest = MF.CreateMachineBasicBlock(MBB.getBasicBlock());
  MF.insert(std::next(MBB.getIterator()), Rest);
  Rest->splice(Rest->end(), &MBB, Start.getIterator(), MBB.end());
  Rest->transferSuccessorsAndUpdatePHIs(&MBB);
  MachineBasicBlock *Grow = MF.CreateMachineBasicBlock(MBB.getBasicBlock());
  MF.push_back(Grow);
  MBB.addSuccessor(Rest);
  MBB.addSuccessor(Grow);
  Grow->addSuccessor(Rest);
  return {Rest, Grow};
}

void EffektFrameRoutines::emitDescriptor(MCStreamer &OS, const MachineInstr &MI,
                                         MCSymbol *Ret) {
  MCContext &Context = OS.getContext();
  // The frame is the caller's frame on Effekt's stack; a caller of another
  // convention has its frame on the native stack.
  const MachineFunction &MF = *MI.getMF();
  uint64_t FrameSize = MF.getFunction().getCallingConv() == CallingConv::Effekt
                           ? MF.getFrameInfo().getStackSize()
                           : 0;
  Layout L = frameDescriptor(MI);
  L.push_back(FrameSize);
  auto [It, Inserted] = Routines.try_emplace(std::move(L));
  if (Inserted)
    It->second = {Context.createTempSymbol("effekt_sharer"),
                  Context.createTempSymbol("effekt_eraser")};
  for (MCSymbol *Routine : {It->second.first, It->second.second})
    OS.emitValue(
        MCBinaryExpr::createSub(MCSymbolRefExpr::create(Routine, Context),
                                MCSymbolRefExpr::create(Ret, Context), Context),
        8);
  OS.emitLabel(Ret);
}

void EffektFrameRoutines::emitRoutines(
    function_ref<void(MCSymbol *, ArrayRef<uint64_t>, uint64_t, bool)> Emit) {
  for (auto &[Layout, Symbols] : Routines) {
    ArrayRef<uint64_t> Entries = ArrayRef(Layout).drop_back();
    Emit(Symbols.first, Entries, Layout.back(), /*Share=*/true);
    Emit(Symbols.second, Entries, Layout.back(), /*Share=*/false);
  }
  Routines.clear();
}
