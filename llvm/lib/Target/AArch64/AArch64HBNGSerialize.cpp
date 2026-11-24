//===-- AArch64HBNGSerialize.cpp - HBNG annotation words ------------------===//
//
// A form's transfer as the coprocessor's 32-bit words.
//
// A form reads every location at its entry; the words run in order. Each
// written location becomes a task (an OR into an X register, a store, a V
// operation), ordered so that a location is read before a task overwrites it.
// A cycle is broken by copying the location into a temporary first. A stored
// value that no single register holds is computed into a temporary, or taken
// from a destination that computes the same value. SP and FP updates come
// last, since every address reads them at the form's entry.
//
//===----------------------------------------------------------------------===//

#include "AArch64HBNGSerialize.h"
#include "llvm/ADT/Twine.h"
#include "llvm/ADT/bit.h"
#include "llvm/Support/Debug.h"
#include "llvm/Support/HBNGFormat.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Support/raw_ostream.h"
#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <tuple>

using namespace llvm;
using namespace llvm::hbng;

#define DEBUG_TYPE "hbng-serialize"

void WordCounts::add(const WordCounts &O) {
  Reg += O.Reg;
  Load += O.Load;
  Store += O.Store;
  Value += O.Value;
  Control += O.Control;
  V += O.V;
  XIndex += O.XIndex;
  XLo12 += O.XLo12;
  XOffset += O.XOffset;
  XLength += O.XLength;
  XLane += O.XLane;
  XAlign += O.XAlign;
  Temps = std::max(Temps, O.Temps);
  VTemps = std::max(VTemps, O.VTemps);
  TempDefs += O.TempDefs;
  SPTag += O.SPTag;
  StoreAcc += O.StoreAcc;
  VGroup += O.VGroup;
}

namespace {

// Locations: an X register (31: SP's tag), bytes [Lo, Hi) of a V register,
// or bytes [Lo, Hi) of memory at one sum (Id), Lo the constant.
struct Span {
  enum Space : uint8_t { X, V, M } S = X;
  unsigned Id = 0;
  int64_t Lo = 0, Hi = 1;

  static Span x(unsigned N) { return {X, N, 0, 1}; }
  unsigned size() const { return unsigned(Hi - Lo); }
  auto key() const { return std::make_tuple(S, Id, Lo, Hi); }
  bool operator<(const Span &O) const { return key() < O.key(); }
  bool operator==(const Span &O) const { return key() == O.key(); }
};

// Whether a write of W may change what a read of R saw. Memory at two sums
// is not told apart.
bool mayOverlap(const Span &R, const Span &W) {
  if (R.S != W.S)
    return false;
  if (R.S == Span::M && R.Id != W.Id)
    return true;
  return R.Id == W.Id && R.Lo < W.Hi && W.Lo < R.Hi;
}

// What an OR into a register reads at the form's entry: X registers, memory
// ranges (each ORed into one tag) and V bytes.
struct Value {
  std::vector<unsigned> Regs;
  std::vector<Span> Mems, Vs;
  bool empty() const { return Regs.empty() && Mems.empty() && Vs.empty(); }
  bool operator==(const Value &O) const {
    return Regs == O.Regs && Mems == O.Mems && Vs == O.Vs;
  }
  bool operator<(const Value &O) const {
    return std::tie(Regs, Mems, Vs) < std::tie(O.Regs, O.Mems, O.Vs);
  }
};

struct Task {
  enum Kind : uint8_t {
    XDst,   // Xd <- Val
    Temp,   // T <- Val, for a store or a V fill
    Save,   // T <- a location read before it is overwritten (Val)
    VSave,  // VT <- bytes read exactly (In): V bytes in place, memory at 0
    Store,  // M[Out] <- SrcReg, Z or a provider
    VLoad,  // V[Out] <- M[In] byte for byte
    VStore, // M[Out] <- V[In] byte for byte
    VMove,  // V[Out] <- V[In]
    VClear, // V[Out] <- 0
    VFill,  // every byte of V[Out] <- Val, at most two X registers
    VCopy,  // M[Out] <- M[In] byte for byte, through a VT
    VGroup, // V[Out] <- unions per group of GIns
  } K;
  Span Out;
  bool HasOut = false;
  Value Val;
  Span In;
  bool HasIn = false;
  // The VSave whose temporary holds In, read instead of In.
  int InProv = -1;
  int SrcReg = -1;  // a Store's register; -1: Z, or Provs[0]
  bool Acc = false; // a Store ORing into the bytes' own tags
  // A V write: the bytes written, and whether the register's bytes above
  // them are cleared too (Out then reaches 16).
  unsigned Len = 0;
  bool Z = false;
  // A VGroup's groups of G bytes, each from groups of GIn bytes of the
  // sources; the VSave read instead of a source, or -1.
  unsigned G = 1, GIn = 1;
  std::vector<Span> GIns;
  std::vector<int> GProvs;
  // The tasks whose result this one reads.
  std::vector<int> Provs;
};

// The bytes of memory sum Id at [Lo, Hi) as a term.
Term base(const Span &S) { return {S.Id, uint64_t(S.Lo)}; }

// The extension words after a word.
struct Exts {
  SmallVector<uint32_t, 4> W;
  int Lo12 = -1; // which of W is the LO12 word
  unsigned Lo12Offset = 0;
};

// The OFFSET words of C: the fewest whose bits hold it, the first signed.
void offsetWords(int64_t C, SmallVectorImpl<uint32_t> &W) {
  unsigned N = 1;
  while (N < 3 && !isIntN(word::ExtPayloadBits * N, C))
    ++N;
  for (unsigned I = N; I-- > 0;)
    W.push_back(word::ext(word::ExtOffset,
                          uint32_t(uint64_t(C) >> (word::ExtPayloadBits * I))));
}

const uint32_t ZeroField = word::field(word::ZeroReg, false);
const uint32_t VZeroField = word::field(word::VZero, true);

class FormSerializer {
  const TermPool &Pool;
  Serialized R;
  std::vector<Task> Tasks;
  // Each temporary-defining task's number.
  std::vector<int> TempNo;

public:
  explicit FormSerializer(const TermPool &Pool) : Pool(Pool) {}
  Serialized run(const Transfer &T);

private:
  void unencodable(StringRef Kind, const Transfer &Part) {
    std::string Text = printTransfer(Pool, Part);
    for (char &C : Text)
      if (C == '\n')
        C = ';';
    R.Unencodable.push_back(Kind.str() + " " + Text);
  }

  using ByteList = std::vector<std::pair<Loc, const Dep *>>;
  Value valueOf(const LocSet &Srcs);
  void memoryWrites(const std::map<Loc, Dep> &Deps);
  void vectorWrites(const std::map<Loc, Dep> &Deps);
  size_t group(const ByteList &Bytes, size_t I, Task &T);
  void mergeClears();
  void reuse();
  int provider(const Value &V);
  bool order(std::vector<int> &Order);
  bool allocate(const std::vector<int> &Order);
  std::vector<std::pair<Span, bool>> reads(const Task &T) const;
  int save(const Span &S, bool Exact,
           std::map<std::pair<Span, bool>, int> &Saved,
           const std::vector<bool> &Done);
  void replace(Task &T, const Span &S, int By);

  // Encoding.
  void put(uint32_t W, const Exts &E = {});
  bool address(Term A, unsigned &Base, int32_t &Off, Exts &E,
               MemWord *MW = nullptr);
  void emitMem(word::Kind K, uint32_t R, bool Acc, const Span &M,
               unsigned VStart = 0);
  uint32_t xreg(unsigned N);
  uint32_t provReg(int P);
  uint32_t vtemp(int P) { return word::field(unsigned(TempNo[P]), true); }
  void emitOr(uint32_t D, const Task &T);
  void emitStore(const Task &T);
  void emitGroup(const Task &T);
  void emit(int I);
  void values(const Transfer &T);
};

// Memory bytes grouped into ranges of consecutive constants at one sum, V
// bytes into ranges of one register.
Value FormSerializer::valueOf(const LocSet &Srcs) {
  Value V;
  for (const Loc &L : Srcs) {
    switch (L.K) {
    case Loc::Reg:
      V.Regs.push_back(L.N);
      break;
    case Loc::Mem: {
      int64_t C = int64_t(L.Addr.Const);
      if (!V.Mems.empty() && V.Mems.back().Id == L.Addr.Sum &&
          V.Mems.back().Hi == C)
        ++V.Mems.back().Hi;
      else
        V.Mems.push_back({Span::M, L.Addr.Sum, C, C + 1});
      break;
    }
    case Loc::VByte:
      if (!V.Vs.empty() && V.Vs.back().Id == L.N && V.Vs.back().Hi == L.B)
        ++V.Vs.back().Hi;
      else
        V.Vs.push_back({Span::V, L.N, L.B, L.B + 1});
      break;
    }
  }
  std::sort(V.Regs.begin(), V.Regs.end());
  return V;
}

// The memory bytes written, as runs: byte for byte from V bytes (VStore) or
// from memory (VCopy), else the same tag to every byte (Store).
void FormSerializer::memoryWrites(const std::map<Loc, Dep> &Deps) {
  ByteList Bytes;
  for (const auto &[L, D] : Deps)
    if (L.K == Loc::Mem)
      Bytes.push_back({L, &D});
  // Sorted by sum, then constant (Loc's order compares the constant signed).
  auto Single = [](const Dep &D) -> const Loc * {
    return D.Srcs.size() == 1 ? &*D.Srcs.begin() : nullptr;
  };
  size_t I = 0;
  while (I < Bytes.size()) {
    const Loc &L = Bytes[I].first;
    auto Next = [&](size_t J) {
      return J < Bytes.size() && Bytes[J].first.Addr.Sum == L.Addr.Sum &&
             int64_t(Bytes[J].first.Addr.Const) ==
                 int64_t(L.Addr.Const) + int64_t(J - I);
    };
    // Byte for byte: source byte k + i for destination byte i.
    auto Exact = [&](Loc::Kind K) {
      const Loc *S0 = Single(*Bytes[I].second);
      size_t J = I;
      if (!S0 || S0->K != K)
        return J;
      for (J = I + 1; Next(J) && J - I < 16; ++J) {
        const Loc *S = Single(*Bytes[J].second);
        int64_t D = int64_t(J - I);
        if (!S || S->K != K)
          break;
        if (K == Loc::VByte &&
            (S->N != S0->N || int64_t(S->B) != int64_t(S0->B) + D))
          break;
        if (K == Loc::Mem &&
            (S->Addr.Sum != S0->Addr.Sum ||
             int64_t(S->Addr.Const) != int64_t(S0->Addr.Const) + D))
          break;
      }
      return J;
    };
    int64_t C = int64_t(L.Addr.Const);
    Task T;
    T.HasOut = true;
    size_t End = Exact(Loc::VByte);
    if (End > I) {
      const Loc *S0 = Single(*Bytes[I].second);
      T.K = Task::VStore;
      T.HasIn = true;
      T.In = {Span::V, S0->N, S0->B, int64_t(S0->B + (End - I))};
    } else if ((End = Exact(Loc::Mem)) > I + 1) {
      const Loc *S0 = Single(*Bytes[I].second);
      T.K = Task::VCopy;
      T.HasIn = true;
      int64_t SC = int64_t(S0->Addr.Const);
      T.In = {Span::M, S0->Addr.Sum, SC, SC + int64_t(End - I)};
    } else {
      // The same sources for every byte of the run, or each byte its own tag
      // ORed with the same sources (an atomic OR: a store with accumulate).
      const Dep &D = *Bytes[I].second;
      auto Others = [&](size_t J) {
        LocSet S = Bytes[J].second->Srcs;
        S.erase(Bytes[J].first);
        return S;
      };
      LocSet Srcs = D.Srcs;
      T.K = Task::Store;
      // Only with register sources: a read-modify-write of a wider load
      // (M[a + i] <- M[a .. +8] | X9) reads the same bytes for every byte.
      T.Acc = D.Srcs.count(L) &&
              none_of(Others(I), [](const Loc &S) { return S.K == Loc::Mem; });
      if (T.Acc) {
        Srcs = Others(I);
        for (End = I + 1; Next(End) && Bytes[End].second->Srcs.count(
                                           Bytes[End].first) &&
                          Others(End) == Srcs;
             ++End)
          ;
      } else {
        for (End = I + 1; Next(End) && Bytes[End].second->Srcs == D.Srcs;
             ++End)
          ;
      }
      Value V = valueOf(Srcs);
      if (V.empty())
        T.SrcReg = -1;
      else if (V.Regs.size() == 1 && V.Mems.empty() && V.Vs.empty())
        T.SrcReg = int(V.Regs[0]);
      else
        T.Val = std::move(V); // computed into a register below
    }
    T.Out = {Span::M, L.Addr.Sum, C, C + int64_t(End - I)};
    Tasks.push_back(std::move(T));
    I = End;
  }
}

// Whether the V bytes from I are unions per group: groups of G bytes of one
// register, group j from group j (GIn bytes) of each source register, two
// sources or more chained through the destination. Fills T and returns the
// end, or I.
size_t FormSerializer::group(const ByteList &Bytes, size_t I, Task &T) {
  const Loc &L = Bytes[I].first;
  // Byte I's sources: one range per register, all of one length.
  std::map<unsigned, std::pair<unsigned, unsigned>> Ranges;
  for (const Loc &S : Bytes[I].second->Srcs) {
    if (S.K != Loc::VByte)
      return I;
    auto [It, New] = Ranges.try_emplace(S.N, S.B, S.B + 1);
    if (New)
      continue;
    if (It->second.second != S.B)
      return I;
    ++It->second.second;
  }
  if (Ranges.empty())
    return I;
  unsigned GIn = Ranges.begin()->second.second - Ranges.begin()->second.first;
  for (const auto &[N, Rg] : Ranges)
    if (Rg.second - Rg.first != GIn)
      return I;
  // Whether Bytes[J] is byte L.B + K of the register.
  auto At = [&](size_t J, unsigned K) {
    return J < Bytes.size() && Bytes[J].first.N == L.N &&
           Bytes[J].first.B == L.B + K;
  };
  unsigned G = 1;
  while (At(I + G, G) && Bytes[I + G].second->Srcs == Bytes[I].second->Srcs)
    ++G;
  // The following groups, from the following source groups.
  unsigned M = 1;
  for (;; ++M) {
    if (L.B + (M + 1) * G > 16)
      break;
    LocSet Want;
    bool Fits = true;
    for (const auto &[N, Rg] : Ranges) {
      if (Rg.first + (M + 1) * GIn > 16) {
        Fits = false;
        break;
      }
      for (unsigned B = Rg.first + M * GIn; B < Rg.first + (M + 1) * GIn; ++B)
        Want.insert(Loc::v(N, B));
    }
    if (!Fits)
      break;
    bool Same = true;
    for (unsigned K = 0; K < G && Same; ++K)
      Same = At(I + M * G + K, M * G + K) &&
             Bytes[I + M * G + K].second->Srcs == Want;
    if (!Same)
      break;
  }
  // Whole groups, a power of two of them, lengths powers of two.
  M = llvm::bit_floor(M);
  unsigned Len = M * G;
  if (!isPowerOf2_32(G) || !isPowerOf2_32(GIn) || !isPowerOf2_32(Len))
    return I;
  // More than two sources chain through the destination, which then reads
  // itself as groups of G and, at the entry, only in place.
  if (Ranges.size() > 2) {
    if (GIn != G)
      return I;
    auto Own = Ranges.find(L.N);
    if (Own != Ranges.end() && Own->second.first != L.B)
      return I;
  }
  T.K = Task::VGroup;
  T.G = G;
  T.GIn = GIn;
  for (const auto &[N, Rg] : Ranges) {
    T.GIns.push_back(
        {Span::V, N, int64_t(Rg.first), int64_t(Rg.first + M * GIn)});
    T.GProvs.push_back(-1);
  }
  return I + Len;
}

// The V bytes written, as runs per register: loads, moves, clears, unions
// per group, and runs of bytes that all get one value (VFill).
void FormSerializer::vectorWrites(const std::map<Loc, Dep> &Deps) {
  ByteList Bytes;
  for (const auto &[L, D] : Deps)
    if (L.K == Loc::VByte)
      Bytes.push_back({L, &D});
  auto One = [](const Dep &D) -> const Loc * {
    return D.Srcs.size() == 1 ? &*D.Srcs.begin() : nullptr;
  };
  size_t I = 0;
  while (I < Bytes.size()) {
    const Loc &L = Bytes[I].first;
    const Dep &D = *Bytes[I].second;
    const Loc *S0 = One(D);
    // How far the run from byte I goes, byte J's source matching Same(J).
    auto Run = [&](function_ref<bool(const Dep &, int64_t)> Same) {
      size_t J = I + 1;
      while (J < Bytes.size() && Bytes[J].first.N == L.N &&
             Bytes[J].first.B == L.B + (J - I) &&
             Same(*Bytes[J].second, int64_t(J - I)))
        ++J;
      return J;
    };
    Task T;
    T.HasOut = true;
    size_t End;
    if (D.Srcs.empty()) {
      T.K = Task::VClear;
      End = Run([](const Dep &E, int64_t) { return E.Srcs.empty(); });
    } else if (S0 && S0->K == Loc::Mem) {
      T.K = Task::VLoad;
      End = Run([&](const Dep &E, int64_t K) {
        const Loc *S = One(E);
        return S && S->K == Loc::Mem && S->Addr.Sum == S0->Addr.Sum &&
               int64_t(S->Addr.Const) == int64_t(S0->Addr.Const) + K;
      });
      T.HasIn = true;
      int64_t SC = int64_t(S0->Addr.Const);
      T.In = {Span::M, S0->Addr.Sum, SC, SC + int64_t(End - I)};
    } else if (S0 && S0->K == Loc::VByte) {
      T.K = Task::VMove;
      End = Run([&](const Dep &E, int64_t K) {
        const Loc *S = One(E);
        return S && S->K == Loc::VByte && S->N == S0->N &&
               int64_t(S->B) == int64_t(S0->B) + K;
      });
      T.HasIn = true;
      T.In = {Span::V, S0->N, S0->B, int64_t(S0->B + (End - I))};
    } else if ((End = group(Bytes, I, T)) == I) {
      T.K = Task::VFill;
      End = Run([&](const Dep &E, int64_t) { return E.Srcs == D.Srcs; });
      T.Val = valueOf(D.Srcs);
    }
    T.Out = {Span::V, L.N, L.B, int64_t(L.B + (End - I))};
    T.Len = unsigned(End - I);
    Tasks.push_back(std::move(T));
    I = End;
  }
}

// A clear of a V register's bytes above a move or a union per group, into
// that word.
void FormSerializer::mergeClears() {
  for (size_t C = 0; C < Tasks.size(); ++C) {
    if (Tasks[C].K != Task::VClear || Tasks[C].Out.Hi != 16)
      continue;
    for (Task &P : Tasks)
      if ((P.K == Task::VMove || P.K == Task::VGroup) && !P.Z &&
          P.Out.Id == Tasks[C].Out.Id && P.Out.Hi == Tasks[C].Out.Lo) {
        P.Z = true;
        P.Out.Hi = 16;
        Tasks.erase(Tasks.begin() + C--);
        break;
      }
  }
}

// An X-style task computing V, made if no earlier one does.
int FormSerializer::provider(const Value &V) {
  for (size_t I = 0; I < Tasks.size(); ++I)
    if ((Tasks[I].K == Task::XDst || Tasks[I].K == Task::Temp) &&
        Tasks[I].Provs.empty() && Tasks[I].Val == V)
      return int(I);
  Task T;
  T.K = Task::Temp;
  T.Val = V;
  Tasks.push_back(std::move(T));
  return int(Tasks.size() - 1);
}

// Greedy reuse: tasks computing the same value copy one of them, preferably
// one whose register no task reads at the entry (it can be written at any
// time); a memory range loaded alone is read from that register instead of
// loaded again; a byte-for-byte copy of memory a V register is loaded from
// stores that register.
void FormSerializer::reuse() {
  std::set<unsigned> Read;
  for (const Task &T : Tasks) {
    Read.insert(T.Val.Regs.begin(), T.Val.Regs.end());
    if (T.SrcReg >= 0)
      Read.insert(unsigned(T.SrcReg));
  }
  auto IsX = [&](const Task &T) {
    return (T.K == Task::XDst || T.K == Task::Temp) && T.Provs.empty();
  };
  auto Free = [&](int I) {
    return Tasks[I].K == Task::XDst && !Read.count(Tasks[I].Out.Id);
  };
  std::map<Value, int> ByValue;
  for (size_t I = 0; I < Tasks.size(); ++I) {
    if (!IsX(Tasks[I]) || Tasks[I].Val.empty())
      continue;
    auto [It, New] = ByValue.try_emplace(Tasks[I].Val, int(I));
    if (!New && !Free(It->second) && Free(int(I)))
      It->second = int(I);
  }
  std::map<Span, int> ByRange;
  for (const auto &[V, I] : ByValue)
    if (V.Regs.empty() && V.Vs.empty() && V.Mems.size() == 1)
      ByRange[V.Mems[0]] = I;
  for (size_t I = 0; I < Tasks.size(); ++I) {
    Task &T = Tasks[I];
    if (!IsX(T) || T.Val.empty())
      continue;
    int P = ByValue[T.Val];
    if (P != int(I)) {
      T.Val = Value();
      T.Provs = {P};
      continue;
    }
    Value Own = T.Val;
    if (Own.Mems.size() + Own.Regs.size() + Own.Vs.size() < 2)
      continue;
    for (const Span &M : Own.Mems) {
      auto It = ByRange.find(M);
      if (It == ByRange.end())
        continue;
      const Task &Q = Tasks[It->second];
      // Not when this task also reads the provider's register at the entry.
      if (Q.K == Task::XDst && is_contained(T.Val.Regs, unsigned(Q.Out.Id)))
        continue;
      T.Val.Mems.erase(find(T.Val.Mems, M));
      T.Provs.push_back(It->second);
    }
  }

  std::map<Span, int> Loaded;
  for (size_t I = 0; I < Tasks.size(); ++I)
    if (Tasks[I].K == Task::VLoad)
      Loaded.try_emplace(Tasks[I].In, int(I));
  for (Task &T : Tasks) {
    if (T.K != Task::VCopy)
      continue;
    auto It = Loaded.find(T.In);
    if (It == Loaded.end())
      continue;
    const Span &V = Tasks[It->second].Out;
    T.K = Task::VStore;
    T.In = {Span::V, V.Id, V.Lo, V.Lo + T.In.size()};
    T.InProv = It->second;
    T.Provs = {It->second};
  }
}

// What T reads at the form's entry, and whether byte for byte.
std::vector<std::pair<Span, bool>> FormSerializer::reads(const Task &T) const {
  std::vector<std::pair<Span, bool>> R;
  for (unsigned N : T.Val.Regs)
    R.push_back({Span::x(N), false});
  for (const Span &M : T.Val.Mems)
    R.push_back({M, false});
  for (const Span &V : T.Val.Vs)
    R.push_back({V, false});
  if (T.SrcReg >= 0)
    R.push_back({Span::x(unsigned(T.SrcReg)), false});
  if (T.HasIn && T.InProv < 0)
    R.push_back({T.In, true});
  for (size_t I = 0; I < T.GIns.size(); ++I)
    if (T.GProvs[I] < 0)
      R.push_back({T.GIns[I], true});
  return R;
}

// A copy of S taken before it is overwritten: a register that already holds
// it, or a V temporary when it is read byte for byte, else an X one.
int FormSerializer::save(const Span &S, bool Exact,
                         std::map<std::pair<Span, bool>, int> &Saved,
                         const std::vector<bool> &Done) {
  auto [It, New] = Saved.try_emplace({S, Exact}, int(Tasks.size()));
  if (!New)
    return It->second;
  if (!Exact) {
    Value Want;
    if (S.S == Span::X)
      Want.Regs = {S.Id};
    else if (S.S == Span::M)
      Want.Mems = {S};
    else
      Want.Vs = {S};
    for (size_t P = 0; P < Done.size(); ++P)
      if (Done[P] && (Tasks[P].K == Task::XDst || Tasks[P].K == Task::Temp ||
                      Tasks[P].K == Task::Save) &&
          Tasks[P].Provs.empty() && Tasks[P].Val == Want)
        return It->second = int(P);
  }
  Task T;
  if (Exact) {
    T.K = Task::VSave;
    T.HasIn = true;
    T.In = S;
  } else {
    T.K = Task::Save;
    if (S.S == Span::X)
      T.Val.Regs = {S.Id};
    else if (S.S == Span::M)
      T.Val.Mems = {S};
    else
      T.Val.Vs = {S};
  }
  Tasks.push_back(std::move(T));
  return It->second;
}

// T reads S from task By instead of at the entry.
void FormSerializer::replace(Task &T, const Span &S, int By) {
  auto Drop = [&](auto &Vec, const auto &E) {
    auto It = find(Vec, E);
    if (It == Vec.end())
      return false;
    Vec.erase(It);
    T.Provs.push_back(By);
    return true;
  };
  if (S.S == Span::X && Drop(T.Val.Regs, S.Id))
    return;
  if (Drop(T.Val.Mems, S) || Drop(T.Val.Vs, S))
    return;
  if (S.S == Span::X && T.SrcReg == int(S.Id)) {
    T.SrcReg = -1;
    T.Provs = {By};
    return;
  }
  if (T.HasIn && T.InProv < 0 && T.In == S) {
    T.InProv = By;
    T.Provs.push_back(By);
    return;
  }
  for (size_t I = 0; I < T.GIns.size(); ++I)
    if (T.GProvs[I] < 0 && T.GIns[I] == S) {
      T.GProvs[I] = By;
      T.Provs.push_back(By);
      return;
    }
}

// The tasks in an order where each reads its locations before they are
// overwritten and after the tasks it reads from; false if cycles keep coming.
bool FormSerializer::order(std::vector<int> &Order) {
  std::vector<bool> Done;
  size_t Limit = 4 * Tasks.size() + 64;
  std::map<std::pair<Span, bool>, int> Saved;
  auto Waits = [&](size_t B) {
    for (int P : Tasks[B].Provs)
      if (!Done[P])
        return true;
    if (!Tasks[B].HasOut)
      return false;
    for (size_t A = 0; A < Tasks.size(); ++A)
      if (A != B && !Done[A])
        for (const auto &[S, Exact] : reads(Tasks[A]))
          if (mayOverlap(S, Tasks[B].Out))
            return true;
    return false;
  };
  auto DefinesTemp = [&](const Task &T) {
    return T.K == Task::Temp || T.K == Task::Save || T.K == Task::VSave;
  };
  while (Order.size() < Tasks.size()) {
    Done.resize(Tasks.size(), false);
    // One task at a time: first a task reading a temporary (to end it),
    // then any other, and a new temporary last.
    int Pick = -1, Best = 3;
    for (size_t B = 0; B < Tasks.size() && Best; ++B) {
      if (Done[B] || Waits(B))
        continue;
      int Rank = DefinesTemp(Tasks[B]) ? 2
                 : any_of(Tasks[B].Provs,
                          [&](int P) { return DefinesTemp(Tasks[P]); })
                     ? 0
                     : 1;
      if (Rank < Best) {
        Best = Rank;
        Pick = int(B);
      }
    }
    if (Pick >= 0) {
      Done[Pick] = true;
      Order.push_back(Pick);
      continue;
    }
    if (Tasks.size() > Limit)
      return false;
    // A cycle: the first task whose providers are done goes next, the
    // locations it overwrites saved first for the tasks still reading them.
    size_t B = 0;
    while (B < Tasks.size() &&
           (Done[B] || any_of(Tasks[B].Provs, [&](int P) { return !Done[P]; })))
      ++B;
    assert(B < Tasks.size() && "HBNG: no task to break a cycle with");
    Span Out = Tasks[B].Out;
    size_t N = Tasks.size();
    for (size_t A = 0; A < N; ++A) {
      if (A == B || Done[A])
        continue;
      for (const auto &[S, Exact] : reads(Tasks[A]))
        if (mayOverlap(S, Out)) {
          int By = save(S, Exact, Saved, Done);
          replace(Tasks[A], S, By);
        }
    }
  }
  return true;
}

// Numbers the temporaries, each free again after its last reader; false if
// more than NumTemps of a kind are live at once. A VCopy loading through a
// V temporary of its own holds it only while it runs.
bool FormSerializer::allocate(const std::vector<int> &Order) {
  std::vector<unsigned> Pos(Tasks.size());
  for (size_t I = 0; I < Order.size(); ++I)
    Pos[Order[I]] = I;
  std::vector<int> Last(Tasks.size(), -1);
  for (size_t I = 0; I < Tasks.size(); ++I)
    for (int P : Tasks[I].Provs)
      Last[P] = std::max(Last[P], int(Pos[I]));
  TempNo.assign(Tasks.size(), -1);
  // For each number, the last position it is live at, X then V.
  std::array<std::vector<int>, 2> Busy;
  for (size_t At = 0; At < Order.size(); ++At) {
    int I = Order[At];
    const Task &T = Tasks[I];
    int Space;
    if (T.K == Task::Temp || T.K == Task::Save)
      Space = 0;
    else if (T.K == Task::VSave || (T.K == Task::VCopy && T.InProv < 0))
      Space = 1;
    else
      continue;
    std::vector<int> &B = Busy[Space];
    int End = T.K == Task::VCopy ? int(At) : std::max(Last[I], int(At));
    auto Free = find_if(B, [&](int E) { return E < int(At); });
    TempNo[I] = int(Free - B.begin());
    if (Free == B.end())
      B.push_back(End);
    else
      *Free = End;
    R.C.TempDefs += T.K != Task::VCopy;
  }
  R.C.Temps = Busy[0].size();
  R.C.VTemps = Busy[1].size();
  return R.C.Temps <= word::NumTemps && R.C.VTemps <= word::NumTemps;
}

void FormSerializer::put(uint32_t W, const Exts &E) {
  WordCounts &C = R.C;
  switch (word::kindOf(W)) {
  case word::KindReg:
    ++C.Reg;
    break;
  case word::KindLoad:
    ++C.Load;
    break;
  case word::KindStore:
    ++C.Store;
    break;
  case word::KindOther:
    ++(word::isControl(W) ? C.Control : C.Value);
    break;
  default:
    ++C.V;
    if (word::kindOf(W) == word::KindVReg && (W & 3) == word::VGroup)
      ++C.VGroup;
    break;
  }
  R.Words.push_back(W);
  for (size_t I = 0; I < E.W.size(); ++I) {
    switch (word::extKind(E.W[I])) {
    case word::ExtIndex:
      ++C.XIndex;
      break;
    case word::ExtLo12:
      ++C.XLo12;
      break;
    case word::ExtOffset:
      ++C.XOffset;
      break;
    case word::ExtLength:
      ++C.XLength;
      break;
    case word::ExtLane:
      ++C.XLane;
      break;
    case word::ExtAlign:
      ++C.XAlign;
      break;
    }
    if (int(I) == E.Lo12)
      R.Fixups.push_back({unsigned(R.Words.size()), E.Lo12Offset});
    R.Words.push_back(E.W[I]);
  }
}

// The base, offset field and extension words of address A; false if they
// can't be encoded. The base is SP or FP if the address has one, else a
// send, else nothing (the address is its offset); every other term is an
// index, scaled or extended.
bool FormSerializer::address(Term A, unsigned &Base, int32_t &Off, Exts &E,
                             MemWord *MW) {
  // A symbol's value code, or NoneCode.
  auto CodeOf = [](StringRef Name) -> unsigned {
    if (Name == "<SP>")
      return word::SPCode;
    if (Name == "<FP>")
      return word::FPCode;
    unsigned I;
    if (Name.consume_front("S") && !Name.getAsInteger(10, I) &&
        I < hbng::MaxBlockSends)
      return I;
    return word::NoneCode;
  };
  struct Index {
    unsigned Code;
    word::IndexExtend Ext = word::ExtendNone;
    unsigned Shift = 0;
    bool Neg = false;
  };
  std::string Why;
  SmallVector<unsigned, 2> Plain;
  SmallVector<Index, 2> Indices;
  std::optional<unsigned> Lo12;
  for (const TermPart &P : Pool.parts(A)) {
    if (P.K == TermPart::Masked) {
      Why = "mask";
      break;
    }
    if (P.K == TermPart::Extend) {
      auto In = Pool.parts(P.Inner);
      unsigned Code = word::NoneCode;
      if (In.size() == 1 && In[0].K == TermPart::Symbol &&
          In[0].Coeff == 1 && P.Inner.Const == 0)
        Code = CodeOf(In[0].Name);
      if (Code == word::NoneCode || P.Coeff != 1 || P.Shift > 7) {
        Why = "extension";
        break;
      }
      Indices.push_back({Code,
                         P.ExtKind == Ext::SXTW ? word::ExtendSXTW
                                                : word::ExtendUXTW,
                         P.Shift, false});
      continue;
    }
    StringRef Name = P.Name;
    if (Name.consume_front("LO12@")) {
      unsigned At;
      if (P.Coeff != 1 || Name.getAsInteger(10, At) || Lo12) {
        Why = "lo12";
        break;
      }
      Lo12 = At;
      continue;
    }
    unsigned Code = CodeOf(P.Name);
    if (Code == word::NoneCode) {
      Why = "symbol " + P.Name.str();
      break;
    }
    if (P.Coeff == 1) {
      Plain.push_back(Code);
      continue;
    }
    bool Neg = int64_t(P.Coeff) < 0;
    uint64_t Mag = Neg ? -P.Coeff : P.Coeff;
    if (!isPowerOf2_64(Mag) || Log2_64(Mag) > 7) {
      Why = "scale";
      break;
    }
    Indices.push_back({Code, word::ExtendNone, unsigned(Log2_64(Mag)), Neg});
  }
  int64_t C = int64_t(A.Const);
  if (!Why.empty()) {
    Transfer Part;
    Part.Deps.emplace(Loc::mem(A), Dep());
    unencodable("address(" + Why + ")", Part);
    return false;
  }

  Base = word::NoneCode;
  auto It = find_if(Plain, [](unsigned Code) { return Code >= word::HeldCode; });
  if (It == Plain.end())
    It = Plain.begin();
  if (It != Plain.end()) {
    Base = *It;
    Plain.erase(It);
  }
  for (unsigned Code : Plain)
    Indices.push_back({Code});
  for (const Index &X : Indices)
    E.W.push_back(word::indexExt(X.Code, X.Ext, X.Shift, X.Neg));
  if (Lo12) {
    E.Lo12 = int(E.W.size());
    E.Lo12Offset = *Lo12;
    E.W.push_back(word::lo12Ext(0));
  }
  Off = 0;
  if (isIntN(word::OffBits, C))
    Off = int32_t(C);
  else
    offsetWords(C, E.W);
  if (MW) {
    MW->Offset = C;
    MW->Base = Base == word::SPCode   ? 'P'
               : Base == word::FPCode ? 'F'
               : Base == word::NoneCode ? 'A'
                                        : 'S';
    MW->SendIndex = Base < hbng::MaxBlockSends ? Base : 0;
  }
  return true;
}

// A memory word of kind K for the bytes of M, with register field R, and a V
// word's start byte.
void FormSerializer::emitMem(word::Kind K, uint32_t R, bool Acc, const Span &M,
                             unsigned VStart) {
  bool IsV = K == word::KindVLoad || K == word::KindVStore;
  unsigned Base, N = M.size();
  int32_t Off;
  Exts E;
  MemWord MW;
  MW.IsV = IsV;
  MW.Size = N;
  if (!address(base(M), Base, Off, E, &MW))
    return;
  this->R.Mems.push_back(MW);
  unsigned Size = word::SizeLength;
  if (isPowerOf2_32(N) && Log2_32(N) <= (IsV ? word::MaxVLogSize
                                             : word::MaxLogSize))
    Size = Log2_32(N);
  else
    E.W.push_back(word::ext(word::ExtLength, N));
  if (VStart)
    E.W.push_back(word::laneExt(VStart, 0, 0, word::LaneSameGroup));
  put(word::mem(K, R, Acc, Base, Size, Off), E);
}

// An X register's field; 31 is SP's tag.
uint32_t FormSerializer::xreg(unsigned N) {
  if (N == 31) {
    ++R.C.SPTag;
    return word::field(word::SPTagReg, true);
  }
  return word::field(N, false);
}

// The register holding task P's result: its destination or its temporary.
uint32_t FormSerializer::provReg(int P) {
  if (Tasks[P].K == Task::XDst)
    return xreg(Tasks[P].Out.Id);
  return word::field(unsigned(TempNo[P]), true);
}

// D <- T's value: register words two sources at a time (D itself first when
// it is one, read at the entry), then loads and V unions ORed in.
void FormSerializer::emitOr(uint32_t D, const Task &T) {
  SmallVector<uint32_t, 4> Xs;
  for (unsigned N : T.Val.Regs)
    Xs.push_back(xreg(N));
  for (int P : T.Provs)
    Xs.push_back(provReg(P));
  auto Own = find(Xs, D);
  if (Own != Xs.end())
    std::rotate(Xs.begin(), Own, Own + 1);
  bool Written = false;
  if (!Xs.empty()) {
    put(word::reg(D, Xs[0], Xs.size() > 1 ? Xs[1] : ZeroField));
    for (size_t I = 2; I < Xs.size(); ++I)
      put(word::reg(D, D, Xs[I]));
    Written = true;
  }
  for (const Span &M : T.Val.Mems) {
    emitMem(word::KindLoad, D, Written, M);
    Written = true;
  }
  for (const Span &V : T.Val.Vs) {
    put(word::vx(word::VToX, D, word::field(V.Id, false),
                 Written ? D : ZeroField, unsigned(V.Lo), V.size()));
    Written = true;
  }
  if (!Written)
    put(word::reg(D, ZeroField, ZeroField));
}

void FormSerializer::emitStore(const Task &T) {
  uint32_t Src = T.SrcReg >= 0     ? xreg(unsigned(T.SrcReg))
                 : T.Provs.empty() ? ZeroField
                                   : provReg(T.Provs[0]);
  R.C.StoreAcc += T.Acc;
  emitMem(word::KindStore, Src, T.Acc, T.Out);
}

// Vd <- unions per group of the sources, two per word, Vd itself first when
// it is one; the later words OR into Vd.
void FormSerializer::emitGroup(const Task &T) {
  struct Src {
    uint32_t F;
    unsigned Start;
  };
  SmallVector<Src, 4> Srcs;
  uint32_t D = word::field(T.Out.Id, false);
  unsigned DS = unsigned(T.Out.Lo);
  for (size_t I = 0; I < T.GIns.size(); ++I) {
    const Span &S = T.GIns[I];
    uint32_t F = T.GProvs[I] >= 0 ? vtemp(T.GProvs[I])
                                  : word::field(S.Id, false);
    Srcs.push_back({F, unsigned(S.Lo)});
  }
  auto Own = find_if(Srcs, [&](const Src &S) { return S.F == D; });
  if (Own != Srcs.end())
    std::rotate(Srcs.begin(), Own, Own + 1);
  unsigned LogLen = Log2_32(T.Len), LogG = Log2_32(T.G);
  auto Word = [&](Src A, Src B, bool Z) {
    Exts E;
    if (DS || A.Start || B.Start || T.GIn != T.G)
      E.W.push_back(word::laneExt(
          DS, A.Start, B.Start,
          T.GIn != T.G ? Log2_32(T.GIn) : word::LaneSameGroup));
    put(word::vgroup(D, A.F, B.F, LogLen, LogG, Z), E);
  };
  Src None{VZeroField, 0};
  Word(Srcs[0], Srcs.size() > 1 ? Srcs[1] : None, T.Z);
  for (size_t I = 2; I < Srcs.size(); ++I)
    Word({D, DS}, Srcs[I], false);
}

void FormSerializer::emit(int I) {
  const Task &T = Tasks[I];
  uint32_t VD = word::field(T.Out.Id, false);
  switch (T.K) {
  case Task::XDst:
    emitOr(xreg(T.Out.Id), T);
    break;
  case Task::Temp:
  case Task::Save:
    emitOr(word::field(unsigned(TempNo[I]), true), T);
    break;
  case Task::VSave:
    if (T.In.S == Span::V)
      put(word::vmove(vtemp(I), word::field(T.In.Id, false),
                      unsigned(T.In.Lo), unsigned(T.In.Lo), T.In.size(),
                      false));
    else
      emitMem(word::KindVLoad, vtemp(I), false, T.In);
    break;
  case Task::Store:
    emitStore(T);
    break;
  case Task::VLoad:
    // From a saved copy of the memory, at the temporary's byte 0.
    if (T.InProv >= 0)
      put(word::vmove(VD, vtemp(T.InProv), unsigned(T.Out.Lo), 0, T.Len,
                      false));
    else
      emitMem(word::KindVLoad, VD, false, T.In, unsigned(T.Out.Lo));
    break;
  case Task::VStore:
    // From a V temporary, or the register a load wrote, as In says.
    emitMem(word::KindVStore,
            T.InProv >= 0 && Tasks[T.InProv].K == Task::VSave
                ? vtemp(T.InProv)
                : word::field(T.In.Id, false),
            false, T.Out, unsigned(T.In.Lo));
    break;
  case Task::VMove:
    put(word::vmove(VD,
                    T.InProv >= 0 ? vtemp(T.InProv)
                                  : word::field(T.In.Id, false),
                    unsigned(T.Out.Lo), unsigned(T.In.Lo), T.Len, T.Z));
    break;
  case Task::VClear:
    put(word::vmove(VD, VZeroField, unsigned(T.Out.Lo), 0, T.Len, false));
    break;
  case Task::VFill: {
    SmallVector<uint32_t, 2> Xs;
    for (unsigned N : T.Val.Regs)
      Xs.push_back(xreg(N));
    for (int P : T.Provs)
      Xs.push_back(provReg(P));
    assert(Xs.size() <= 2 && "HBNG: a V fill from more than two registers");
    put(word::vx(word::VFromX, VD, Xs.size() > 0 ? Xs[0] : ZeroField,
                 Xs.size() > 1 ? Xs[1] : ZeroField, unsigned(T.Out.Lo),
                 T.Len));
    break;
  }
  case Task::VCopy: {
    uint32_t VT = vtemp(T.InProv >= 0 ? T.InProv : I);
    if (T.InProv < 0)
      emitMem(word::KindVLoad, VT, false, T.In);
    emitMem(word::KindVStore, VT, false, T.Out);
    break;
  }
  case Task::VGroup:
    emitGroup(T);
    break;
  }
}

// SP and FP updates, last, each an address term, optionally aligned. One
// that reads the other's entry value goes first.
void FormSerializer::values(const Transfer &T) {
  auto Reads = [&](const Term &V, StringRef Name) {
    return any_of(Pool.parts(V),
                  [&](const TermPart &P) { return P.Name == Name; });
  };
  bool SPReadsFP = T.SP && T.FP && Reads(*T.SP, "<FP>");
  bool FPReadsSP = T.SP && T.FP && Reads(*T.FP, "<SP>");
  if (SPReadsFP && FPReadsSP) {
    Transfer Part;
    Part.SP = T.SP;
    Part.FP = T.FP;
    unencodable("sp-fp-cycle", Part);
    return;
  }
  SmallVector<std::pair<word::ValueDst, Term>, 2> Updates;
  if (T.SP)
    Updates.push_back({word::DstSP, *T.SP});
  if (T.FP)
    Updates.insert(FPReadsSP ? Updates.begin() : Updates.end(),
                   {word::DstFP, *T.FP});
  for (const auto &[Dst, Full] : Updates) {
    // An alignment, (A & -2^k): A, then its low k bits cleared.
    Term V = Full;
    unsigned Align = 0;
    auto Outer = Pool.parts(V);
    if (Outer.size() == 1 && Outer[0].K == TermPart::Masked &&
        Outer[0].Coeff == 1 && V.Const == 0 && isPowerOf2_64(-Outer[0].Mask)) {
      V = Outer[0].Inner;
      Align = Log2_64(-Outer[0].Mask);
    }
    unsigned Base;
    int32_t Off;
    Exts E;
    if (!address(V, Base, Off, E)) {
      Transfer Part;
      (Dst == word::DstSP ? Part.SP : Part.FP) = Full;
      unencodable("value", Part);
      continue;
    }
    if (Align)
      E.W.push_back(word::alignExt(Align));
    put(word::value(Dst, Base, Off), E);
  }
}

Serialized FormSerializer::run(const Transfer &T) {
  if (T.isOpaque()) {
    put(word::control(T.Opaque == Transfer::Svc ? word::OpSvc
                                                : word::OpAlarm));
    return std::move(R);
  }
  for (const auto &[L, D] : T.Deps)
    if (L.K == Loc::Reg) {
      Task X;
      X.K = Task::XDst;
      X.HasOut = true;
      X.Out = Span::x(L.N);
      X.Val = valueOf(D.Srcs);
      Tasks.push_back(std::move(X));
    }
  memoryWrites(T.Deps);
  vectorWrites(T.Deps);
  mergeClears();
  // Values that need a register: a destination's or a temporary.
  for (size_t I = 0; I < Tasks.size(); ++I) {
    const Task &K = Tasks[I];
    bool Needs = (K.K == Task::Store && !K.Val.empty()) ||
                 (K.K == Task::VFill &&
                  (K.Val.Regs.size() > 2 || !K.Val.Mems.empty() ||
                   !K.Val.Vs.empty()));
    if (!Needs)
      continue;
    Value V = K.Val;
    int P = provider(V);
    Tasks[I].Val = Value();
    Tasks[I].Provs = {P};
  }
  reuse();
  std::vector<int> Order;
  if (!order(Order)) {
    unencodable("order", T);
    return std::move(R);
  }
  LLVM_DEBUG({
    static const char *Names[] = {"xdst",   "temp",   "save",   "vsave",
                                  "store",  "vload",  "vstore", "vmove",
                                  "vclear", "vfill",  "vcopy",  "vgroup"};
    dbgs() << "form:\n" << printTransfer(Pool, T);
    for (int I : Order) {
      const Task &K = Tasks[I];
      dbgs() << "  " << I << " " << Names[K.K];
      if (K.HasOut)
        dbgs() << " out " << int(K.Out.S) << ":" << K.Out.Id << "[" << K.Out.Lo
               << "," << K.Out.Hi << ")";
      for (const auto &[Sp, Exact] : reads(K))
        dbgs() << " in " << int(Sp.S) << ":" << Sp.Id << "[" << Sp.Lo << ","
               << Sp.Hi << ")";
      for (int P : K.Provs)
        dbgs() << " from " << P;
      if (K.SrcReg >= 0)
        dbgs() << " reg " << K.SrcReg;
      dbgs() << "\n";
    }
  });
  if (!allocate(Order)) {
    unencodable("temps", T);
    return std::move(R);
  }
  for (int I : Order)
    emit(I);
  values(T);
  if (!R.ok()) {
    R.Words.clear();
    R.Fixups.clear();
  }
  return std::move(R);
}

//===----------------------------------------------------------------------===//
// Running the words

// The words' meaning: each location's tag as the entry locations it is the
// union of.
class Runner {
  TermPool &Pool;
  ArrayRef<uint32_t> Words;
  std::map<unsigned, unsigned> Lo12At; // word index -> instruction offset
  std::array<LocSet, 32> X;            // 31: SP's tag
  std::array<LocSet, word::NumTemps> T;
  std::array<std::array<LocSet, 16>, 32> V;
  std::array<std::array<LocSet, 16>, word::NumTemps> VT;
  std::map<Loc, LocSet> Mem;
  Term SP, FP;
  std::string Err;
  LocSet Empty;
  std::array<LocSet, 16> Zeros;

public:
  Runner(TermPool &Pool, const Serialized &S)
      : Pool(Pool), Words(S.Words), SP(Pool.sp()), FP(Pool.fp()) {
    for (const Lo12Fixup &F : S.Fixups)
      Lo12At[F.Word] = F.Offset;
    for (unsigned N = 0; N < 32; ++N) {
      X[N] = {Loc::x(N)};
      for (unsigned B = 0; B < 16; ++B)
        V[N][B] = {Loc::v(N, B)};
    }
  }
  void run();
  std::string compare(const Transfer &Form);

private:
  // A word's extension words.
  struct Ext {
    SmallVector<uint32_t, 2> Index, Offset;
    std::optional<uint32_t> Length, Lane, Align;
    std::optional<unsigned> Lo12;
  };
  bool fail(const Twine &Why) {
    if (Err.empty())
      Err = Why.str();
    return false;
  }
  LocSet *xf(uint32_t F, bool Write);
  std::array<LocSet, 16> *vf(uint32_t F, bool Write);
  LocSet memAt(Term A) {
    auto It = Mem.find(Loc::mem(A));
    return It != Mem.end() ? It->second : LocSet{Loc::mem(A)};
  }
  bool exts(size_t &I, unsigned Allowed, Ext &E);
  bool code(unsigned C, Term &A);
  bool address(uint32_t W, const Ext &E, Term &A);
  bool memory(uint32_t W, const Ext &E, bool IsV);
  bool vreg(uint32_t W, const Ext &E);
  bool step(size_t &I);
};

LocSet *Runner::xf(uint32_t F, bool Write) {
  unsigned N = F >> 1;
  if (F & 1) {
    if (N < word::NumTemps)
      return &T[N];
    if (N == word::SPTagReg)
      return &X[31];
  } else if (N < 31) {
    return &X[N];
  } else if (!Write) {
    Empty.clear();
    return &Empty;
  }
  fail("bad X field " + Twine(F));
  return nullptr;
}

std::array<LocSet, 16> *Runner::vf(uint32_t F, bool Write) {
  unsigned N = F >> 1;
  if (!(F & 1))
    return &V[N];
  if (N < word::NumTemps)
    return &VT[N];
  if (N == word::VZero && !Write) {
    for (LocSet &S : Zeros)
      S.clear();
    return &Zeros;
  }
  fail("bad V field " + Twine(F));
  return nullptr;
}

// The extension words from I on, each of a sub-kind in Allowed (a bit per
// sub-kind).
bool Runner::exts(size_t &I, unsigned Allowed, Ext &E) {
  unsigned Seen = 0;
  for (; I < Words.size() && word::kindOf(Words[I]) == word::KindExt; ++I) {
    uint32_t W = Words[I];
    unsigned K = word::extKind(W);
    uint32_t P = word::extPayload(W);
    if (!(Allowed >> K & 1))
      return fail("extension word " + Twine(K) + " after this word");
    if (K != word::ExtIndex && K != word::ExtOffset && (Seen >> K & 1))
      return fail("two extension words " + Twine(K));
    Seen |= 1u << K;
    switch (K) {
    case word::ExtIndex:
      E.Index.push_back(P);
      break;
    case word::ExtLo12: {
      auto It = Lo12At.find(I);
      if (It == Lo12At.end())
        return fail("LO12 word without a fixup");
      E.Lo12 = It->second;
      break;
    }
    case word::ExtOffset:
      E.Offset.push_back(P);
      break;
    case word::ExtLength:
      E.Length = P;
      break;
    case word::ExtLane:
      E.Lane = P;
      break;
    case word::ExtAlign:
      E.Align = P;
      break;
    default:
      return fail("reserved extension word " + Twine(K));
    }
  }
  return true;
}

// A value code's value at the form's entry.
bool Runner::code(unsigned C, Term &A) {
  if (C < hbng::MaxBlockSends)
    A = Pool.send(C);
  else if (C == word::SPCode)
    A = SP;
  else if (C == word::FPCode)
    A = FP;
  else
    return fail("value code " + Twine(C));
  return true;
}

// The address of a memory or value word: base, index terms, LO12, offset,
// alignment.
bool Runner::address(uint32_t W, const Ext &E, Term &A) {
  unsigned Base = word::memBase(W);
  A = TermPool::constant(0);
  if (Base != word::NoneCode && !code(Base, A))
    return false;
  for (uint32_t P : E.Index) {
    unsigned Kind = P >> 18 & 3, Shift = P >> 15 & 7;
    Term S;
    if ((P & 0x3fff) || Kind > word::ExtendSXTW || !code(P >> 20 & 63, S))
      return fail("bad INDEX word");
    if (Kind == word::ExtendNone)
      S = Pool.mul(S, uint64_t(1) << Shift);
    else
      S = Pool.ext(S, Kind == word::ExtendSXTW ? hbng::Ext::SXTW
                                               : hbng::Ext::UXTW,
                   Shift);
    if (P >> 14 & 1)
      S = Pool.neg(S);
    A = Pool.add(A, S);
  }
  if (E.Lo12)
    A = Pool.add(A, Pool.lo12At(*E.Lo12));
  int64_t C = word::memOff(W);
  if (!E.Offset.empty()) {
    if (C)
      return fail("an offset and OFFSET words");
    C = SignExtend64<word::ExtPayloadBits>(E.Offset[0]);
    for (size_t K = 1; K < E.Offset.size(); ++K)
      C = int64_t(uint64_t(C) << word::ExtPayloadBits | E.Offset[K]);
  }
  A = Pool.plus(A, C);
  if (E.Align) {
    if (*E.Align > 63)
      return fail("bad ALIGN word");
    A = Pool.mask(A, ~((uint64_t(1) << *E.Align) - 1));
  }
  return true;
}

// An X or V load or store.
bool Runner::memory(uint32_t W, const Ext &E, bool IsV) {
  unsigned K = word::kindOf(W);
  bool IsLoad = K == word::KindLoad || K == word::KindVLoad;
  bool Acc = word::memAcc(W);
  unsigned Size = word::memSize(W);
  Term A;
  if (!address(W, E, A))
    return false;
  unsigned N;
  if (Size == word::SizeLength) {
    if (!E.Length || !*E.Length)
      return fail("size 7 without LENGTH");
    N = *E.Length;
  } else if (E.Length) {
    return fail("LENGTH with a size");
  } else if (Size > (IsV ? word::MaxVLogSize : word::MaxLogSize)) {
    return fail("bad size " + Twine(Size));
  } else {
    N = 1u << Size;
  }
  if (!IsV) {
    LocSet *R = xf(word::fieldD(W), IsLoad);
    if (!R)
      return false;
    if (IsLoad) {
      LocSet U = Acc ? *R : LocSet();
      for (unsigned K = 0; K < N; ++K) {
        LocSet M = memAt(Pool.plus(A, K));
        U.insert(M.begin(), M.end());
      }
      *R = std::move(U);
    } else {
      LocSet Src = *R;
      for (unsigned K = 0; K < N; ++K) {
        Term B = Pool.plus(A, K);
        LocSet U = Acc ? memAt(B) : LocSet();
        U.insert(Src.begin(), Src.end());
        Mem[Loc::mem(B)] = std::move(U);
      }
    }
    return true;
  }
  unsigned S = E.Lane ? *E.Lane >> 22 & 15 : 0;
  if (E.Lane && (*E.Lane & 0x3fffff) != word::LaneSameGroup << 11)
    return fail("a V memory word's LANE with more than a start");
  if (S + N > 16)
    return fail("V bytes beyond 16");
  auto *R = vf(word::fieldD(W), IsLoad);
  if (!R)
    return false;
  for (unsigned K = 0; K < N; ++K) {
    Term B = Pool.plus(A, K);
    if (IsLoad) {
      LocSet U = Acc ? (*R)[S + K] : LocSet();
      LocSet M = memAt(B);
      U.insert(M.begin(), M.end());
      (*R)[S + K] = std::move(U);
    } else {
      LocSet U = Acc ? memAt(B) : LocSet();
      U.insert((*R)[S + K].begin(), (*R)[S + K].end());
      Mem[Loc::mem(B)] = std::move(U);
    }
  }
  return true;
}

// A V register operation.
bool Runner::vreg(uint32_t W, const Ext &E) {
  unsigned Op = W & 3;
  if (Op == word::VGroup) {
    if (W >> 2 & 3)
      return fail("bad GROUP word");
    unsigned Len = 1u << (W >> 8 & 7), G = 1u << (W >> 5 & 7);
    unsigned DS = 0, AS = 0, BS = 0, GIn = G;
    if (E.Lane) {
      DS = *E.Lane >> 22 & 15;
      AS = *E.Lane >> 18 & 15;
      BS = *E.Lane >> 14 & 15;
      unsigned L = *E.Lane >> 11 & 7;
      if (L != word::LaneSameGroup)
        GIn = 1u << L;
    }
    unsigned Groups = Len / G;
    if (!Groups || DS + Len > 16 || AS + Groups * GIn > 16 ||
        BS + Groups * GIn > 16)
      return fail("V group beyond 16 bytes");
    auto *AP = vf(word::fieldA(W), false);
    if (!AP)
      return false;
    std::array<LocSet, 16> A = *AP;
    auto *BP = vf(word::fieldB(W), false);
    if (!BP)
      return false;
    std::array<LocSet, 16> B = *BP;
    std::array<LocSet, 16> Out;
    for (unsigned J = 0; J < Groups; ++J) {
      LocSet U;
      for (unsigned K = 0; K < GIn; ++K) {
        U.insert(A[AS + J * GIn + K].begin(), A[AS + J * GIn + K].end());
        U.insert(B[BS + J * GIn + K].begin(), B[BS + J * GIn + K].end());
      }
      for (unsigned K = 0; K < G; ++K)
        Out[J * G + K] = U;
    }
    auto *D = vf(word::fieldD(W), true);
    if (!D)
      return false;
    for (unsigned K = 0; K < Len; ++K)
      (*D)[DS + K] = std::move(Out[K]);
    if (W >> 4 & 1)
      for (unsigned K = DS + Len; K < 16; ++K)
        (*D)[K].clear();
    return true;
  }
  if (Op == word::VMove) {
    if (W >> 2 & 3)
      return fail("bad MOVE word");
    unsigned S = W >> 13 & 15, Tt = W >> 9 & 15, N = (W >> 5 & 15) + 1;
    if (S + N > 16 || Tt + N > 16)
      return fail("V move beyond 16 bytes");
    auto *A = vf(word::fieldA(W), false);
    if (!A)
      return false;
    std::array<LocSet, 16> Src = *A;
    auto *D = vf(word::fieldD(W), true);
    if (!D)
      return false;
    for (unsigned K = 0; K < N; ++K)
      (*D)[S + K] = Src[Tt + K];
    if (W >> 4 & 1)
      for (unsigned K = S + N; K < 16; ++K)
        (*D)[K].clear();
    return true;
  }
  if (W >> 2 & 1)
    return fail("bad FROMX/TOX word");
  unsigned S = W >> 7 & 15, N = (W >> 3 & 15) + 1;
  if (S + N > 16)
    return fail("V bytes beyond 16");
  if (Op == word::VFromX) {
    LocSet *A = xf(word::fieldA(W), false);
    if (!A)
      return false;
    LocSet U = *A;
    LocSet *B = xf(word::fieldB(W), false);
    if (!B)
      return false;
    U.insert(B->begin(), B->end());
    auto *D = vf(word::fieldD(W), true);
    if (!D)
      return false;
    for (unsigned K = 0; K < N; ++K)
      (*D)[S + K] = U;
    return true;
  }
  // TOX
  auto *A = vf(word::fieldA(W), false);
  LocSet *B = xf(word::fieldB(W), false);
  if (!A || !B)
    return false;
  LocSet U = *B;
  for (unsigned K = 0; K < N; ++K)
    U.insert((*A)[S + K].begin(), (*A)[S + K].end());
  LocSet *D = xf(word::fieldD(W), true);
  if (!D)
    return false;
  *D = std::move(U);
  return true;
}

// Runs the word at I and its extension words.
bool Runner::step(size_t &I) {
  uint32_t W = Words[I++];
  constexpr unsigned AddrExts = 1u << word::ExtIndex | 1u << word::ExtLo12 |
                                1u << word::ExtOffset | 1u << word::ExtAlign;
  constexpr unsigned MemExts = AddrExts | 1u << word::ExtLength;
  Ext E;
  switch (word::kindOf(W)) {
  case word::KindReg: {
    if (!exts(I, 0, E))
      return false;
    if (W & 0x7ff)
      return fail("bad register word");
    LocSet *A = xf(word::fieldA(W), false);
    if (!A)
      return false;
    LocSet U = *A;
    LocSet *B = xf(word::fieldB(W), false);
    if (!B)
      return false;
    U.insert(B->begin(), B->end());
    LocSet *D = xf(word::fieldD(W), true);
    if (!D)
      return false;
    *D = std::move(U);
    return true;
  }
  case word::KindLoad:
  case word::KindStore:
    return exts(I, MemExts, E) && memory(W, E, false);
  case word::KindVLoad:
  case word::KindVStore:
    return exts(I, MemExts | 1u << word::ExtLane, E) && memory(W, E, true);
  case word::KindOther: {
    if (word::isControl(W))
      return fail("a control word among a form's words");
    if (!exts(I, AddrExts, E))
      return false;
    if (W & (0x1f << 22 | 7 << 13))
      return fail("bad value word");
    Term Val;
    if (!address(W, E, Val))
      return false;
    (W >> 27 & 1 ? FP : SP) = Val;
    return true;
  }
  case word::KindVReg:
    return exts(I, (W & 3) == word::VGroup ? 1u << word::ExtLane : 0, E) &&
           vreg(W, E);
  default:
    return fail("an extension word without its word");
  }
}

void Runner::run() {
  size_t I = 0;
  while (I < Words.size() && step(I))
    ;
}

std::string locName(const TermPool &Pool, const Loc &L) {
  switch (L.K) {
  case Loc::Reg:
    return L.N == 31 ? "SP" : "X" + std::to_string(L.N);
  case Loc::VByte:
    return "V" + std::to_string(L.N) + "[" + std::to_string(L.B) + "]";
  case Loc::Mem:
    return "M[" + Pool.str(L.Addr) + "]";
  }
  return "?";
}

std::string setName(const TermPool &Pool, const LocSet &S) {
  std::string Out = "{";
  for (const Loc &L : S)
    Out += (Out.size() > 1 ? " " : "") + locName(Pool, L);
  return Out + "}";
}

std::string Runner::compare(const Transfer &Form) {
  if (!Err.empty())
    return Err;
  auto Check = [&](const Loc &L, const LocSet &Got) {
    auto It = Form.Deps.find(L);
    LocSet Want = It != Form.Deps.end() ? It->second.Srcs : LocSet{L};
    if (Got != Want && Err.empty())
      Err = locName(Pool, L) + ": got " + setName(Pool, Got) + ", want " +
            setName(Pool, Want);
  };
  for (unsigned N = 0; N < 32; ++N) {
    Check(Loc::x(N), X[N]);
    for (unsigned B = 0; B < 16; ++B)
      Check(Loc::v(N, B), V[N][B]);
  }
  for (const auto &[L, D] : Form.Deps)
    if (L.K == Loc::Mem)
      Check(L, memAt(L.Addr));
  for (const auto &[L, S] : Mem)
    Check(L, S);
  Term WantSP = Form.SP ? *Form.SP : Pool.sp();
  Term WantFP = Form.FP ? *Form.FP : Pool.fp();
  if (SP != WantSP && Err.empty())
    Err = "SP: got " + Pool.str(SP) + ", want " + Pool.str(WantSP);
  if (FP != WantFP && Err.empty())
    Err = "FP: got " + Pool.str(FP) + ", want " + Pool.str(WantFP);
  return Err;
}

} // namespace

Serialized llvm::hbng::serialize(const TermPool &Pool, const Transfer &Form) {
  return FormSerializer(Pool).run(Form);
}

std::string llvm::hbng::verify(TermPool &Pool, const Transfer &Form,
                               const Serialized &S) {
  if (Form.isOpaque()) {
    uint32_t Want = word::control(
        Form.Opaque == Transfer::Svc ? word::OpSvc : word::OpAlarm);
    return S.Words.size() == 1 && S.Words[0] == Want ? "" : "control word";
  }
  Runner R(Pool, S);
  R.run();
  return R.compare(Form);
}
