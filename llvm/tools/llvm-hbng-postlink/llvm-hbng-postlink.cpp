//===- llvm-hbng-postlink.cpp - Sort, index and check the HBNG table ------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Runs on a linked AArch64 executable: sorts the block table (.hbngbbt) in
// place by block address and lays out the annotations (.hbngannot) in the
// same order, adds the table's index (.hbngidx) and the format version and
// annotation format (.hbnginfo, from the objects' .hbngfmt bytes, which it
// removes), and fails when the table does not describe the code:
//   - an entry outside an executable section, or above 32 bits;
//   - annotations outside .hbngannot, not in the order of the linked table
//     (each block's run to the next entry's), or not covering all of it;
//   - overlapping entries;
//   - a waypoint bit that does not match the block's last instruction;
//   - a block that can continue (no waypoint, or ending in a conditional
//     branch, a call or an isb) not followed by the next entry, directly or
//     after nops (alignment padding, executed with no effect), or by a udf
//     (a call or system call that does not return: reaching it would trap);
//   - executable code without an entry, other than padding (nop, udf) and the
//     ranges declared in .hbngskip;
//   - objects with different annotation formats;
//   - with text annotations, a word count, or a block's text not ending in
//     its only END (two blocks' texts under one entry); with binary ones,
//     words not 4-aligned, a word count other than the block's words, or forms
//     (.hbngforms) that don't start at the block's first instruction and word
//     or don't go forward through them.
// The layout is in llvm/Support/HBNGFormat.h.
//
//===----------------------------------------------------------------------===//

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ObjCopy/CommonConfig.h"
#include "llvm/ObjCopy/ELF/ELFConfig.h"
#include "llvm/ObjCopy/ELF/ELFObjcopy.h"
#include "llvm/Object/ELFObjectFile.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/Endian.h"
#include "llvm/Support/FileOutputBuffer.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/HBNGFormat.h"
#include "llvm/Support/InitLLVM.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/SmallVectorMemoryBuffer.h"
#include "llvm/Support/WithColor.h"
#include "llvm/Support/raw_ostream.h"
#include <map>

using namespace llvm;
using namespace llvm::object;
namespace endian = llvm::support::endian;

static cl::OptionCategory Cat("llvm-hbng-postlink options");
static cl::opt<std::string> InputFile(cl::Positional, cl::Required,
                                      cl::desc("<executable>"), cl::cat(Cat));
static cl::opt<std::string>
    OutputFile("o", cl::desc("Output file (default: replace the input)"),
               cl::value_desc("file"), cl::cat(Cat));
static cl::opt<unsigned>
    MaxErrors("max-errors", cl::init(20),
              cl::desc("Errors printed before the count (0: all)"),
              cl::cat(Cat));

namespace {

struct Entry {
  uint64_t Addr;
  uint64_t Annot;    // as linked
  uint64_t AnnotEnd; // the next entry's annotations in the linked table
  uint16_t Count;    // without the waypoint bit
  bool Waypoint;
  uint16_t NumWords;
  uint16_t NumSends;
  ArrayRef<uint8_t> Bytes;
  uint64_t end() const { return Addr + 4 * uint64_t(Count); }
  uint64_t numWords() const { return (AnnotEnd - Annot) / 4; }
};

struct Range {
  uint64_t Start, End;
};

struct CodeSection {
  StringRef Name;
  uint64_t Addr;
  ArrayRef<uint8_t> Data;
  uint64_t end() const { return Addr + Data.size(); }
};

// What a block's last instruction does to the trace and to the control flow.
enum class Ending { None, Continues, Stops };

// Word masks: a waypoint is a branch, call, return or isb. Conditional
// branches, calls and isb can continue to the next instruction.
Ending classify(uint32_t W) {
  if ((W & 0x7c000000) == 0x14000000) // b, bl
    return (W >> 31) ? Ending::Continues : Ending::Stops;
  if ((W & 0xff000000) == 0x54000000) // b.cond, bc.cond
    return Ending::Continues;
  if ((W & 0x7e000000) == 0x34000000) // cbz, cbnz
    return Ending::Continues;
  if ((W & 0x7e000000) == 0x36000000) // tbz, tbnz
    return Ending::Continues;
  if ((W & 0xfe000000) == 0xd6000000) // br, blr, ret and their pauth forms
    return ((W >> 21) & 7) == 1 ? Ending::Continues : Ending::Stops;
  if ((W & 0xfffff0ff) == 0xd50330df) // isb
    return Ending::Continues;
  return Ending::None;
}

std::string hex(uint64_t V) { return "0x" + utohexstr(V, /*LowerCase=*/true); }

constexpr uint32_t Nop = 0xd503201f;

bool isUdf(uint32_t W) { return (W >> 16) == 0; }

bool isPadding(uint32_t W) { return W == Nop || isUdf(W); }

class PostLink {
public:
  PostLink(const ELF64LEObjectFile &Obj) : Obj(Obj), ELF(Obj.getELFFile()) {}
  Error run(SmallVectorImpl<char> &Table, SmallVectorImpl<char> &Index,
            SmallVectorImpl<char> &Annots);
  unsigned numErrors() const { return NumErrors; }
  hbng::AnnotFormat format() const { return Format; }

private:
  const ELF64LEObjectFile &Obj;
  const ELFFile<ELF64LE> &ELF;
  std::vector<CodeSection> Code;
  std::vector<Entry> Entries;
  std::vector<Range> Skips;
  std::map<uint64_t, StringRef> Symbols;
  hbng::AnnotFormat Format = hbng::AnnotFormat::Text;
  unsigned NumErrors = 0;

  void error(const Twine &Msg) {
    ++NumErrors;
    if (MaxErrors == 0 || NumErrors <= MaxErrors)
      WithColor::error(errs(), "llvm-hbng-postlink")
          << InputFile << ": " << Msg << "\n";
  }
  std::string where(uint64_t Addr) const;
  const CodeSection *codeAt(uint64_t Addr) const;
  uint32_t wordAt(uint64_t Addr) const;
  Error readTable(ArrayRef<uint8_t> Data);
  Error readSkips(ArrayRef<uint8_t> Data);
  void checkAnnots(const Range &Annot, ArrayRef<uint8_t> AnnotData);
  void checkForms(const Range &Annot, ArrayRef<uint8_t> AnnotData,
                  ArrayRef<uint8_t> Forms);
};

std::string PostLink::where(uint64_t Addr) const {
  std::string S;
  raw_string_ostream OS(S);
  OS << format_hex(Addr, 10);
  auto It = Symbols.upper_bound(Addr);
  const CodeSection *C = codeAt(Addr);
  if (C && It != Symbols.begin() && codeAt((--It)->first) == C) {
    OS << " (" << It->second;
    if (Addr != It->first)
      OS << "+" << format_hex(Addr - It->first, 1);
    OS << ")";
  }
  return S;
}

const CodeSection *PostLink::codeAt(uint64_t Addr) const {
  for (const CodeSection &C : Code)
    if (Addr >= C.Addr && Addr < C.end())
      return &C;
  return nullptr;
}

uint32_t PostLink::wordAt(uint64_t Addr) const {
  const CodeSection *C = codeAt(Addr);
  assert(C && Addr + 4 <= C->end());
  return endian::read32le(C->Data.data() + (Addr - C->Addr));
}

Error PostLink::readTable(ArrayRef<uint8_t> Data) {
  size_t Off = 0;
  while (Off < Data.size()) {
    if (Data.size() - Off < hbng::EntryHeaderSize)
      return createStringError("truncated entry at offset " + Twine(Off) +
                               " of " + hbng::TableSection);
    const uint8_t *P = Data.data() + Off;
    uint16_t Count = endian::read16le(P + hbng::EntryCountOffset);
    uint16_t NumSends = endian::read16le(P + hbng::EntryNumSendsOffset);
    uint16_t NumWords = endian::read16le(P + hbng::EntryNumWordsOffset);
    size_t Size = hbng::entrySize(NumSends);
    if (Data.size() - Off < Size)
      return createStringError("truncated entry at offset " + Twine(Off) +
                               " of " + hbng::TableSection);
    uint64_t Annot = endian::read32le(P + hbng::EntryAnnotOffset);
    Entries.push_back({endian::read32le(P), Annot, Annot,
                       uint16_t(Count & ~hbng::WaypointBit),
                       (Count & hbng::WaypointBit) != 0, NumWords, NumSends,
                       Data.slice(Off, Size)});
    Off += Size;
  }
  return Error::success();
}

Error PostLink::readSkips(ArrayRef<uint8_t> Data) {
  if (Data.size() % hbng::SkipRecordSize)
    return createStringError(Twine(hbng::SkipSection) +
                             " is not a whole number of ranges");
  for (size_t Off = 0; Off < Data.size(); Off += hbng::SkipRecordSize)
    Skips.push_back({endian::read32le(Data.data() + Off),
                     endian::read32le(Data.data() + Off + 4)});
  return Error::success();
}

// The annotations, in the linked table's order (before the sort): each object
// writes its blocks' annotations in the order of its entries, and the linker
// concatenates both sections object by object, so each block's run from its
// address to the next entry's, the last one's to the end of .hbngannot. A
// block with no binary words has the next one's address. Sets each entry's
// AnnotEnd.
void PostLink::checkAnnots(const Range &Annot, ArrayRef<uint8_t> AnnotData) {
  bool Binary = Format == hbng::AnnotFormat::Binary;
  for (const Entry &E : Entries)
    if (E.Annot < Annot.Start || E.Annot > Annot.End ||
        (!Binary && E.Annot == Annot.End))
      error("block at " + where(E.Addr) + ": annotations at " + hex(E.Annot) +
            " outside " + hbng::AnnotSection);
  if (NumErrors)
    return;
  if (!Entries.empty() && Entries.front().Annot != Annot.Start)
    error("annotations with no entry from " + hex(Annot.Start) + " to " +
          hex(Entries.front().Annot));
  for (size_t I = 0; I < Entries.size(); ++I) {
    Entry &E = Entries[I];
    E.AnnotEnd = I + 1 < Entries.size() ? Entries[I + 1].Annot : Annot.End;
    if (E.AnnotEnd < E.Annot) {
      error("block at " + where(E.Addr) + ": annotations at " + hex(E.Annot) +
            " after the next entry's, at " + hex(E.AnnotEnd) +
            ": not in the table's order");
      E.AnnotEnd = E.Annot;
      continue;
    }
    StringRef Text = toStringRef(
        AnnotData.slice(E.Annot - Annot.Start, E.AnnotEnd - E.Annot));
    if (Binary && (E.Annot % 4 || Text.size() % 4))
      error("block at " + where(E.Addr) + ": " + Twine(Text.size()) +
            " bytes of words at " + hex(E.Annot) + ", not aligned words");
    else if (Binary && E.NumWords != E.numWords())
      error("block at " + where(E.Addr) + ": a word count of " +
            Twine(E.NumWords) + ", " + Twine(E.numWords()) +
            " words before the next entry's");
    if (!Binary && E.NumWords)
      error("block at " + where(E.Addr) +
            " has a word count with text annotations");
    size_t End = Text.find("\nEND\n");
    if (!Binary && (End == StringRef::npos || End + 5 != Text.size()))
      error("block at " + where(E.Addr) + ": its text at " + hex(E.Annot) +
            " does not end in its only END before the next block's");
  }
}

// With binary annotations, each block's forms: one record per block, the
// first form at the block's first instruction and word, the next ones further
// in the block (a form with no words starts where the next one does).
void PostLink::checkForms(const Range &Annot, ArrayRef<uint8_t> AnnotData,
                          ArrayRef<uint8_t> Forms) {
  std::map<uint64_t, const Entry *> ByAddr;
  for (const Entry &E : Entries)
    ByAddr[E.Addr] = &E;
  std::map<uint64_t, bool> Seen;
  size_t Off = 0;
  while (Off < Forms.size()) {
    if (Forms.size() - Off < 6) {
      error(Twine("truncated ") + hbng::FormsSection);
      return;
    }
    const uint8_t *P = Forms.data() + Off;
    uint64_t Addr = endian::read32le(P);
    unsigned N = endian::read16le(P + 4);
    size_t Size = alignTo(6 + 4 * N, 4);
    if (Forms.size() - Off < Size) {
      error(Twine("truncated ") + hbng::FormsSection);
      return;
    }
    Off += Size;
    auto It = ByAddr.find(Addr);
    if (It == ByAddr.end()) {
      error(Twine(hbng::FormsSection) + " names no block at " + where(Addr));
      continue;
    }
    if (!Seen.try_emplace(Addr, true).second) {
      error("block at " + where(Addr) + " has two records in " +
            hbng::FormsSection);
      continue;
    }
    const Entry &E = *It->second;
    bool Ok = N > 0;
    unsigned PrevI = 0, PrevW = 0;
    for (unsigned F = 0; F < N && Ok; ++F) {
      unsigned I = endian::read16le(P + 6 + 4 * F);
      unsigned W = endian::read16le(P + 8 + 4 * F);
      Ok = F == 0 ? I == 0 && W == 0
                  : I > PrevI && I < E.Count && W >= PrevW && W <= E.numWords();
      // A form's first word is not an extension word: those belong to the
      // word before them.
      uint64_t At = E.Annot - Annot.Start + 4 * uint64_t(W);
      if (Ok && W < E.numWords() && At + 4 <= AnnotData.size() &&
          hbng::word::kindOf(endian::read32le(AnnotData.data() + At)) ==
              hbng::word::KindExt) {
        error("block at " + where(Addr) + ": form " + Twine(F) +
              " starts with an extension word");
        break;
      }
      PrevI = I;
      PrevW = W;
    }
    if (!Ok)
      error("block at " + where(Addr) + ": its forms in " +
            hbng::FormsSection + " don't cover its instructions and words");
  }
  for (const Entry &E : Entries)
    if (!Seen.count(E.Addr))
      error("block at " + where(E.Addr) + " has no record in " +
            hbng::FormsSection);
}

Error PostLink::run(SmallVectorImpl<char> &Table, SmallVectorImpl<char> &Index,
                    SmallVectorImpl<char> &Annots) {
  if (ELF.getHeader().e_machine != ELF::EM_AARCH64)
    return createStringError("not an AArch64 file");
  if (ELF.getHeader().e_type != ELF::ET_EXEC)
    return createStringError("not a linked executable");

  auto Sections = ELF.sections();
  if (!Sections)
    return Sections.takeError();
  std::optional<ArrayRef<uint8_t>> TableData, SkipData, FormatData, FormsData;
  std::optional<Range> Annot;
  ArrayRef<uint8_t> AnnotData;
  for (const auto &Sec : *Sections) {
    Expected<StringRef> Name = ELF.getSectionName(Sec);
    if (!Name)
      return Name.takeError();
    if (*Name == hbng::IndexSection || *Name == hbng::InfoSection)
      return createStringError("already has " + *Name);
    bool Alloc = Sec.sh_flags & ELF::SHF_ALLOC;
    if (Alloc && (Sec.sh_flags & ELF::SHF_EXECINSTR) &&
        Sec.sh_type == ELF::SHT_PROGBITS && Sec.sh_size) {
      auto Data = ELF.getSectionContents(Sec);
      if (!Data)
        return Data.takeError();
      Code.push_back({*Name, Sec.sh_addr, *Data});
      if (Sec.sh_addr + Sec.sh_size > (1ull << 32))
        error("section " + *Name + " ends above 32 bits");
    }
    if (*Name == hbng::TableSection || *Name == hbng::SkipSection) {
      auto Data = ELF.getSectionContents(Sec);
      if (!Data)
        return Data.takeError();
      (*Name == hbng::TableSection ? TableData : SkipData) = *Data;
    }
    if (*Name == hbng::FormatSection || *Name == hbng::FormsSection) {
      auto Data = ELF.getSectionContents(Sec);
      if (!Data)
        return Data.takeError();
      (*Name == hbng::FormatSection ? FormatData : FormsData) = *Data;
    }
    if (*Name == hbng::AnnotSection) {
      Annot = Range{Sec.sh_addr, Sec.sh_addr + Sec.sh_size};
      auto Data = ELF.getSectionContents(Sec);
      if (!Data)
        return Data.takeError();
      AnnotData = *Data;
    }
  }
  if (!TableData)
    return createStringError(Twine("no ") + hbng::TableSection);
  if (!Annot)
    return createStringError(Twine("no ") + hbng::AnnotSection);
  if (Error E = readTable(*TableData))
    return E;
  if (SkipData)
    if (Error E = readSkips(*SkipData))
      return E;
  // One byte per object that has annotations: all the same.
  if (FormatData && !FormatData->empty()) {
    uint8_t F = FormatData->front();
    if (F > uint8_t(hbng::AnnotFormat::Binary))
      return createStringError("unknown annotation format " + Twine(F));
    if (any_of(*FormatData, [&](uint8_t B) { return B != F; }))
      return createStringError("objects with text and binary annotations");
    Format = hbng::AnnotFormat(F);
  }

  for (const ELFSymbolRef &Sym : Obj.symbols()) {
    Expected<StringRef> Name = Sym.getName();
    Expected<uint64_t> Addr = Sym.getAddress();
    Expected<SymbolRef::Type> Type = Sym.getType();
    if (!Name || !Addr || !Type) {
      consumeError(Name.takeError());
      consumeError(Addr.takeError());
      consumeError(Type.takeError());
      continue;
    }
    if (*Type == SymbolRef::ST_Function && !Name->empty())
      Symbols.try_emplace(*Addr, *Name);
  }

  checkAnnots(*Annot, AnnotData);
  if (NumErrors)
    return Error::success();

  // The entries, sorted by address, each inside one executable section.
  llvm::stable_sort(
      Entries, [](const Entry &A, const Entry &B) { return A.Addr < B.Addr; });
  for (const Entry &E : Entries) {
    const CodeSection *C = codeAt(E.Addr);
    if (E.Count == 0)
      error("empty block at " + where(E.Addr));
    else if (E.Addr % 4)
      error("misaligned block at " + where(E.Addr));
    else if (!C || E.end() > C->end())
      error("block at " + where(E.Addr) +
            " is not inside an executable section");
    if (E.NumSends > hbng::MaxBlockSends)
      error("block at " + where(E.Addr) + " has " + Twine(E.NumSends) +
            " sends, more than " + Twine(hbng::MaxBlockSends));
  }
  if (NumErrors)
    return Error::success();
  if (Format == hbng::AnnotFormat::Binary)
    checkForms(*Annot, AnnotData, FormsData ? *FormsData : ArrayRef<uint8_t>());

  for (size_t I = 0; I < Entries.size(); ++I) {
    const Entry &E = Entries[I];
    const Entry *Next = I + 1 < Entries.size() ? &Entries[I + 1] : nullptr;
    if (Next && Next->Addr < E.end()) {
      error("blocks at " + where(E.Addr) + " and " + where(Next->Addr) +
            " overlap");
      continue;
    }
    uint64_t Last = E.end() - 4;
    Ending End = classify(wordAt(Last));
    if (E.Waypoint != (End != Ending::None)) {
      error("block at " + where(E.Addr) +
            (E.Waypoint ? " has the waypoint bit but ends in "
                        : " has no waypoint bit but ends in ") +
            hex(wordAt(Last)) + " at " + where(Last));
      continue;
    }
    if (End == Ending::Stops)
      continue;
    const CodeSection *C = codeAt(Last);
    bool Trap = E.end() < C->end() && isUdf(wordAt(E.end()));
    bool Nops = Next && Next->Addr <= C->end();
    for (uint64_t A = E.end(); Nops && A < Next->Addr; A += 4)
      Nops = wordAt(A) == Nop;
    if (!Nops && !Trap)
      error("block at " + where(E.Addr) +
            " can continue but is not followed by an entry at " +
            where(E.end()));
  }

  // Coverage: every word of code is in an entry, in a skipped range, or
  // padding.
  llvm::sort(Skips,
             [](const Range &A, const Range &B) { return A.Start < B.Start; });
  for (const Range &S : Skips)
    if (S.End < S.Start || S.Start % 4 || S.End % 4 || !codeAt(S.Start) ||
        codeAt(S.Start) != codeAt(S.End - 4))
      error("bad skipped range " + where(S.Start) + " to " + hex(S.End));
  for (const Entry &E : Entries)
    for (const Range &S : Skips)
      if (S.Start < E.end() && E.Addr < S.End)
        error("skipped range at " + where(S.Start) + " overlaps block at " +
              where(E.Addr));
  for (const CodeSection &C : Code) {
    auto EIt =
        llvm::lower_bound(Entries, C.Addr, [](const Entry &E, uint64_t A) {
          return E.end() <= A;
        });
    auto SIt = llvm::lower_bound(
        Skips, C.Addr, [](const Range &S, uint64_t A) { return S.End <= A; });
    std::optional<uint64_t> Gap;
    auto Report = [&](uint64_t To) {
      if (Gap)
        error("code without an entry from " + where(*Gap) + " to " + hex(To));
      Gap.reset();
    };
    for (uint64_t A = C.Addr & ~3ull; A + 4 <= C.end(); A += 4) {
      while (EIt != Entries.end() && EIt->end() <= A)
        ++EIt;
      while (SIt != Skips.end() && SIt->End <= A)
        ++SIt;
      bool Covered = (EIt != Entries.end() && EIt->Addr <= A) ||
                     (SIt != Skips.end() && SIt->Start <= A) ||
                     isPadding(wordAt(A));
      if (Covered)
        Report(A);
      else if (!Gap)
        Gap = A;
    }
    Report(C.end());
  }

  // The sorted table, its index, and the annotations in its order. The words
  // hold no address of their own (the linker has resolved LO12), so they can
  // move.
  for (const Entry &E : Entries) {
    char Rec[hbng::IndexRecordSize];
    endian::write32le(Rec, E.Addr);
    endian::write32le(Rec + 4, Table.size());
    Index.append(Rec, Rec + sizeof(Rec));
    size_t At = Table.size();
    Table.append(E.Bytes.begin(), E.Bytes.end());
    endian::write32le(Table.data() + At + hbng::EntryAnnotOffset,
                      Annot->Start + Annots.size());
    ArrayRef<uint8_t> Text =
        AnnotData.slice(E.Annot - Annot->Start, E.AnnotEnd - E.Annot);
    Annots.append(Text.begin(), Text.end());
  }
  assert(Table.size() == TableData->size());
  assert(Annots.size() == AnnotData.size());
  return Error::success();
}

[[noreturn]] void fail(Error E) {
  WithColor::error(errs(), "llvm-hbng-postlink")
      << InputFile << ": " << toString(std::move(E)) << "\n";
  exit(1);
}

} // namespace

int main(int argc, char **argv) {
  InitLLVM X(argc, argv);
  cl::HideUnrelatedOptions(Cat);
  cl::ParseCommandLineOptions(argc, argv,
                              "Sort, index and check the HBNG block table\n");

  auto Buf = MemoryBuffer::getFile(InputFile, /*IsText=*/false,
                                   /*RequiresNullTerminator=*/false);
  if (!Buf)
    fail(errorCodeToError(Buf.getError()));
  auto Bin = createBinary((*Buf)->getMemBufferRef());
  if (!Bin)
    fail(Bin.takeError());
  auto *Obj = dyn_cast<ELF64LEObjectFile>(Bin->get());
  if (!Obj)
    fail(createStringError("not a 64-bit little-endian ELF file"));

  SmallVector<char, 0> Table, Index, Annots;
  PostLink P(*Obj);
  if (Error E = P.run(Table, Index, Annots))
    fail(std::move(E));
  if (P.numErrors()) {
    WithColor::error(errs(), "llvm-hbng-postlink")
        << InputFile << ": " << P.numErrors() << " error(s)\n";
    return 1;
  }

  SmallVector<char, 0> Info(hbng::InfoSize);
  endian::write16le(Info.data(), hbng::FormatVersion);
  endian::write16le(Info.data() + 2, uint16_t(P.format()));

  objcopy::CommonConfig Config;
  Config.InputFilename = InputFile;
  Config.OutputFilename = OutputFile.empty() ? InputFile : OutputFile;
  auto Buffer = [](SmallVectorImpl<char> &V, StringRef Name) {
    return std::make_unique<SmallVectorMemoryBuffer>(std::move(V), Name, false);
  };
  Config.UpdateSection.emplace_back(hbng::TableSection,
                                    Buffer(Table, hbng::TableSection));
  Config.UpdateSection.emplace_back(hbng::AnnotSection,
                                    Buffer(Annots, hbng::AnnotSection));
  Config.AddSection.emplace_back(hbng::IndexSection,
                                 Buffer(Index, hbng::IndexSection));
  Config.AddSection.emplace_back(hbng::InfoSection,
                                 Buffer(Info, hbng::InfoSection));
  if (Error E = Config.ToRemove.addMatcher(objcopy::NameOrPattern::create(
          hbng::FormatSection, objcopy::MatchStyle::Literal,
          [](Error E) { return E; })))
    fail(std::move(E));
  objcopy::ELFConfig ELFConfig;

  SmallVector<char, 0> Out;
  raw_svector_ostream OS(Out);
  if (Error E =
          objcopy::elf::executeObjcopyOnBinary(Config, ELFConfig, *Obj, OS))
    fail(std::move(E));

  auto File = FileOutputBuffer::create(Config.OutputFilename, Out.size(),
                                       FileOutputBuffer::F_executable);
  if (!File)
    fail(File.takeError());
  llvm::copy(Out, (*File)->getBufferStart());
  if (Error E = (*File)->commit())
    fail(std::move(E));
  return 0;
}
