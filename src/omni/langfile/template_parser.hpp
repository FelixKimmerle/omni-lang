// =============================================================================
// langfile/template_parser.hpp — parsing Core templates in the semantics section
// =============================================================================
//
// A recursive-descent parser for the Core syntax described in
// core/core_ast.hpp, plus the template holes $child and @intrinsic(child).
//
//     statement  := 'var' target '=' expr ';'
//                 | 'if' '(' expr ')' block ['else' (block | if-statement)]
//                 | 'while' '(' expr ')' block
//                 | 'return' [expr] ';'   |   'break' ';'
//                 | block
//                 | '$' NAME [';']                    -- statement splice
//                 | '$' NAME '=' expr ';'              -- assignment to a splice
//                 | expr ['=' expr] ';'                -- assignment or call
//                                                         (expr may start with $x[...], $x.f, $x(...))
//     block      := '{' statement* '}'
//     target     := NAME | '@' 'var' '(' (NAME | STRING) ')'
//     param      := target | '$' NAME                  -- $list: one parameter per element
//
//     expr       := binary operators, by precedence (low to high):
//                   ||   &&   == !=   < <= > >=   + -   * / %
//     unary      := ('-' | '!') unary | postfix
//     postfix    := primary ( '[' expr ']' | '.' NAME | '(' args ')' )*
//     primary    := INTEGER | STRING | 'nil' | 'true' | 'false' | NAME | '(' expr ')'
//                 | 'fun' ['loose'] '(' [param (',' param)*] ')' block
//                 | 'do' block 'in' expr
//                 | '$' NAME | '@' NAME '(' (NAME | STRING) ')'
//
// `name(args)` calls the builtin `name` if there is one; otherwise it
// calls the function stored in the variable `name`.
//
// Binary operators are parsed with *precedence climbing*: `binary(level)`
// parses an operand and then keeps absorbing operators whose level is at
// least `level`; the right operand of an operator of level L is parsed with
// `binary(L + 1)`, which makes all operators left-associative.
#pragma once

#include "core/core_ast.hpp"
#include "langfile/meta_lexer.hpp"

namespace omni {

class TemplateParser {
public:
    explicit TemplateParser(MetaLexer& lexer) : lexer_(lexer) {}

    core::ExprPtr expression() { return binary(1); }
    core::StmtPtr statement();
    /// '{' statement* '}'
    core::StmtList block();

private:
    core::ExprPtr binary(int min_level);
    core::ExprPtr unary();
    core::ExprPtr postfix();
    /// The postfix operators after an already parsed `expr`.
    core::ExprPtr postfix_after(core::ExprPtr expr);
    core::ExprPtr primary();
    core::ExprPtr declaration_target();
    core::ExprPtr intrinsic(SourceLoc at);
    std::vector<core::ExprPtr> arguments();

    MetaLexer& lexer_;
};

}  // namespace omni
