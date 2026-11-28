#pragma once

#include <string_view>

#include "minicol/parser/ast.hpp"

namespace minicol {

/// Recursive-descent parser for:
///
///   [EXPLAIN [ANALYZE]]
///   SELECT item [, item]* FROM table
///     [WHERE expr] [GROUP BY col [, col]*] [ORDER BY (col | aggregate) [ASC|DESC]] [LIMIT n] [;]
///
///   item  := * | (col | aggregate | literal) [[AS] alias]
///   expr  := or-expr;  or := and (OR and)*;  and := not (AND not)*;  not := NOT not | predicate
///   predicate := primary [(= | != | <> | < | <= | > | >=) primary | IS [NOT] NULL]
///   primary   := number | 'string' | TRUE | FALSE | NULL | col | aggregate | ( expr )
///   aggregate := COUNT(*) | COUNT|SUM|AVG|MIN|MAX ( col )
///
/// Throws ParseError (with a character position) on anything else. Semantic checks (unknown
/// columns, types, GROUP BY rules) are the binder's job.
SelectStatement parse_sql(std::string_view sql);

/// Formats a ParseError as the offending line plus a caret, for the CLI.
std::string format_parse_error(std::string_view sql, const std::string& message, size_t position);

}  // namespace minicol
