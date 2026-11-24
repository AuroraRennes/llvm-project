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

struct Serialized {
  std::vector<uint32_t> Words;
  // What could not be encoded, one line each ("<kind> <statements>"); the
  // words are empty then.
  std::vector<std::string> Unencodable;
  bool ok() const { return Unencodable.empty(); }
};

// Orders and encodes a form's words: each location read before it is
// overwritten.
Serialized serialize(const TermPool &Pool, const Transfer &Form);

} // namespace hbng
} // namespace llvm

#endif
