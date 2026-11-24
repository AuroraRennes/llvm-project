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

// A LO12 extension word, whose offset the linker writes from the symbol of
// the instruction at Offset in the block.
struct Lo12Fixup {
  unsigned Word;
  unsigned Offset;
};

struct Serialized {
  std::vector<uint32_t> Words;
  std::vector<Lo12Fixup> Fixups;
  // What could not be encoded, one line each ("<kind> <statements>"); the
  // words are empty then.
  std::vector<std::string> Unencodable;
  bool ok() const { return Unencodable.empty(); }
};

// Orders and encodes a form's words: each location read before it is
// overwritten.
Serialized serialize(const TermPool &Pool, const Transfer &Form);

// Runs S's words over the form's entry state and compares the result with
// Form: empty when they agree, else the first difference.
std::string verify(TermPool &Pool, const Transfer &Form, const Serialized &S);

} // namespace hbng
} // namespace llvm

#endif
