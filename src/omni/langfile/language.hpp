// =============================================================================
// langfile/language.hpp — a language definition loaded from a .lang file
// =============================================================================
//
// A .lang file has this shape (see README.md for the full reference):
//
//     language tiny;                      // a name, used in messages
//
//     tokens {                            // optional: named token rules
//         skip SPACE = /[ \t\r\n]+/;      // `skip` = match and discard
//         NUMBER     = /[0-9]+/;
//     }
//
//     grammar {                           // required: the context-free grammar
//         Expr ::= left:Expr "+" right:Expr   => add   %left 5
//                | value:NUMBER               => number;
//     }                                   // the first rule's left side is the start symbol
//
//     typing {                            // optional: static types (typing/typing_rules.hpp)
//         add    : $left = int, $right = int, $$ = int;
//         number : $$ = int;
//     }
//
//     semantics {                         // optional: one action per label
//         add    => $left + $right;       // an expression action
//         number => @int(value);
//     }
//
//     %%                                  // optional: everything after this line
//     1 + 2 + 3                           // is a program in the language
//
// Without a semantics section the language can only be parsed (useful for
// experimenting with grammars, e.g. the examples from Earley's thesis).
#pragma once

#include "core/core_ast.hpp"
#include "earley/lr0.hpp"
#include "grammar/grammar.hpp"
#include "lexer/lexer.hpp"
#include "typing/typing_rules.hpp"

#include <memory>
#include <string>
#include <unordered_map>

namespace omni {

/// What a labelled grammar alternative translates into.
struct SemanticAction {
    enum class Kind {
        Expression,  // `label => expr;`        the construct produces a value
        Statements,  // `label { stmt ... }`    the construct is executed for effect
    };
    Kind kind = Kind::Expression;
    core::ExprPtr expression;     // Kind::Expression
    core::StmtList statements;    // Kind::Statements
    SourceLoc loc;
};

struct Language {
    std::string name;
    std::shared_ptr<const SourceFile> file;  // keeps all SourceLocs into the .lang file valid
    Grammar grammar;
    Lexer lexer;
    bool has_semantics = false;
    std::unordered_map<RuleId, SemanticAction> actions;
    bool has_typing = false;
    std::unordered_map<RuleId, TypingAction> typing;  // clauses per labelled rule
    /// The program after a `%%` line, or nullptr if there is none.
    std::shared_ptr<const SourceFile> embedded_program;
    /// The grammar's LR(0) automaton for the LRE recognizer. It is built
    /// lazily and shared by all parses, so later parses reuse the states that
    /// earlier ones computed. (Not thread-safe: parse with one thread at a time.)
    std::shared_ptr<Lr0Automaton> automaton;
};

/// Parses and checks a language definition. Throws `Error` on any problem.
std::unique_ptr<Language> load_language(std::shared_ptr<const SourceFile> file);
std::unique_ptr<Language> load_language_file(const std::string& path);

}  // namespace omni
