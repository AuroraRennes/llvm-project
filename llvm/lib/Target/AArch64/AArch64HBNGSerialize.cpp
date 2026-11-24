//===-- AArch64HBNGSerialize.cpp - HBNG annotation words ------------------===//
//
// A form's transfer as the coprocessor's 32-bit words.
//
// A form reads every location at its entry; the words run in order. Each
// written location becomes a task (an OR into an X register), ordered so
// that a location is read before a task overwrites it.
//
//===----------------------------------------------------------------------===//

#include "AArch64HBNGSerialize.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/Debug.h"
#include "llvm/Support/HBNGFormat.h"
#include "llvm/Support/raw_ostream.h"
#include <algorithm>
#include <tuple>

using namespace llvm;
using namespace llvm::hbng;

#define DEBUG_TYPE "hbng-serialize"

namespace {

// Locations: an X register (31: SP's tag).
struct Span {
  enum Space : uint8_t { X } S = X;
  unsigned Id = 0;
  int64_t Lo = 0, Hi = 1;

  static Span x(unsigned N) { return {X, N, 0, 1}; }
  auto key() const { return std::make_tuple(S, Id, Lo, Hi); }
  bool operator<(const Span &O) const { return key() < O.key(); }
  bool operator==(const Span &O) const { return key() == O.key(); }
};

// Whether a write of W may change what a read of R saw.
bool mayOverlap(const Span &R, const Span &W) {
  if (R.S != W.S)
    return false;
  return R.Id == W.Id && R.Lo < W.Hi && W.Lo < R.Hi;
}

// What an OR into a register reads at the form's entry: X registers.
struct Value {
  std::vector<unsigned> Regs;
  bool empty() const { return Regs.empty(); }
};

struct Task {
  enum Kind : uint8_t {
    XDst, // Xd <- Val
  } K;
  Span Out;
  Value Val;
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

  bool order(std::vector<int> &Order);
  std::vector<Span> reads(const Task &T) const;

  // Encoding.
  void put(uint32_t W);
  uint32_t xreg(unsigned N);
  void emitOr(uint32_t D, const Task &T);
  void emit(int I);
};

// What T reads at the form's entry.
std::vector<Span> FormSerializer::reads(const Task &T) const {
  std::vector<Span> R;
  for (unsigned N : T.Val.Regs)
    R.push_back(Span::x(N));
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

void FormSerializer::put(uint32_t W) { R.Words.push_back(W); }

// An X register's field; 31 is SP's tag.
uint32_t FormSerializer::xreg(unsigned N) {
  if (N == 31)
    return word::field(word::SPTagReg, true);
  return word::field(N, false);
}

// D <- T's value: register words two sources at a time (D itself first when
// it is one, read at the entry).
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
  if (!Written)
    put(word::reg(D, ZeroField, ZeroField));
}

void FormSerializer::emit(int I) {
  const Task &T = Tasks[I];
  switch (T.K) {
  case Task::XDst:
    emitOr(xreg(T.Out.Id), T);
    break;
  }
}

Serialized FormSerializer::run(const Transfer &T) {
  if (T.isOpaque()) {
    put(word::control(T.Opaque == Transfer::Svc ? word::OpSvc
                                                : word::OpAlarm));
    return std::move(R);
  }
  bool Regs = !T.SP && !T.FP;
  for (const auto &[L, D] : T.Deps)
    Regs &= L.K == Loc::Reg &&
            all_of(D.Srcs, [](const Loc &S) { return S.K == Loc::Reg; });
  if (!Regs) {
    unencodable("unsupported", T);
    return std::move(R);
  }
  for (const auto &[L, D] : T.Deps) {
    Task X;
    X.K = Task::XDst;
    X.Out = Span::x(L.N);
    for (const Loc &S : D.Srcs)
      X.Val.Regs.push_back(S.N);
    std::sort(X.Val.Regs.begin(), X.Val.Regs.end());
    Tasks.push_back(std::move(X));
  }
  std::vector<int> Order;
  if (!order(Order)) {
    unencodable("order", T);
    return std::move(R);
  }
  for (int I : Order)
    emit(I);
  return std::move(R);
}

} // namespace

Serialized llvm::hbng::serialize(const TermPool &Pool, const Transfer &Form) {
  return FormSerializer(Pool).run(Form);
}
