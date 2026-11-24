//===-- AArch64HBNGSerialize.cpp - HBNG annotation words ------------------===//
//
// A form's transfer as the coprocessor's 32-bit words.
//
// A form reads every location at its entry; the words run in order. Each
// written location becomes a task (an OR into an X register, a store),
// ordered so that a location is read before a task overwrites it.
//
//===----------------------------------------------------------------------===//

#include "AArch64HBNGSerialize.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/Debug.h"
#include "llvm/Support/HBNGFormat.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Support/raw_ostream.h"
#include <algorithm>
#include <array>
#include <map>
#include <tuple>

using namespace llvm;
using namespace llvm::hbng;

#define DEBUG_TYPE "hbng-serialize"

namespace {

// Locations: an X register (31: SP's tag), or bytes [Lo, Hi) of memory at
// one sum (Id), Lo the constant.
struct Span {
  enum Space : uint8_t { X, M } S = X;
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

// What an OR into a register reads at the form's entry: X registers and
// memory ranges (each ORed into one tag).
struct Value {
  std::vector<unsigned> Regs;
  std::vector<Span> Mems;
  bool empty() const { return Regs.empty() && Mems.empty(); }
};

struct Task {
  enum Kind : uint8_t {
    XDst,  // Xd <- Val
    Store, // M[Out] <- SrcReg or Z
  } K;
  Span Out;
  Value Val;
  int SrcReg = -1;  // a Store's register; -1: Z
  bool Acc = false; // a Store ORing into the bytes' own tags
};

// The bytes of memory sum Id at [Lo, Hi) as a term.
Term base(const Span &S) { return {S.Id, uint64_t(S.Lo)}; }

// The extension words after a word.
struct Exts {
  SmallVector<uint32_t, 4> W;
};

const uint32_t ZeroField = word::field(word::ZeroReg, false);

class FormSerializer {
  const TermPool &Pool;
  Serialized R;
  std::vector<Task> Tasks;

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
  bool order(std::vector<int> &Order);
  std::vector<Span> reads(const Task &T) const;

  // Encoding.
  void put(uint32_t W, const Exts &E = {});
  bool address(Term A, unsigned &Base, int32_t &Off, Exts &E);
  void emitMem(word::Kind K, uint32_t R, bool Acc, const Span &M);
  uint32_t xreg(unsigned N);
  void emitOr(uint32_t D, const Task &T);
  void emitStore(const Task &T);
  void emit(int I);
};

// Memory bytes grouped into ranges of consecutive constants at one sum.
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
      llvm_unreachable("HBNG: V bytes are not serialized");
    }
  }
  std::sort(V.Regs.begin(), V.Regs.end());
  return V;
}

// The memory bytes written, as runs of bytes that all get the same tag
// (Store), or each byte its own tag ORed with it.
void FormSerializer::memoryWrites(const std::map<Loc, Dep> &Deps) {
  ByteList Bytes;
  for (const auto &[L, D] : Deps)
    if (L.K == Loc::Mem)
      Bytes.push_back({L, &D});
  // Sorted by sum, then constant (Loc's order compares the constant signed).
  size_t I = 0;
  while (I < Bytes.size()) {
    const Loc &L = Bytes[I].first;
    auto Next = [&](size_t J) {
      return J < Bytes.size() && Bytes[J].first.Addr.Sum == L.Addr.Sum &&
             int64_t(Bytes[J].first.Addr.Const) ==
                 int64_t(L.Addr.Const) + int64_t(J - I);
    };
    int64_t C = int64_t(L.Addr.Const);
    Task T;
    size_t End;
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
    else if (V.Regs.size() == 1 && V.Mems.empty())
      T.SrcReg = int(V.Regs[0]);
    else
      T.Val = std::move(V); // not encoded yet
    T.Out = {Span::M, L.Addr.Sum, C, C + int64_t(End - I)};
    Tasks.push_back(std::move(T));
    I = End;
  }
}

// What T reads at the form's entry.
std::vector<Span> FormSerializer::reads(const Task &T) const {
  std::vector<Span> R;
  for (unsigned N : T.Val.Regs)
    R.push_back(Span::x(N));
  for (const Span &M : T.Val.Mems)
    R.push_back(M);
  if (T.SrcReg >= 0)
    R.push_back(Span::x(unsigned(T.SrcReg)));
  return R;
}

// The tasks in an order where each reads its locations before they are
// overwritten; false on a cycle.
bool FormSerializer::order(std::vector<int> &Order) {
  std::vector<bool> Done(Tasks.size(), false);
  auto Waits = [&](size_t B) {
    for (size_t A = 0; A < Tasks.size(); ++A)
      if (A != B && !Done[A])
        for (const Span &S : reads(Tasks[A]))
          if (mayOverlap(S, Tasks[B].Out))
            return true;
    return false;
  };
  while (Order.size() < Tasks.size()) {
    int Pick = -1;
    for (size_t B = 0; B < Tasks.size() && Pick < 0; ++B)
      if (!Done[B] && !Waits(B))
        Pick = int(B);
    if (Pick < 0)
      return false;
    Done[Pick] = true;
    Order.push_back(Pick);
  }
  return true;
}

void FormSerializer::put(uint32_t W, const Exts &E) {
  R.Words.push_back(W);
  R.Words.insert(R.Words.end(), E.W.begin(), E.W.end());
}

// The base and offset field of address A; false if they can't be encoded.
// The base is a send, else nothing (the address is its offset).
bool FormSerializer::address(Term A, unsigned &Base, int32_t &Off, Exts &E) {
  // A symbol's value code, or NoneCode.
  auto CodeOf = [](StringRef Name) -> unsigned {
    unsigned I;
    if (Name.consume_front("S") && !Name.getAsInteger(10, I) &&
        I < hbng::MaxBlockSends)
      return I;
    return word::NoneCode;
  };
  std::string Why;
  SmallVector<unsigned, 2> Plain;
  for (const TermPart &P : Pool.parts(A)) {
    unsigned Code =
        P.K == TermPart::Symbol ? CodeOf(P.Name) : unsigned(word::NoneCode);
    if (Code == word::NoneCode || P.Coeff != 1) {
      Why = "unsupported";
      break;
    }
    Plain.push_back(Code);
  }
  int64_t C = int64_t(A.Const);
  if (Why.empty() && Plain.size() > 1)
    Why = "two bases";
  if (Why.empty() && !isIntN(word::OffBits, C))
    Why = "offset";
  if (!Why.empty()) {
    Transfer Part;
    Part.Deps.emplace(Loc::mem(A), Dep());
    unencodable("address(" + Why + ")", Part);
    return false;
  }
  Base = Plain.empty() ? unsigned(word::NoneCode) : Plain[0];
  Off = int32_t(C);
  return true;
}

// A memory word of kind K for the bytes of M, with register field R.
void FormSerializer::emitMem(word::Kind K, uint32_t R, bool Acc,
                             const Span &M) {
  unsigned Base, N = M.size();
  int32_t Off;
  Exts E;
  if (!address(base(M), Base, Off, E))
    return;
  unsigned Size = word::SizeLength;
  if (isPowerOf2_32(N) && Log2_32(N) <= word::MaxLogSize)
    Size = Log2_32(N);
  else
    E.W.push_back(word::ext(word::ExtLength, N));
  put(word::mem(K, R, Acc, Base, Size, Off), E);
}

// An X register's field; 31 is SP's tag.
uint32_t FormSerializer::xreg(unsigned N) {
  if (N == 31)
    return word::field(word::SPTagReg, true);
  return word::field(N, false);
}

// D <- T's value: register words two sources at a time (D itself first when
// it is one, read at the entry), then loads ORed in.
void FormSerializer::emitOr(uint32_t D, const Task &T) {
  SmallVector<uint32_t, 4> Xs;
  for (unsigned N : T.Val.Regs)
    Xs.push_back(xreg(N));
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
  if (!Written)
    put(word::reg(D, ZeroField, ZeroField));
}

void FormSerializer::emitStore(const Task &T) {
  uint32_t Src = T.SrcReg >= 0 ? xreg(unsigned(T.SrcReg)) : ZeroField;
  emitMem(word::KindStore, Src, T.Acc, T.Out);
}

void FormSerializer::emit(int I) {
  const Task &T = Tasks[I];
  switch (T.K) {
  case Task::XDst:
    emitOr(xreg(T.Out.Id), T);
    break;
  case Task::Store:
    emitStore(T);
    break;
  }
}

Serialized FormSerializer::run(const Transfer &T) {
  if (T.isOpaque()) {
    put(word::control(T.Opaque == Transfer::Svc ? word::OpSvc
                                                : word::OpAlarm));
    return std::move(R);
  }
  bool Supported = !T.SP && !T.FP;
  for (const auto &[L, D] : T.Deps)
    Supported &= L.K != Loc::VByte && none_of(D.Srcs, [](const Loc &S) {
                   return S.K == Loc::VByte;
                 });
  if (!Supported) {
    unencodable("unsupported", T);
    return std::move(R);
  }
  for (const auto &[L, D] : T.Deps)
    if (L.K == Loc::Reg) {
      Task X;
      X.K = Task::XDst;
      X.Out = Span::x(L.N);
      X.Val = valueOf(D.Srcs);
      Tasks.push_back(std::move(X));
    }
  memoryWrites(T.Deps);
  for (const Task &K : Tasks)
    if (K.K == Task::Store && !K.Val.empty()) {
      unencodable("unsupported", T);
      return std::move(R);
    }
  std::vector<int> Order;
  if (!order(Order)) {
    unencodable("order", T);
    return std::move(R);
  }
  for (int I : Order)
    emit(I);
  if (!R.ok())
    R.Words.clear();
  return std::move(R);
}

//===----------------------------------------------------------------------===//
// Running the words

// The words' meaning: each location's tag as the entry locations it is the
// union of.
class Runner {
  TermPool &Pool;
  ArrayRef<uint32_t> Words;
  std::array<LocSet, 32> X; // 31: SP's tag
  std::map<Loc, LocSet> Mem;
  std::string Err;
  LocSet Empty;

public:
  Runner(TermPool &Pool, const Serialized &S) : Pool(Pool), Words(S.Words) {
    for (unsigned N = 0; N < 32; ++N)
      X[N] = {Loc::x(N)};
  }
  void run();
  std::string compare(const Transfer &Form);

private:
  // A word's extension words.
  struct Ext {
    std::optional<uint32_t> Length;
  };
  bool fail(const Twine &Why) {
    if (Err.empty())
      Err = Why.str();
    return false;
  }
  LocSet *xf(uint32_t F, bool Write);
  LocSet memAt(Term A) {
    auto It = Mem.find(Loc::mem(A));
    return It != Mem.end() ? It->second : LocSet{Loc::mem(A)};
  }
  bool exts(size_t &I, unsigned Allowed, Ext &E);
  bool code(unsigned C, Term &A);
  bool address(uint32_t W, const Ext &E, Term &A);
  bool memory(uint32_t W, const Ext &E);
  bool step(size_t &I);
};

LocSet *Runner::xf(uint32_t F, bool Write) {
  unsigned N = F >> 1;
  if (F & 1) {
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
    if (Seen >> K & 1)
      return fail("two extension words " + Twine(K));
    Seen |= 1u << K;
    switch (K) {
    case word::ExtLength:
      E.Length = P;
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
  else
    return fail("value code " + Twine(C));
  return true;
}

// The address of a memory word: base and offset.
bool Runner::address(uint32_t W, const Ext &E, Term &A) {
  unsigned Base = word::memBase(W);
  A = TermPool::constant(0);
  if (Base != word::NoneCode && !code(Base, A))
    return false;
  A = Pool.plus(A, word::memOff(W));
  return true;
}

// An X load or store.
bool Runner::memory(uint32_t W, const Ext &E) {
  unsigned K = word::kindOf(W);
  bool IsLoad = K == word::KindLoad;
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
  } else if (Size > word::MaxLogSize) {
    return fail("bad size " + Twine(Size));
  } else {
    N = 1u << Size;
  }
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

// Runs the word at I and its extension words.
bool Runner::step(size_t &I) {
  uint32_t W = Words[I++];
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
    return exts(I, 1u << word::ExtLength, E) && memory(W, E);
  case word::KindOther:
    if (word::isControl(W))
      return fail("a control word among a form's words");
    [[fallthrough]];
  default:
    return fail("a word of kind " + Twine(word::kindOf(W)));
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
  for (unsigned N = 0; N < 32; ++N)
    Check(Loc::x(N), X[N]);
  for (const auto &[L, D] : Form.Deps)
    if (L.K == Loc::Mem)
      Check(L, memAt(L.Addr));
  for (const auto &[L, S] : Mem)
    Check(L, S);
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
