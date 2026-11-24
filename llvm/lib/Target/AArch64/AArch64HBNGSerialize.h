//===-- AArch64HBNGSerialize.h - HBNG annotation words ----------*- C++ -*-===//
//
// A form's transfer as the coprocessor's 32-bit words.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_AARCH64_AARCH64HBNGSERIALIZE_H
#define LLVM_LIB_TARGET_AARCH64_AARCH64HBNGSERIALIZE_H

#include "AArch64HBNGAnnotation.h"
#include <string>
#include <vector>

namespace llvm {
namespace hbng {

// The words of one form, by kind, and what serializing it needed.
struct WordCounts {
  // Register, load, store, SP/FP value, control and V words.
  unsigned Reg = 0, Load = 0, Store = 0, Value = 0, Control = 0, V = 0;
  // Extension words, by what they carry.
  unsigned XIndex = 0, XLo12 = 0, XOffset = 0, XLength = 0, XLane = 0,
           XAlign = 0;
  // The most temporaries live at once, X and V, and the temporaries defined.
  unsigned Temps = 0, VTemps = 0, TempDefs = 0;
  // Uses of SP's tag as a register.
  unsigned SPTag = 0;
  // Stores ORing into the bytes' own tags (atomic ORs), among Store.
  unsigned StoreAcc = 0;
  // V words that are unions per group, among V.
  unsigned VGroup = 0;

  unsigned extensions() const {
    return XIndex + XLo12 + XOffset + XLength + XLane + XAlign;
  }
  unsigned words() const {
    return Reg + Load + Store + Value + Control + V + extensions();
  }
  void add(const WordCounts &O);
};

// One memory word's address and size, for the field widths.
struct MemWord {
  bool IsV = false;
  int64_t Offset = 0;
  unsigned Size = 0;
  // 'S' a send, 'P' SP, 'F' FP, 'A' none (an absolute address).
  char Base = 'S';
  unsigned SendIndex = 0;
};

// A LO12 extension word, whose offset the linker writes from the symbol of
// the instruction at Offset in the block.
struct Lo12Fixup {
  unsigned Word;
  unsigned Offset;
};

struct Serialized {
  WordCounts C;
  std::vector<uint32_t> Words;
  std::vector<Lo12Fixup> Fixups;
  std::vector<MemWord> Mems;
  // What could not be encoded, one line each ("<kind> <statements>"); the
  // words are empty then.
  std::vector<std::string> Unencodable;
  bool ok() const { return Unencodable.empty(); }
};

// Orders and encodes a form's words: each location read before it is
// overwritten, temporaries for cycles and for stored values no destination
// holds, each distinct load once, SP and FP updates last.
Serialized serialize(const TermPool &Pool, const Transfer &Form);

// Runs S's words over the form's entry state and compares the result with
// Form: empty when they agree, else the first difference.
std::string verify(TermPool &Pool, const Transfer &Form, const Serialized &S);

} // namespace hbng
} // namespace llvm

#endif
