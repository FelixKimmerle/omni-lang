// =============================================================================
// semantics/lowering.hpp — from parse tree to Core, by filling in templates
// =============================================================================
//
// Lowering walks the parse tree top-down. For every Rule node it looks up
// the semantic action of the node's label and *instantiates* its template:
// the template is copied, and every hole is replaced:
//
//     $child          ->  the lowering of that child (recursively)
//     @int(child)     ->  an integer constant from the token's text
//     @text(child)    ->  a string constant with the token's text
//     @string(child)  ->  a string constant from a "quoted literal" token
//     @var(child)     ->  the variable "u:<token text>" (see core_ast.hpp)
//     @global(child)  ->  the same, but a global if it is not declared
//
// Whether a child is lowered as an *expression* or as *statements* depends
// on where its $hole stands in the template:
//
//                    | child has an expression action | statement action  | List node
//   -----------------+--------------------------------+-------------------+-----------------------
//   expression hole  | the expression                 | error             | (rejected at load)
//   call argument    | the expression                 | error             | one argument per element
//   statement hole   | an expression statement        | the statements    | each element in turn
//
// In a `fun` parameter list, @var(child) with a list of tokens gives one
// parameter per token.
//
// Unlabelled alternatives with a single nonterminal (like `"(" e:Expr ")"`
// or `Statement ::= Block`) are *transparent*: lowering just continues with
// that child. This is the "pass-through" rule checked in load_language.cpp.
//
// Every Core node created here gets the location of the parse-tree node it
// came from, so later errors (compile time or run time) point at the
// user's program, not at the template.
#pragma once

#include "core/core_ast.hpp"
#include "earley/parse_tree.hpp"
#include "langfile/language.hpp"

namespace omni {

core::Program lower(const Language& language, const ParseTree& tree);

}  // namespace omni
