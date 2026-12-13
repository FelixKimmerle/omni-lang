// =============================================================================
// grammar/symbol.hpp — the id types shared by lexer, grammar and parser
// =============================================================================
#pragma once

namespace omni {

/// Index of a symbol (terminal or nonterminal) in `Grammar::symbols()`.
using SymbolId = int;
/// Index of a production rule in `Grammar::rules()`.
using RuleId = int;

}  // namespace omni
