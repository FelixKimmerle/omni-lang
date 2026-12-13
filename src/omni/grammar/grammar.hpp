// =============================================================================
// grammar/grammar.hpp — context-free grammars as data
// =============================================================================
//
// A context-free grammar (CFG) consists of
//   * terminals:    the token kinds, e.g.  "+"  NUMBER
//   * nonterminals: syntactic categories, e.g.  Expr  Statement
//   * rules (productions) of the form  A ::= X1 X2 ... Xn  (n may be 0)
//   * a start symbol.
//
// Here a grammar is plain data that is built at run time from the .lang
// file; nothing is generated or compiled. Each rule carries, besides the
// symbols, the information the later stages need:
//
//   * child names:   `left:Expr "+" right:Expr` names the children so that
//                    the semantic action can refer to them as $left, $right.
//   * a label:       `=> add` names the alternative; the semantics section
//                    attaches an action to that label.
//   * precedence and associativity (`%left 5`), used to pick one parse tree
//                    out of the many that an ambiguous expression grammar
//                    allows (see earley/parse_tree.cpp).
//
// EBNF shorthands. Writing lists with plain rules is tedious, so the grammar
// notation allows X*, X+ and X? on a single symbol. They are rewritten into
// helper nonterminals, named like the expression itself:
//
//     X*  ->  "X*" ::= ε | "X*" X        (zero or more)
//     X+  ->  "X+" ::= X | "X+" X        (one or more)
//     X?  ->  "X?" ::= ε | X             (zero or one)
//
// We use *left* recursion on purpose: Earley parsers handle left recursion
// in linear time, while right recursion costs quadratic time unless Leo's
// optimisation is used (see earley/chart.hpp). The parse-tree builder knows
// these helpers and flattens them into a single List node.
#pragma once

#include "grammar/symbol.hpp"
#include "support/source.hpp"

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace omni {

enum class SymbolKind { Terminal, Nonterminal };

/// For EBNF helper nonterminals: which shorthand they implement.
enum class ListKind { None, Star, Plus, Optional };

struct Symbol {
    std::string name;  // "Expr", "NUMBER", "\"+\"" (literals keep their quotes)
    SymbolKind kind = SymbolKind::Nonterminal;
    SourceLoc first_use;  // for error messages like "Expr is never defined"

    // --- nonterminals only ---
    std::vector<RuleId> rules;       // the alternatives, in order
    ListKind list_kind = ListKind::None;
    SymbolId list_element = -1;      // X for the helper X*, X+, X?
    SymbolId list_separator = -1;    // "," for the separated lists {X ","}* and {X ","}+

    // Can this nonterminal derive the empty string? Computed by finalize().
    bool nullable = false;
    // If nullable: a rule that proves it, i.e. one whose right-hand side
    // consists only of nullable symbols that were proven *earlier*. Following
    // these rules always terminates and yields an empty parse tree.
    RuleId epsilon_rule = -1;
};

enum class Assoc {
    None,      // `%prec N`: precedence only, equal levels may nest either way
    Left,      // `%left N`:  a - b - c  =  (a - b) - c
    Right,     // `%right N`: a ^ b ^ c  =  a ^ (b ^ c)
    NonAssoc,  // `%nonassoc N`: a < b < c is an error
};

struct Rule {
    RuleId id = -1;
    SymbolId lhs = -1;
    std::vector<SymbolId> rhs;
    std::vector<std::string> child_names;  // same length as rhs, "" if unnamed
    std::string label;                     // "" if unlabelled
    int precedence = -1;                   // -1: none. Higher binds tighter.
    Assoc assoc = Assoc::None;
    SourceLoc loc;
};

class Grammar {
public:
    /// Adds a terminal. Throws if the name is taken.
    SymbolId add_terminal(const std::string& name, SourceLoc loc);
    /// Returns the nonterminal with this name, creating it on first use.
    /// Throws if the name belongs to a terminal.
    SymbolId nonterminal(const std::string& name, SourceLoc loc);
    /// Returns the EBNF helper for X*, X+ or X? (created on first use). With a
    /// separator (Star and Plus only) it is the separated list {X sep}* or
    /// {X sep}+: elements with a separator between each two, like `a, b, c`.
    SymbolId list_of(SymbolId element, ListKind kind, SourceLoc loc, SymbolId separator = -1);

    RuleId add_rule(Rule rule);

    /// Must be called after all rules were added:
    ///   * checks that every nonterminal has at least one rule,
    ///   * adds the augmented start rule   <start> ::= start
    ///     (the parser is done when it has recognised exactly this rule),
    ///   * computes which nonterminals are nullable.
    void finalize(SymbolId start);

    std::optional<SymbolId> find(const std::string& name) const;
    const Symbol& symbol(SymbolId id) const { return symbols_[static_cast<std::size_t>(id)]; }
    const Rule& rule(RuleId id) const { return rules_[static_cast<std::size_t>(id)]; }
    bool is_terminal(SymbolId id) const { return symbol(id).kind == SymbolKind::Terminal; }
    const std::vector<Symbol>& symbols() const { return symbols_; }
    const std::vector<Rule>& rules() const { return rules_; }
    SymbolId start_symbol() const { return start_symbol_; }
    RuleId start_rule() const { return start_rule_; }

    /// "Expr → Expr • "+" Expr": a rule with a dot, the notation of Earley items.
    /// With dot = -1 the dot is left out.
    std::string rule_to_string(RuleId rule, int dot = -1) const;
    /// The whole grammar, one rule per line (for --dump-grammar).
    std::string to_string() const;

private:
    void compute_nullable();

    std::vector<Symbol> symbols_;
    std::vector<Rule> rules_;
    std::unordered_map<std::string, SymbolId> by_name_;
    SymbolId start_symbol_ = -1;
    RuleId start_rule_ = -1;
};

}  // namespace omni
