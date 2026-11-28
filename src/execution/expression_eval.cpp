#include "minicol/execution/expression_eval.hpp"

#include <algorithm>
#include <cstring>
#include <functional>

#include "minicol/common/error.hpp"

namespace minicol {

namespace {

// One side of a comparison: either a column of the chunk or a constant.
struct Operand {
  const ColumnVector* col = nullptr;
  Value constant;
  bool is_null_constant() const { return !col && is_null(constant); }
  DataType type() const { return col ? col->type() : value_type(constant); }
};

Operand make_operand(const Expr& e, const DataChunk& chunk) {
  Operand o;
  if (e.kind == ExprKind::Column)
    o.col = &chunk.column(static_cast<size_t>(e.column));
  else
    o.constant = e.literal;
  return o;
}

// Getters turn "row i of this operand" into a value; the compiler inlines them into the loop,
// so each (type, column/constant) combination becomes a tight specialised loop.
template <class T>
struct ColGet {
  const T* p;
  const T& operator()(size_t i) const { return p[i]; }
};
template <class T>
struct ConstGet {
  T v;
  const T& operator()(size_t) const { return v; }
};

template <class F>
void with_int(const Operand& o, F&& f) {
  if (o.col)
    f(ColGet<int64_t>{o.col->int64_data().data()});
  else
    f(ConstGet<int64_t>{std::get<int64_t>(o.constant)});
}
template <class F>
void with_dbl(const Operand& o, F&& f) {
  if (o.col) {
    f(ColGet<double>{o.col->float64_data().data()});
  } else if (std::holds_alternative<double>(o.constant)) {
    f(ConstGet<double>{std::get<double>(o.constant)});
  } else {  // small int constant, exactly representable
    f(ConstGet<double>{static_cast<double>(std::get<int64_t>(o.constant))});
  }
}
template <class F>
void with_bool(const Operand& o, F&& f) {
  if (o.col)
    f(ColGet<uint8_t>{o.col->bool_data().data()});
  else
    f(ConstGet<uint8_t>{static_cast<uint8_t>(std::get<bool>(o.constant))});
}
template <class F>
void with_str(const Operand& o, F&& f) {
  if (o.col)
    f(ColGet<std::string>{o.col->string_data().data()});
  else
    f(ConstGet<std::string>{std::get<std::string>(o.constant)});
}

template <class F>
void dispatch_op(CmpOp op, F&& f) {
  switch (op) {
    case CmpOp::Eq:
      f(std::equal_to<>{});
      break;
    case CmpOp::Ne:
      f(std::not_equal_to<>{});
      break;
    case CmpOp::Lt:
      f(std::less<>{});
      break;
    case CmpOp::Le:
      f(std::less_equal<>{});
      break;
    case CmpOp::Gt:
      f(std::greater<>{});
      break;
    case CmpOp::Ge:
      f(std::greater_equal<>{});
      break;
  }
}

template <class GA, class GB, class Cmp>
void run_loop(size_t n, const Operand& a, const Operand& b, GA ga, GB gb, Cmp cmp, uint8_t* out) {
  const ValidityBitmap* va =
      (a.col && a.col->validity().has_nulls()) ? &a.col->validity() : nullptr;
  const ValidityBitmap* vb =
      (b.col && b.col->validity().has_nulls()) ? &b.col->validity() : nullptr;
  if (!va && !vb) {
    for (size_t i = 0; i < n; ++i) out[i] = cmp(ga(i), gb(i)) ? kTriTrue : kTriFalse;
    return;
  }
  for (size_t i = 0; i < n; ++i) {
    if ((va && !va->get_unchecked(i)) || (vb && !vb->get_unchecked(i))) {
      out[i] = kTriUnknown;
    } else {
      out[i] = cmp(ga(i), gb(i)) ? kTriTrue : kTriFalse;
    }
  }
}

// int64 vs double, exactly (no rounding of large integers). Fast path when the integer is
// exactly representable as a double.
inline int cmp_int_double_fast(int64_t a, double b) {
  constexpr int64_t kExact = int64_t{1} << 53;
  if (a >= -kExact && a <= kExact) {
    const double ad = static_cast<double>(a);
    return ad < b ? -1 : (ad > b ? 1 : 0);
  }
  return compare_int_double(a, b);
}

bool small_int_constant(const Operand& o) {
  constexpr int64_t kExact = int64_t{1} << 53;
  if (o.col || !std::holds_alternative<int64_t>(o.constant)) return false;
  const int64_t v = std::get<int64_t>(o.constant);
  return v >= -kExact && v <= kExact;
}

void eval_compare(const Expr& e, const DataChunk& chunk, uint8_t* out) {
  const size_t n = chunk.size();
  const Operand a = make_operand(*e.children[0], chunk);
  const Operand b = make_operand(*e.children[1], chunk);

  if (a.is_null_constant() || b.is_null_constant()) {
    std::fill(out, out + n, kTriUnknown);
    return;
  }
  if (!a.col && !b.col) {  // constant vs constant: decide once
    const int c = compare_values(a.constant, b.constant);
    bool r = false;
    dispatch_op(e.cmp, [&](auto cmp) { r = cmp(c, 0); });
    std::fill(out, out + n, r ? kTriTrue : kTriFalse);
    return;
  }

  const DataType ta = a.type();
  const DataType tb = b.type();
  const CmpOp op = e.cmp;

  if (ta == DataType::STRING) {
    with_str(a, [&](auto ga) {
      with_str(b, [&](auto gb) {
        dispatch_op(op, [&](auto cmp) {
          run_loop(
              n, a, b, ga, gb,
              [&](const std::string& x, const std::string& y) { return cmp(x.compare(y), 0); },
              out);
        });
      });
    });
  } else if (ta == DataType::BOOLEAN) {
    with_bool(a, [&](auto ga) {
      with_bool(b, [&](auto gb) {
        dispatch_op(op, [&](auto cmp) { run_loop(n, a, b, ga, gb, cmp, out); });
      });
    });
  } else if (ta == DataType::INT64 && tb == DataType::INT64) {
    with_int(a, [&](auto ga) {
      with_int(b, [&](auto gb) {
        dispatch_op(op, [&](auto cmp) { run_loop(n, a, b, ga, gb, cmp, out); });
      });
    });
  } else if ((ta == DataType::FLOAT64 && tb == DataType::FLOAT64) ||
             (ta == DataType::FLOAT64 && small_int_constant(b)) ||
             (tb == DataType::FLOAT64 && small_int_constant(a))) {
    with_dbl(a, [&](auto ga) {
      with_dbl(b, [&](auto gb) {
        dispatch_op(op, [&](auto cmp) { run_loop(n, a, b, ga, gb, cmp, out); });
      });
    });
  } else {
    // Mixed INT64 / FLOAT64 that cannot be reduced to a plain double comparison.
    const bool a_is_int = ta == DataType::INT64;
    const Operand& io = a_is_int ? a : b;
    const Operand& dop = a_is_int ? b : a;
    const CmpOp mop = a_is_int ? op : flip_cmp_op(op);  // normalise to (int) mop (double)
    with_int(io, [&](auto gi) {
      with_dbl(dop, [&](auto gd) {
        dispatch_op(mop, [&](auto cmp) {
          if (a_is_int) {
            run_loop(
                n, a, b, gi, gd,
                [&](int64_t x, double y) { return cmp(cmp_int_double_fast(x, y), 0); }, out);
          } else {
            // Operand order is (double, int): swap the getters back so out[i] aligns with rows.
            run_loop(
                n, a, b, gd, gi,
                [&](double y, int64_t x) { return cmp(cmp_int_double_fast(x, y), 0); }, out);
          }
        });
      });
    });
  }
}

void eval_into(const Expr& e, const DataChunk& chunk, uint8_t* out);

void eval_logical(const Expr& e, const DataChunk& chunk, uint8_t* out) {
  const size_t n = chunk.size();
  eval_into(*e.children[0], chunk, out);
  std::vector<uint8_t> rhs(n);
  eval_into(*e.children[1], chunk, rhs.data());
  if (e.kind == ExprKind::And) {
    for (size_t i = 0; i < n; ++i) {
      const uint8_t l = out[i];
      const uint8_t r = rhs[i];
      out[i] = (l == kTriFalse || r == kTriFalse)       ? kTriFalse
               : (l == kTriUnknown || r == kTriUnknown) ? kTriUnknown
                                                        : kTriTrue;
    }
  } else {
    for (size_t i = 0; i < n; ++i) {
      const uint8_t l = out[i];
      const uint8_t r = rhs[i];
      out[i] = (l == kTriTrue || r == kTriTrue)         ? kTriTrue
               : (l == kTriUnknown || r == kTriUnknown) ? kTriUnknown
                                                        : kTriFalse;
    }
  }
}

void eval_into(const Expr& e, const DataChunk& chunk, uint8_t* out) {
  const size_t n = chunk.size();
  switch (e.kind) {
    case ExprKind::Compare:
      eval_compare(e, chunk, out);
      return;
    case ExprKind::And:
    case ExprKind::Or:
      eval_logical(e, chunk, out);
      return;
    case ExprKind::Not:
      eval_into(*e.children[0], chunk, out);
      for (size_t i = 0; i < n; ++i) {
        if (out[i] != kTriUnknown) out[i] = out[i] == kTriTrue ? kTriFalse : kTriTrue;
      }
      return;
    case ExprKind::IsNull: {
      const Expr& c = *e.children[0];
      if (c.kind == ExprKind::Literal) {
        std::fill(out, out + n, (is_null(c.literal) != e.negated) ? kTriTrue : kTriFalse);
        return;
      }
      const ValidityBitmap& v = chunk.column(static_cast<size_t>(c.column)).validity();
      const uint8_t if_null = e.negated ? kTriFalse : kTriTrue;
      const uint8_t if_valid = e.negated ? kTriTrue : kTriFalse;
      if (!v.has_nulls()) {
        std::fill(out, out + n, if_valid);
      } else {
        for (size_t i = 0; i < n; ++i) out[i] = v.get_unchecked(i) ? if_valid : if_null;
      }
      return;
    }
    case ExprKind::Column: {  // BOOLEAN column used as a condition
      const ColumnVector& col = chunk.column(static_cast<size_t>(e.column));
      const auto data = col.bool_data();
      for (size_t i = 0; i < n; ++i) {
        out[i] = !col.validity().get_unchecked(i) ? kTriUnknown : (data[i] ? kTriTrue : kTriFalse);
      }
      return;
    }
    case ExprKind::Literal: {
      uint8_t r = kTriUnknown;
      if (!is_null(e.literal)) r = std::get<bool>(e.literal) ? kTriTrue : kTriFalse;
      std::fill(out, out + n, r);
      return;
    }
    case ExprKind::Aggregate:
      break;
  }
  throw ExecutionError("cannot evaluate expression '" + e.to_string() + "' as a predicate");
}

}  // namespace

void evaluate_predicate(const Expr& predicate, const DataChunk& chunk, std::vector<uint8_t>& out) {
  out.resize(chunk.size());
  eval_into(predicate, chunk, out.data());
}

void collect_true_rows(const std::vector<uint8_t>& tri, std::vector<uint32_t>& selection) {
  selection.clear();
  for (size_t i = 0; i < tri.size(); ++i) {
    if (tri[i] == kTriTrue) selection.push_back(static_cast<uint32_t>(i));
  }
}

// ---- row-at-a-time evaluation ---------------------------------------------------------------

namespace {
Value row_operand(const Expr& e, const Row& row) {
  return e.kind == ExprKind::Column ? row.at(static_cast<size_t>(e.column)) : e.literal;
}
}  // namespace

uint8_t evaluate_predicate_row(const Expr& e, const Row& row) {
  switch (e.kind) {
    case ExprKind::Compare: {
      const Value a = row_operand(*e.children[0], row);
      const Value b = row_operand(*e.children[1], row);
      if (is_null(a) || is_null(b)) return kTriUnknown;
      const int c = compare_values(a, b);
      bool r = false;
      dispatch_op(e.cmp, [&](auto cmp) { r = cmp(c, 0); });
      return r ? kTriTrue : kTriFalse;
    }
    case ExprKind::And: {
      const uint8_t l = evaluate_predicate_row(*e.children[0], row);
      if (l == kTriFalse) return kTriFalse;
      const uint8_t r = evaluate_predicate_row(*e.children[1], row);
      if (r == kTriFalse) return kTriFalse;
      return (l == kTriUnknown || r == kTriUnknown) ? kTriUnknown : kTriTrue;
    }
    case ExprKind::Or: {
      const uint8_t l = evaluate_predicate_row(*e.children[0], row);
      if (l == kTriTrue) return kTriTrue;
      const uint8_t r = evaluate_predicate_row(*e.children[1], row);
      if (r == kTriTrue) return kTriTrue;
      return (l == kTriUnknown || r == kTriUnknown) ? kTriUnknown : kTriFalse;
    }
    case ExprKind::Not: {
      const uint8_t c = evaluate_predicate_row(*e.children[0], row);
      return c == kTriUnknown ? kTriUnknown : (c == kTriTrue ? kTriFalse : kTriTrue);
    }
    case ExprKind::IsNull: {
      const bool null = is_null(row_operand(*e.children[0], row));
      return (null != e.negated) ? kTriTrue : kTriFalse;
    }
    case ExprKind::Column:
    case ExprKind::Literal: {
      const Value v = row_operand(e, row);
      if (is_null(v)) return kTriUnknown;
      return std::get<bool>(v) ? kTriTrue : kTriFalse;
    }
    case ExprKind::Aggregate:
      break;
  }
  throw ExecutionError("cannot evaluate expression '" + e.to_string() + "' as a predicate");
}

}  // namespace minicol
