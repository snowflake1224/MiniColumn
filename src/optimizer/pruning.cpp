#include "minicol/common/types.hpp"
#include "minicol/optimizer/optimizer.hpp"

namespace minicol {

namespace {

// Can a comparison `column <op> literal` be TRUE for any row of a chunk with these statistics?
// Returns true when it provably cannot.
bool comparison_cannot_hold(CmpOp op, const ColumnChunkMeta& meta, uint64_t rows,
                            const Value& lit) {
  // Comparing with NULL is UNKNOWN for every row; WHERE keeps only TRUE.
  if (is_null(lit)) return true;
  // Every value NULL -> every comparison is UNKNOWN.
  if (meta.null_count >= rows) return true;
  // No statistics (NaN present, long strings, ...) -> nothing can be proven.
  if (!meta.has_stats) return false;
  const int cmin = compare_values(meta.min, lit);  // sign of (min - lit)
  const int cmax = compare_values(meta.max, lit);  // sign of (max - lit)
  switch (op) {
    case CmpOp::Gt:
      return cmax <= 0;  // max <= lit  =>  no value > lit
    case CmpOp::Ge:
      return cmax < 0;
    case CmpOp::Lt:
      return cmin >= 0;  // min >= lit  =>  no value < lit
    case CmpOp::Le:
      return cmin > 0;
    case CmpOp::Eq:
      return cmin > 0 || cmax < 0;  // lit outside [min, max]
    case CmpOp::Ne:
      return cmin == 0 && cmax == 0;  // every non-NULL value equals lit
  }
  return false;
}

// True if the expression is FALSE or UNKNOWN for every row of the row group.
bool cannot_be_true(const Expr& e, const std::vector<size_t>& cols, const RowGroupMeta& rg) {
  switch (e.kind) {
    case ExprKind::And:
      // AND is TRUE only if both sides are; one impossible side is enough.
      return cannot_be_true(*e.children[0], cols, rg) || cannot_be_true(*e.children[1], cols, rg);
    case ExprKind::Or:
      // OR can be TRUE if either side can; both must be impossible.
      return cannot_be_true(*e.children[0], cols, rg) && cannot_be_true(*e.children[1], cols, rg);
    case ExprKind::Compare: {
      const Expr* l = e.children[0].get();
      const Expr* r = e.children[1].get();
      CmpOp op = e.cmp;
      if (l->kind == ExprKind::Literal && r->kind == ExprKind::Column) {
        std::swap(l, r);
        op = flip_cmp_op(op);
      }
      if (l->kind == ExprKind::Literal && is_null(l->literal)) return true;
      if (r->kind == ExprKind::Literal && is_null(r->literal) && l->kind == ExprKind::Column)
        return true;
      if (l->kind != ExprKind::Column || r->kind != ExprKind::Literal) return false;
      const ColumnChunkMeta& meta = rg.columns.at(cols.at(static_cast<size_t>(l->column)));
      return comparison_cannot_hold(op, meta, rg.row_count, r->literal);
    }
    case ExprKind::IsNull: {
      const Expr& c = *e.children[0];
      if (c.kind != ExprKind::Column) return false;
      const ColumnChunkMeta& meta = rg.columns.at(cols.at(static_cast<size_t>(c.column)));
      return e.negated ? meta.null_count >= rg.row_count : meta.null_count == 0;
    }
    case ExprKind::Column: {  // a bare BOOLEAN column used as a condition
      const ColumnChunkMeta& meta = rg.columns.at(cols.at(static_cast<size_t>(e.column)));
      if (meta.null_count >= rg.row_count) return true;
      return meta.has_stats && std::holds_alternative<bool>(meta.max) && !std::get<bool>(meta.max);
    }
    default:
      // NOT and literals: not analysed (NOT would need negated range reasoning).
      return false;
  }
}

}  // namespace

bool can_skip_row_group(const Expr& predicate, const std::vector<size_t>& scan_columns,
                        const RowGroupMeta& rg) {
  return cannot_be_true(predicate, scan_columns, rg);
}

}  // namespace minicol
