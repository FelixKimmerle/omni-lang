// =============================================================================
// typing/checker.hpp — checking a parse tree against the typing section
// =============================================================================
//
// If a language has a `typing` section (typing/typing_rules.hpp), every
// program is type-checked after parsing and before lowering. A program with
// a type error is never run.
//
// THE WALK. The checker visits the parse tree once, depth first, left to
// right. That order matters for the environment: a declaration is visible
// to everything visited after it, which is exactly "declared before use",
// as in C. For each Rule node it does:
//
//     1. run the `before` clauses
//     2. if the node has `scope`: open a new scope
//     3. set the node's inherited attributes (^name := ...)
//     4. visit the children, left to right
//     5. remove the inherited attributes, close the scope
//     6. run the other clauses (unifications and declarations)
//
// Step 6 runs after the children, so `var_init : $init = $t, declare(name, $t)`
// declares the variable after its initialiser was checked: in `int x = x;`
// the right side cannot see the new x. A function, on the other hand, must
// be visible inside its own body (recursion), so it declares itself with
// `before`.
//
// TYPES OF NODES. Every Rule node gets a type variable when it is first
// needed. The clauses only add equations; nothing assigns a type directly.
// Unlabelled pass-through rules (`Exp ::= "(" Exp ")"`) give their node the
// type of their one nonterminal child. Labelled alternatives without typing
// clauses add no equations at all.
//
// ERRORS. The first equation that cannot be solved stops the check with a
// message "type mismatch: found X, expected Y". In a clause `a = b`, `a` is
// what was found and `b` what was expected, and the error points at `a`'s
// node when `a` is a child, otherwise at the node itself.
#pragma once

#include "earley/parse_tree.hpp"
#include "langfile/language.hpp"
#include "typing/types.hpp"

#include <string>
#include <unordered_map>

namespace omni {

/// The result of a successful check: the type of every Rule node.
struct TypeInfo {
    TypeStore store;
    std::unordered_map<const ParseNode*, TypeId> node_types;

    /// The parse tree with each node's type (for --dump-types).
    std::string dump(const ParseTree& tree);
};

/// Checks `tree` against `language`'s typing section. Throws `Error` at the
/// first type error. Returns an empty TypeInfo if the language has no
/// typing section.
TypeInfo check_types(const Language& language, const ParseTree& tree);

}  // namespace omni
