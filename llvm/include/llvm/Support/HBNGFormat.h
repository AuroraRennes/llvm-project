//===- llvm/Support/HBNGFormat.h - HBNG block table format ------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The layout of the HBNG block table (.hbngbbt), its index (.hbngidx), the
// untracked ranges (.hbngskip) and the format version (.hbnginfo), shared by
// the AArch64 AsmPrinter, which emits the table, and llvm-hbng-postlink, which
// sorts, indexes and checks it after the link.
//
// A table entry, little-endian, 4-aligned:
//   uint32_t BlockAddr;   the block's first instruction
//   uint32_t AnnotAddr;   the block's annotations in .hbngannot
//   uint16_t Count;       instruction count; the top bit is set when the
//                         block's last instruction is a waypoint (a branch,
//                         call, return or isb)
//   uint16_t NumSends;
//   uint16_t NumWords;    the block's annotation words (0 with text)
//   uint16_t SendIndex[NumSends];  the instruction of each send, in channel
//                                  order (twice for an stp)
//   padding to 4 bytes
//
// Each object writes its annotations in the order of its entries, so the
// linked table and .hbngannot are in the same order, and a block's annotations
// run from its AnnotAddr to the next entry's (the last one's to the end of
// .hbngannot); the post-link step sorts both by block address.
//
// An index record: uint32_t BlockAddr; uint32_t EntryOffset (from the start of
// the sorted .hbngbbt). Records are sorted by address.
//
// A skip range: uint32_t Start; uint32_t End (exclusive).
//
// .hbnginfo: uint16_t Version; uint16_t Format (AnnotFormat).
//
// .hbngfmt, in each object, not loaded: one byte, its AnnotFormat. The
// post-link step checks that they agree and replaces them with .hbnginfo.
//
// .hbngforms, not loaded, binary annotations only: per block, uint32_t
// BlockAddr; uint16_t NumForms; then per form uint16_t its first
// instruction's index and uint16_t its first word's index; padding to 4.
//
// The annotations of a binary build are 32-bit little-endian words, kind in
// bits 31:29 (namespace word below). The words of a block run in order; an
// extension word (kind 7) belongs to the last word of another kind before it.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_SUPPORT_HBNGFORMAT_H
#define LLVM_SUPPORT_HBNGFORMAT_H

#include <cstddef>
#include <cstdint>

namespace llvm {
namespace hbng {

/// Bumped with any change to the entry, the index or the annotations.
constexpr uint16_t FormatVersion = 2;

enum class AnnotFormat : uint8_t { Text = 0, Binary = 1 };

constexpr const char *TableSection = ".hbngbbt";
constexpr const char *AnnotSection = ".hbngannot";
constexpr const char *IndexSection = ".hbngidx";
constexpr const char *SkipSection = ".hbngskip";
constexpr const char *InfoSection = ".hbnginfo";
constexpr const char *FormatSection = ".hbngfmt";
constexpr const char *FormsSection = ".hbngforms";

constexpr unsigned EntryAlign = 4;
/// The fixed part of an entry: two addresses, the count, the send count and
/// the word count.
constexpr unsigned EntryHeaderSize = 14;
constexpr unsigned EntryAnnotOffset = 4;
constexpr unsigned EntryCountOffset = 8;
constexpr unsigned EntryNumSendsOffset = 10;
constexpr unsigned EntryNumWordsOffset = 12;
constexpr unsigned SendIndexSize = 2;
constexpr uint16_t WaypointBit = 0x8000;
constexpr unsigned MaxBlockInstrs = 0x7fff;

/// The most sends of one block: a value code names each.
constexpr unsigned MaxBlockSends = 32;

constexpr unsigned IndexRecordSize = 8;
constexpr unsigned SkipRecordSize = 8;
constexpr unsigned InfoSize = 4;

/// The size of an entry with NumSends sends, padding included.
constexpr size_t entrySize(unsigned NumSends) {
  return (EntryHeaderSize + SendIndexSize * NumSends + EntryAlign - 1) &
         ~size_t(EntryAlign - 1);
}

namespace word {

// Bit 31: X or V; bits 30:29: register operation, load, store, or the
// fourth column.
enum Kind : uint32_t {
  KindReg = 0,    // Xd <- Xa | Xb
  KindLoad = 1,   // Xd <- [Xd |] M[addr .. +n]
  KindStore = 2,  // M[addr .. +n] <- [M |] Xr
  KindOther = 3,  // bit 28 clear: <SP> or <FP> <- an address; set: control
  KindVReg = 4,   // V register operations, the operation in bits 1:0
  KindVLoad = 5,  // V[s ..] <- [V |] M[addr .. +n], byte for byte
  KindVStore = 6, // M[addr .. +n] <- [M |] V[s ..], byte for byte
  KindExt = 7,    // an extension word
};
constexpr uint32_t kindOf(uint32_t W) { return W >> 29; }
constexpr bool isControl(uint32_t W) {
  return kindOf(W) == KindOther && (W >> 28 & 1);
}

// Register fields, 6 bits at 28:23, 22:17 and 16:11: a 5-bit number and a
// T bit (bit 0). X: 0-30 X0-X30, 31 the zero register; with T, 0-3 the
// temporaries and 31 the SP register's tag. V: 0-31 V0-V31; with T, 0-3 the
// V temporaries and 31 zeros.
constexpr unsigned ZeroReg = 31;
constexpr unsigned SPTagReg = 31; // with T
constexpr unsigned NumTemps = 4;
constexpr unsigned VZero = 31; // with T
constexpr uint32_t field(unsigned N, bool T) { return N << 1 | uint32_t(T); }
constexpr unsigned fieldD(uint32_t W) { return W >> 23 & 63; }
constexpr unsigned fieldA(uint32_t W) { return W >> 17 & 63; }
constexpr unsigned fieldB(uint32_t W) { return W >> 11 & 63; }

constexpr uint32_t reg(uint32_t D, uint32_t A, uint32_t B) {
  return KindReg << 29 | D << 23 | A << 17 | B << 11;
}

// A value code, in a memory or value word's base and in an INDEX word: a
// send, a held value, SP, FP, or nothing (the address is its offset).
constexpr unsigned HeldCode = 32; // 32-60, not yet used
constexpr unsigned SPCode = 61;
constexpr unsigned FPCode = 62;
constexpr unsigned NoneCode = 63;

// Memory words (kinds 1, 2, 5, 6): register, OR-in bit, base, size, offset.
// The size is log2 of the length (X up to 6, V up to 4), or SizeLength for a
// LENGTH word. An offset that doesn't fit is 0, the whole in OFFSET words.
constexpr unsigned SizeLength = 7;
constexpr unsigned MaxLogSize = 6, MaxVLogSize = 4;
constexpr int OffBits = 13; // signed
constexpr uint32_t mem(Kind K, uint32_t R, bool Acc, unsigned Base,
                       unsigned Size, int32_t Off) {
  return uint32_t(K) << 29 | R << 23 | uint32_t(Acc) << 22 | Base << 16 |
         Size << 13 | (uint32_t(Off) & 0x1fff);
}
constexpr bool memAcc(uint32_t W) { return W >> 22 & 1; }
constexpr unsigned memBase(uint32_t W) { return W >> 16 & 63; }
constexpr unsigned memSize(uint32_t W) { return W >> 13 & 7; }
constexpr int32_t memOff(uint32_t W) {
  return int32_t(W << 19) >> 19;
}

// <SP> or <FP> <- an address, with a memory word's base and offset.
enum ValueDst : uint32_t { DstSP = 0, DstFP = 1 };
constexpr uint32_t value(ValueDst D, unsigned Base, int32_t Off) {
  return KindOther << 29 | uint32_t(D) << 27 | Base << 16 |
         (uint32_t(Off) & 0x1fff);
}

enum ControlOp : uint32_t { OpSvc = 0, OpAlarm = 1 };
constexpr uint32_t control(ControlOp Op) {
  return KindOther << 29 | 1u << 28 | uint32_t(Op) << 24;
}

// V register operations, in bits 1:0.
enum VOp : uint32_t { VGroup = 0, VMove = 1, VFromX = 2, VToX = 3 };
// Vd[0 : len] <- Va[0 : len] | Vb[0 : len] per g, Z clearing Vd[len : 16].
constexpr uint32_t vgroup(uint32_t D, uint32_t A, uint32_t B, unsigned LogLen,
                          unsigned LogG, bool Z) {
  return KindVReg << 29 | D << 23 | A << 17 | B << 11 | LogLen << 8 |
         LogG << 5 | uint32_t(Z) << 4 | VGroup;
}
// Vd[s : s+n] <- Va[t : t+n], Z clearing Vd[s+n : 16].
constexpr uint32_t vmove(uint32_t D, uint32_t A, unsigned S, unsigned T,
                         unsigned N, bool Z) {
  return KindVReg << 29 | D << 23 | A << 17 | S << 13 | T << 9 |
         (N - 1) << 5 | uint32_t(Z) << 4 | VMove;
}
// FROMX: every byte of Vd[s : s+n] <- Xa | Xb; TOX: Xd <- the union of
// Va[s : s+n] | Xb.
constexpr uint32_t vx(VOp Op, uint32_t D, uint32_t A, uint32_t B, unsigned S,
                      unsigned N) {
  return KindVReg << 29 | D << 23 | A << 17 | B << 11 | S << 7 |
         (N - 1) << 3 | uint32_t(Op);
}

// Extension words: sub-kind in bits 28:26, payload in 25:0.
enum ExtKind : uint32_t {
  ExtIndex = 0,  // + or - extend(value) << shift; repeatable
  ExtLo12 = 1,   // + a symbol's low 12 bits, written by the linker
  ExtOffset = 2, // the offset; each further word shifts in 26 more bits
  ExtLength = 3, // the length, with size SizeLength
  ExtLane = 4,   // V byte starts and the source group
  ExtAlign = 5,  // the address with its low k bits cleared
};
constexpr int ExtPayloadBits = 26;
constexpr uint32_t ext(ExtKind K, uint32_t Payload) {
  return KindExt << 29 | uint32_t(K) << 26 | (Payload & 0x3ffffff);
}
constexpr unsigned extKind(uint32_t W) { return W >> 26 & 7; }
constexpr uint32_t extPayload(uint32_t W) { return W & 0x3ffffff; }

enum IndexExtend : uint32_t { ExtendNone = 0, ExtendUXTW = 1, ExtendSXTW = 2 };
constexpr uint32_t indexExt(unsigned Code, IndexExtend E, unsigned Shift,
                            bool Neg) {
  return ext(ExtIndex, Code << 20 | uint32_t(E) << 18 | Shift << 15 |
                           uint32_t(Neg) << 14);
}
// The low 12 bits in bits 21:10, as in an instruction's imm12, scaled down
// by 2^scale (3 for a GOT slot's offset).
constexpr unsigned Lo12Shift = 10;
constexpr unsigned Lo12ScaleShift = 22;
constexpr uint32_t lo12Ext(unsigned LogScale) {
  return ext(ExtLo12, LogScale << Lo12ScaleShift);
}
// The starts of d, a and b, and log2 of the source groups (LaneSameGroup:
// the destination's).
constexpr unsigned LaneSameGroup = 7;
constexpr uint32_t laneExt(unsigned DStart, unsigned AStart, unsigned BStart,
                           unsigned LogGIn) {
  return ext(ExtLane,
             DStart << 22 | AStart << 18 | BStart << 14 | LogGIn << 11);
}
constexpr uint32_t alignExt(unsigned K) { return ext(ExtAlign, K); }

} // namespace word

} // namespace hbng
} // namespace llvm

#endif // LLVM_SUPPORT_HBNGFORMAT_H
