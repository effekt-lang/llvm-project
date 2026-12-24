//===- X86EffektFrames.cpp - Frames of effektcc functions on x86-64 -------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The frames of effektcc functions live on Effekt's stack, as on AArch64 (see
// AArch64EffektFrames.cpp). As there, a register of its own is the stack
// pointer: r15. r14 is the current stack, whose limit (the lowest address its
// frames may use) is at offset 16. rsp stays on the C stack, so C functions and
// signal handlers need no switch.
//
// So calls and returns between effektcc functions are jumps:
//   lea r11, [rip + ret]; mov [r15], r11; jmp callee; <offsets>; ret:
//   mov r11, [r15]; jmp r11
// The frame of a function that calls has a slot for the return address at its
// low end, so neither of them moves r15, and at the entry of a function r15
// points to its return address. The processor predicts such returns like other
// indirect jumps. With rsp as the stack pointer, it would predict native ones
// better in recursion, but wrongly after each switch of stacks, and each C call
// would need a switch to the C stack and back.
//
// There is no red zone on Effekt's stack.
//
// A frame is aligned like one on the C stack, to 16 bytes above its return
// address: SSE instructions rely on it, for example in C code inlined into an
// effektcc function. Growing and copying a stack keeps addresses modulo 16.
//
// A call with a "deopt" bundle becomes a statepoint, which records where its
// deopt operands are in the frame. The AsmPrinter writes a sharer and an eraser
// for the frame, and puts their offsets from the return address right before it,
// all as on AArch64 (see AArch64EffektFrames.cpp).
//
// This pass runs after prologue and epilogue insertion. In an effektcc function
// it
//  - replaces rsp, which the code until here uses, by r15,
//  - removes CFI, which would describe the C stack,
//  - checks the limit before each prologue, for the frame and the return
//    addresses of the calls in it, and before each call that no check
//    dominates, for them. If they do not fit, it saves the registers live there
//    that C does not preserve on the C stack, calls the C function
//    effektGrowStack(stack, stack pointer, size), which moves the stack, takes
//    the new r14 and r15 from its result and restores them,
//  - makes returns jumps (calls are statepoints, see X86MCInstLower.cpp).
// r11 is reserved in effektcc functions, for all of these.
//
//===----------------------------------------------------------------------===//

#include "X86.h"
#include "X86InstrBuilder.h"
#include "X86InstrInfo.h"
#include "X86Subtarget.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/CodeGen/LivePhysRegs.h"
#include "llvm/CodeGen/MachineDominators.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/StackMaps.h"
#include "llvm/IR/CallingConv.h"

using namespace llvm;

#define DEBUG_TYPE "x86-effekt-frames"

namespace {

class X86EffektFrames : public MachineFunctionPass {
public:
  static char ID;
  X86EffektFrames() : MachineFunctionPass(ID) {}

  StringRef getPassName() const override {
    return "X86 frames of effektcc functions on Effekt's stack";
  }

  bool runOnMachineFunction(MachineFunction &MF) override;

  MachineFunctionProperties getRequiredProperties() const override {
    return MachineFunctionProperties().setNoVRegs();
  }

private:
  const X86InstrInfo *TII = nullptr;
  const X86RegisterInfo *TRI = nullptr;

  void replaceStackPointer(MachineFunction &MF) const;
  void replaceStackPointer(MachineBasicBlock &MBB, int Slot,
                           bool &InFrame) const;
  void insertLimitCheck(MachineFunction &MF, MachineInstr &Start,
                        uint64_t Size) const;
};
char X86EffektFrames::ID = 0;

// The offset of the limit in a StackValue {rc, sp, limit, prompt, rest}.
constexpr unsigned LimitOffset = 16;

// What the calls in a function need below its frame: the slot for their return
// address, and the frame of Effekt's runtime function effekt_try, 16 bytes with
// the slot in it, which checks no limit.
constexpr unsigned ReturnAddresses = 24;

bool isCCall(const MachineInstr &MI) {
  return MI.isCall() && !MI.isReturn() && !isEffektStatepoint(MI);
}

// The registers live right before Start.
void liveBefore(LivePhysRegs &Live, MachineInstr &Start) {
  Live.addLiveOuts(*Start.getParent());
  for (MachineInstr &MI : llvm::reverse(*Start.getParent())) {
    Live.stepBackward(MI);
    if (&MI == &Start)
      break;
  }
}

} // namespace

// The code until here uses rsp as the stack pointer: replaces it by r15, and
// leaves rsp to the C functions called, which only need room for their stack
// arguments. rsp is effekt_c_stack.
//
// The frame of a function that calls effektcc functions gets 8 bytes more at its
// low end, where the calls put their return address. In the frame, r15 is 8
// below what the offsets from rsp are relative to. Those of statepoints stay, as
// the descriptors are relative to the end of the return address.
void X86EffektFrames::replaceStackPointer(MachineFunction &MF) const {
  bool CallsEffekt = false;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB)
      CallsEffekt |= isEffektStatepoint(MI);
  const int Slot = CallsEffekt ? 8 : 0;

  // the blocks reached so far, with whether the frame is there at their start
  SmallVector<std::pair<MachineBasicBlock *, bool>, 16> Work;
  SmallPtrSet<MachineBasicBlock *, 16> Seen;
  Work.push_back({&MF.front(), false});
  Seen.insert(&MF.front());
  while (!Work.empty()) {
    auto [MBB, InFrame] = Work.pop_back_val();
    replaceStackPointer(*MBB, Slot, InFrame);
    for (MachineBasicBlock *Succ : MBB->successors())
      if (Seen.insert(Succ).second)
        Work.push_back({Succ, InFrame});
  }
  // the others are unreachable
  for (MachineBasicBlock &MBB : MF)
    if (!Seen.contains(&MBB)) {
      bool InFrame = true;
      replaceStackPointer(MBB, Slot, InFrame);
    }
}

// InFrame: whether the frame is there, at the start and then at the end of MBB
void X86EffektFrames::replaceStackPointer(MachineBasicBlock &MBB, int Slot,
                                          bool &InFrame) const {
  auto Unexpected = [&](const char *What) {
    report_fatal_error(Twine("effektcc: unexpected ") + What + " in " +
                       MBB.getParent()->getName());
  };
  MachineInstr *CCall = nullptr;
  for (MachineInstr &MI : llvm::make_early_inc_range(MBB)) {
    const DebugLoc &DL = MI.getDebugLoc();
    const bool Setup = MI.getFlag(MachineInstr::FrameSetup);
    const bool Destroy = MI.getFlag(MachineInstr::FrameDestroy);

    if (MI.getOpcode() == X86::EFFEKT_CARGS_END) {
      // the arguments are already there (see X86TargetLowering::LowerCall)
      int Size = MI.getOperand(0).getImm() + 16;
      assert(CCall && "EFFEKT_CARGS_END without a call");
      addRegOffset(BuildMI(MBB, CCall, DL, TII->get(X86::LEA64r), X86::RSP),
                   X86::RSP, false, -Size);
      addRegOffset(BuildMI(MBB, std::next(CCall->getIterator()), DL,
                           TII->get(X86::LEA64r), X86::RSP),
                   X86::RSP, false, Size);
      MI.eraseFromParent();
      continue;
    }

    if ((Setup || Destroy) && MI.modifiesRegister(X86::RSP, TRI)) {
      // the one instruction that makes the frame, or frees it
      if (InFrame != Destroy)
        Unexpected("prologue or epilogue");
      InFrame = Setup;
      int64_t Size = MBB.getParent()->getFrameInfo().getStackSize() + Slot;
      if (!isInt<32>(Size))
        Unexpected("size of the frame");
      addRegOffset(BuildMI(MBB, MI, DL, TII->get(X86::LEA64r), X86::R15),
                   X86::R15, false, Setup ? -int(Size) : int(Size))
          .setMIFlags(MI.getFlags());
      MI.eraseFromParent();
      continue;
    }
    if (MI.getOpcode() == X86::PUSH64r || MI.getOpcode() == X86::POP64r)
      Unexpected("push or pop");

    if (isCCall(MI))
      CCall = &MI;
    if (isEffektStatepoint(MI) && !InFrame)
      Unexpected("call without a frame");

    const int Shift = InFrame && !isEffektStatepoint(MI) ? Slot : 0;
    if (Shift != 0 && MI.getOpcode() == X86::MOV64rr &&
        MI.getOperand(1).getReg() == X86::RSP) {
      addRegOffset(BuildMI(MBB, MI, DL, TII->get(X86::LEA64r),
                           MI.getOperand(0).getReg()),
                   X86::R15, false, Shift);
      MI.eraseFromParent();
      continue;
    }
    for (unsigned I = 0, E = MI.getNumExplicitOperands(); I < E; ++I) {
      MachineOperand &MO = MI.getOperand(I);
      if (!MO.isReg() || MO.getReg() != X86::RSP)
        continue;
      MO.setReg(X86::R15);
      if (Shift == 0 || MI.isDebugInstr())
        continue;
      // base, scale, index, displacement, segment
      if (I + 4 >= E || !MI.getOperand(I + 1).isImm() ||
          !MI.getOperand(I + 2).isReg() || !MI.getOperand(I + 3).isImm() ||
          !MI.getOperand(I + 4).isReg())
        Unexpected("use of the stack pointer");
      MI.getOperand(I + 3).setImm(MI.getOperand(I + 3).getImm() + Shift);
    }
  }
}

// Splits the block of Start before it: the first part checks that Size bytes
// fit below r15 and falls through to the rest, or goes to a block at the end of
// the function that grows the stack first.
void X86EffektFrames::insertLimitCheck(MachineFunction &MF, MachineInstr &Start,
                                       uint64_t Size) const {
  DebugLoc DL;
  const MachineRegisterInfo &MRI = MF.getRegInfo();
  MachineBasicBlock &MBB = *Start.getParent();
  LivePhysRegs Live(*TRI);
  liveBefore(Live, Start);
  if (!Live.available(MRI, X86::EFLAGS))
    report_fatal_error("effektcc: the flags are live where Effekt's stack "
                       "limit is checked in " + MF.getName());
  if (!isInt<32>(Size))
    report_fatal_error("effektcc: a frame of 2 GiB or more in " + MF.getName());

  MachineBasicBlock *Rest = MF.CreateMachineBasicBlock(MBB.getBasicBlock());
  MF.insert(std::next(MBB.getIterator()), Rest);
  Rest->splice(Rest->end(), &MBB, Start.getIterator(), MBB.end());
  Rest->transferSuccessorsAndUpdatePHIs(&MBB);
  MachineBasicBlock *Grow = MF.CreateMachineBasicBlock(MBB.getBasicBlock());
  MF.push_back(Grow);

  // lea r11, [r15 - Size]; cmp r11, [r14 + 16]; jb Grow
  addRegOffset(BuildMI(&MBB, DL, TII->get(X86::LEA64r), X86::R11),
               X86::R15, false, -int(Size));
  addRegOffset(
      BuildMI(&MBB, DL, TII->get(X86::CMP64rm)).addReg(X86::R11), X86::R14,
      false, LimitOffset);
  BuildMI(&MBB, DL, TII->get(X86::JCC_1)).addMBB(Grow).addImm(X86::COND_B);
  MBB.addSuccessor(Rest);
  MBB.addSuccessor(Grow);

  // The live registers that C does not preserve, with instructions that save
  // and restore all of them that is live.
  struct Slot {
    MCRegister Reg;
    unsigned Store, Load, Bytes;
  };
  SmallVector<Slot, 16> Slots;
  for (MCPhysReg Reg : {X86::RAX, X86::RCX, X86::RDX, X86::RSI, X86::RDI,
                        X86::R8, X86::R9, X86::R10})
    if (!Live.available(MRI, Reg))
      Slots.push_back({Reg, X86::MOV64mr, X86::MOV64rm, 8});
  const bool HasEVEX = MF.getSubtarget<X86Subtarget>().hasAVX512();
  for (unsigned I = 0; I < (HasEVEX ? 32 : 16); ++I) {
    MCRegister X = X86::XMM0 + I, Y = X86::YMM0 + I, Z = X86::ZMM0 + I;
    if (HasEVEX && Live.contains(Z))
      Slots.push_back({Z, X86::VMOVUPSZmr, X86::VMOVUPSZrm, 64});
    else if (Live.contains(Y)) {
      if (I >= 16) // YMM16 and up need more than AVX512F; save all of it
        Slots.push_back({Z, X86::VMOVUPSZmr, X86::VMOVUPSZrm, 64});
      else
        Slots.push_back({Y, X86::VMOVUPSYmr, X86::VMOVUPSYrm, 32});
    } else if (!Live.available(MRI, X)) {
      if (I >= 16)
        Slots.push_back({Z, X86::VMOVUPSZmr, X86::VMOVUPSZrm, 64});
      else
        Slots.push_back({X, X86::MOVUPSmr, X86::MOVUPSrm, 16});
    }
  }
  for (unsigned I = 0; I < 8; ++I)
    if (!Live.available(MRI, X86::K0 + I))
      report_fatal_error("effektcc: a mask register is live where Effekt's "
                         "stack limit is checked in " + MF.getName());
  uint64_t SaveArea = 0;
  for (const Slot &S : Slots)
    SaveArea += S.Bytes;
  SaveArea = alignTo(SaveArea, 16);

  // save; mov rdi, r14; mov rsi, r15; mov edx, Size; call effektGrowStack;
  // mov r14, rax; mov r15, rdx; restore; jmp Rest
  if (SaveArea > 0)
    addRegOffset(BuildMI(Grow, DL, TII->get(X86::LEA64r), X86::RSP), X86::RSP,
                 false, -int(SaveArea));
  uint64_t Offset = 0;
  for (const Slot &S : Slots) {
    addRegOffset(BuildMI(Grow, DL, TII->get(S.Store)), X86::RSP, false, Offset)
        .addReg(S.Reg);
    Offset += S.Bytes;
  }
  BuildMI(Grow, DL, TII->get(X86::MOV64rr), X86::RDI).addReg(X86::R14);
  BuildMI(Grow, DL, TII->get(X86::MOV64rr), X86::RSI).addReg(X86::R15);
  BuildMI(Grow, DL, TII->get(X86::MOV32ri), X86::EDX).addImm(Size);
  BuildMI(Grow, DL, TII->get(X86::CALL64pcrel32))
      .addExternalSymbol("effektGrowStack")
      .addRegMask(TRI->getCallPreservedMask(MF, CallingConv::C))
      .addReg(X86::RDI, RegState::Implicit)
      .addReg(X86::RSI, RegState::Implicit)
      .addReg(X86::RDX, RegState::Implicit)
      .addReg(X86::RAX, RegState::ImplicitDefine)
      .addReg(X86::RDX, RegState::ImplicitDefine);
  BuildMI(Grow, DL, TII->get(X86::MOV64rr), X86::R14).addReg(X86::RAX);
  BuildMI(Grow, DL, TII->get(X86::MOV64rr), X86::R15).addReg(X86::RDX);
  Offset = 0;
  for (const Slot &S : Slots) {
    addRegOffset(BuildMI(Grow, DL, TII->get(S.Load), S.Reg), X86::RSP, false,
                 Offset);
    Offset += S.Bytes;
  }
  if (SaveArea > 0)
    addRegOffset(BuildMI(Grow, DL, TII->get(X86::LEA64r), X86::RSP), X86::RSP,
                 false, SaveArea);
  BuildMI(Grow, DL, TII->get(X86::JMP_1)).addMBB(Rest);
  Grow->addSuccessor(Rest);

  fullyRecomputeLiveIns({Grow, Rest});
}

bool llvm::isEffektStatepoint(const MachineInstr &MI) {
  return MI.getOpcode() == TargetOpcode::STATEPOINT &&
         StatepointOpers(&MI).getCallingConv() == CallingConv::Effekt;
}

// The same as on AArch64 (see AArch64EffektFrames.cpp).
SmallVector<uint32_t, 8> llvm::effektFrameDescriptor(const MachineInstr &MI) {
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

  SmallVector<uint32_t, 8> Entries;
  for (uint64_t Pair = 0; Pair < NumDeopt / 2; ++Pair) {
    bool IsConstant;
    int64_t Kind = Next(IsConstant);
    if (!IsConstant)
      report_fatal_error(
          "effektcc: the kind of a deopt operand is not a constant");
    int64_t Offset = Next(IsConstant);
    // a constant value is null: nothing to share or erase
    Entries.push_back(IsConstant ? 0
                                 : uint32_t(((Offset + (Kind >> 2)) << 2) |
                                            (Kind & 3)));
  }
  return Entries;
}

INITIALIZE_PASS(X86EffektFrames, DEBUG_TYPE,
                "X86 frames of effektcc functions on Effekt's stack", false,
                false)

bool X86EffektFrames::runOnMachineFunction(MachineFunction &MF) {
  if (MF.getFunction().getCallingConv() != CallingConv::Effekt)
    return false;

  TII = MF.getSubtarget<X86Subtarget>().getInstrInfo();
  TRI = MF.getSubtarget<X86Subtarget>().getRegisterInfo();

  replaceStackPointer(MF);

  // the first instruction of each block with a prologue; nothing before the
  // prologue moves the stack pointer
  SmallVector<MachineInstr *, 2> Prologues;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB)
      if (MI.getFlag(MachineInstr::FrameSetup) && !MI.isCFIInstruction()) {
        Prologues.push_back(&MBB.front());
        break;
      }

  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : llvm::make_early_inc_range(MBB))
      if (MI.isCFIInstruction()) {
        if (llvm::is_contained(Prologues, &MI))
          *llvm::find(Prologues, &MI) = &*std::next(MI.getIterator());
        MI.eraseFromParent();
      }

  // The checks: before each prologue, and before each call that no check
  // dominates. Outside the frame, r15 is where it was at entry, so a check
  // covers the calls it dominates.
  SmallVector<std::pair<MachineInstr *, uint64_t>, 4> Checks;
  bool HasCalls = false;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB)
      HasCalls |= isEffektStatepoint(MI);
  uint64_t FrameSize = MF.getFrameInfo().getStackSize();
  uint64_t Below = HasCalls ? ReturnAddresses : 0;
  if (FrameSize > 0)
    for (MachineInstr *Start : Prologues)
      Checks.push_back({Start, FrameSize + Below});
  if (HasCalls) {
    MachineDominatorTree MDT(MF);
    for (MachineBasicBlock *MBB :
         ReversePostOrderTraversal<MachineFunction *>(&MF))
      for (MachineInstr &MI : *MBB)
        if (isEffektStatepoint(MI) && llvm::none_of(Checks, [&](auto &Check) {
              return MDT.dominates(Check.first, &MI);
            }))
          Checks.push_back({&MI, Below});
  }

  for (auto &[Start, Size] : Checks)
    insertLimitCheck(MF, *Start, Size);

  // Returns: mov r11, [r15]; jmp r11
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : llvm::make_early_inc_range(MBB)) {
      if (MI.getOpcode() != X86::RET64)
        continue;
      const DebugLoc &DL = MI.getDebugLoc();
      addRegOffset(BuildMI(MBB, MI, DL, TII->get(X86::MOV64rm), X86::R11),
                   X86::R15, false, 0);
      auto Jump = BuildMI(MBB, MI, DL, TII->get(X86::TAILJMPr64))
                      .addReg(X86::R11, RegState::Kill);
      for (const MachineOperand &MO : MI.operands())
        if (MO.isReg() && MO.isUse())
          Jump.addReg(MO.getReg(),
                      RegState::Implicit | getUndefRegState(MO.isUndef()));
      MI.eraseFromParent();
    }

  return true;
}

FunctionPass *llvm::createX86EffektFramesPass() {
  return new X86EffektFrames();
}
