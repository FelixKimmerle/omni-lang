// =============================================================================
// core/core_ast.hpp — the Core IR, the one language every language lowers to
// =============================================================================
//
// The central design decision of omni: a language's semantics are NOT given
// as bytecode. Instead, each grammar rule says how to translate ("lower") its
// construct into a small, fixed language called Core:
//
//     source ──Earley──▶ parse tree ──semantic actions──▶ Core ──compiler──▶ bytecode ──▶ VM
//                         (per language)                  (written once, shared by all languages)
//
// This keeps the per-language part small and readable, while the hard parts
// (variable resolution, jumps, the virtual machine) exist exactly once.
//
// Core is a small dynamically typed language with C-like syntax:
//
//     statements:   var x = e;    x = e;    a[i] = e;    *p = e;    e;    return e;    break;
//                   if (e) { ... } else { ... }    while (e) { ... }    { ... }
//     expressions:  42   "text"   nil   true   false   x   a[i]   a.name
//                   f(e, ...)        a call of a builtin or of a function value
//                   fun (a, b) { ... }        a function (a closure)
//                   fun loose (a, b) { ... }  missing arguments are nil, extra ones ignored
//                   do { ... } in e           run statements, then yield e
//                   -e   !e   e + e   - * / %   == != < <= > >=   && ||
//                   &x   &a[i]     a pointer to a variable or an element
//                   *p             the value a pointer points to
//     values:       nil, booleans, 64-bit integers, strings, arrays, tables,
//                   functions, pointers
//     builtins:     print write putc getc array list push table keys len str
//                   type pow error manual free copy
//                   (see vm/bytecode.hpp)
//
// `fun` creates a closure: it can use the variables around it, even after
// the function that declared them has returned (vm/compiler.hpp explains
// how). `&&` and `||` return the operand that decided the result, as in Lua
// and JavaScript: `x || 5` is x unless x is false, nil or 0.
//
// POINTERS are for C-like languages. `&` applies to a variable or an element
// (a "place"), and `*p` reads or, as an assignment target, writes the place.
// `p[i]` on a pointer into an array is the element i places further. The
// representation is explained under POINTERS in vm/value.hpp.
//
// Inside the .lang file, Core code appears as *templates* with holes:
//
//     loop { while (tape[ptr] != 0) { $body } }
//     add  => $left + $right;
//
//   $child          splice in the translation of a named child of the rule;
//                   a list child expands to all its elements, as statements
//                   or as call arguments
//   @text(child)    the text of a token child, as a string constant
//   @string(child)  a string-literal token with its quotes and escapes removed
//   @int(child)     the text of a token child, as an integer constant
//   @var(child)     the variable named by a token child (see "hygiene" below);
//                   in a parameter list, a list of tokens gives one parameter each
//   @global(child)  like @var, but if no such variable is declared, it means
//                   the *global* variable of that name (Lua's rule)
//   @var("self")    @var and @global with a literal name, for user variables
//                   that do not come from a token (like Lua's `self`)
//   @local(child)   Python's rule, as an assignment target: inside a function,
//                   assigning to a name makes it a variable of that function
//                   (as if it were declared at the top of the function);
//                   at the top level it is a global. Reads use @global.
//   $params         as a `fun` parameter: a list child whose elements each
//                   translate into @var(...), one parameter per element
//
// Templates are parsed once when the .lang file is loaded (into the same
// node types as below, using the Splice and Intrinsic kinds). Lowering
// (semantics/lowering.cpp) then copies a template for every parse-tree node
// and fills in the holes, producing a Core program without holes.
//
// Hygiene: a template may use helper variables of its own (like `tape` and
// `ptr` in Brainfuck). If a user program also had a variable `tape`, they
// would clash. So variables that come from the *user's* program via
// @var(name) are renamed to "u:name". No template can write that name
// (':' is not allowed in identifiers), so the two can never collide.
#pragma once

#include "support/source.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace omni::core {

enum class BinaryOp { Add, Sub, Mul, Div, Mod, Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual, And, Or };
enum class UnaryOp { Negate, Not, AddressOf, Deref };
enum class Intrinsic { Text, String, Int, Var, Global, Local };

const char* to_string(BinaryOp op);
const char* to_string(UnaryOp op);
const char* to_string(Intrinsic intrinsic);

struct Expr;
struct Stmt;
using ExprPtr = std::unique_ptr<Expr>;
using StmtPtr = std::unique_ptr<Stmt>;
using StmtList = std::vector<StmtPtr>;

/// An expression node. One struct for all kinds keeps the code short; the
/// comment on every kind says which fields it uses.
struct Expr {
    enum class Kind {
        Nil,        // -
        Bool,       // int_value (0 or 1)
        Int,        // int_value
        String,     // name = the string's content
        Variable,   // name; global_fallback: an undeclared name means a global;
                    // declare_on_assign: @local (see assigned_locals)
        Binary,     // binary_op, operands[0], operands[1]
        Unary,      // unary_op, operands[0]; for AddressOf, a Variable or an Index
        Call,       // name = builtin function, operands = arguments
        Apply,      // operands[0] = the function value, operands[1..] = arguments
        Index,      // operands[0] = array or table, operands[1] = index or key
        Function,   // operands = parameters (Variables), body; int_value 1: `loose`
        Block,      // body, then operands[0] = the result:  do { body } in result
        Splice,     // template only: name = child of the rule
        Intrinsic,  // template only: intrinsic, name = child of the rule
    };
    Kind kind = Kind::Int;
    SourceLoc loc;
    std::int64_t int_value = 0;
    std::string name;
    bool global_fallback = false;
    bool declare_on_assign = false;
    BinaryOp binary_op = BinaryOp::Add;
    UnaryOp unary_op = UnaryOp::Negate;
    Intrinsic intrinsic = Intrinsic::Text;
    std::vector<ExprPtr> operands;
    StmtList body;
};

/// A statement node.
struct Stmt {
    enum class Kind {
        VarDecl,   // target (a Variable, or @var in a template), value
        Assign,    // target (a Variable, an Index or a Deref), value
        ExprStmt,  // value
        If,        // value = condition, body, else_body (may be empty)
        While,     // value = condition, body
        Block,     // body; opens a new scope for `var`
        Return,    // value (nullptr: return nil); only inside `fun`
        Break,     // leaves the innermost while loop
        Splice,    // template only: name = child of the rule
    };
    Kind kind = Kind::ExprStmt;
    SourceLoc loc;
    ExprPtr target;
    ExprPtr value;
    StmtList body;
    StmtList else_body;
    std::string name;
};

/// A whole Core program: just a list of statements, run from top to bottom.
struct Program {
    StmtList body;
};

// -- convenience constructors ------------------------------------------------
ExprPtr make_int(std::int64_t value, SourceLoc loc);
ExprPtr make_string(std::string value, SourceLoc loc);
ExprPtr make_variable(std::string name, SourceLoc loc);
ExprPtr make_expr(Expr::Kind kind, SourceLoc loc);
ExprPtr make_binary(BinaryOp op, ExprPtr left, ExprPtr right, SourceLoc loc);
ExprPtr make_unary(UnaryOp op, ExprPtr operand, SourceLoc loc);
StmtPtr make_stmt(Stmt::Kind kind, SourceLoc loc);

/// The @local variables assigned somewhere in a function body (not inside
/// nested functions), each name once, in order of first assignment. The
/// compiler declares them at the start of the function.
std::vector<const Expr*> assigned_locals(const StmtList& body);

// -- printing (for --dump-core and for reading templates in error messages) --
std::string format_expr(const Expr& expr);
std::string format_statements(const StmtList& statements, int indent = 0);

}  // namespace omni::core
