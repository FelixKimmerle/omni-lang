// =============================================================================
// lexer/lexer.hpp — turning program text into tokens
// =============================================================================
//
// Why a separate lexer at all? Earley's algorithm could work directly on
// characters ("scannerless parsing"), but then every space and every letter
// of an identifier becomes an Earley set, which makes parsing many times
// slower and grammars harder to read. So, like nearly every compiler, we
// first cut the text into tokens:
//
//     "let x = 42;"   ->   "let"  NAME(x)  "="  NUMBER(42)  ";"
//
// The token rules come from two places in the .lang file:
//   * every string literal used in the grammar, e.g. "let" or "<=", and
//   * the named rules of the `tokens` section, e.g. NUMBER = /[0-9]+/;
//     Rules marked `skip` (whitespace, comments) are matched and thrown away.
//
// Conflicts are decided like in flex:
//   1. the longest match wins ("<=" beats "<", "letter" beats "let"), and
//   2. among equally long matches, the rule listed first wins. Literals are
//      listed before named rules, so the keyword "let" beats NAME.
//
// INDENTATION. Some languages (Python, Haskell, YAML) use the layout of the
// text as syntax: a block is a group of lines indented further than the
// line before it. A context-free grammar cannot count spaces, so, as in
// CPython's tokenizer, the lexer turns the layout into three tokens:
//
//     NEWLINE   the end of a logical line
//     INDENT    a line is indented further than the previous one
//     DEDENT    a line returns to an outer indentation level (one DEDENT
//               per level it closes)
//
//     if x:                   "if" NAME ":" NEWLINE
//         y = 1               INDENT NAME "=" NUMBER NEWLINE
//         z = 2               NAME "=" NUMBER NEWLINE
//     print(y)                DEDENT NAME "(" NAME ")" NEWLINE
//
// After that, the grammar can treat INDENT and DEDENT like '{' and '}'. The
// .lang file switches this on with `@indentation(NEWLINE, INDENT, DEDENT);`
// in its tokens section (the names are free to choose). The lexer keeps a
// stack of the open indentation levels, starting with column 0. Blank
// lines and lines with only skipped text (comments) are ignored, and
// newlines inside (), [] and {} do not count, so a long call can span lines.
//
// MODES (flex calls them "start conditions"). Inside a string or a comment,
// different rules apply than in code: `if` is not a keyword in "if only",
// and in /* ... */ nothing is a token at all. So the rules are grouped into
// MODES. Only the rules of the current mode take part in the match. A rule
// can change the mode after it matched:
//
//     -> NAME        switch to mode NAME
//     -> push(NAME)  enter mode NAME, remembering the current one
//     -> pop         return to the mode that was current before the push
//
// The lexer keeps a STACK of modes, starting with `default`. The stack is
// what makes string interpolation work. In a Python f-string,
//
//     f"sum: {a + b} and {d["k"]}"
//
// the "{" enters the default mode again (code), and the matching "}" must
// return to the string, but only the "}" that closes *this* "{", not one
// of a dict literal inside it. With "{" -> push(default) and "}" -> pop in
// the default mode, every brace is paired with its partner, however deeply
// strings and code nest. A stack and a finite automaton together are a
// pushdown automaton: exactly the extra power interpolation needs.
//
// Every literal of the grammar is a token of the default mode. Each mode
// gets its own DFA (lexer/dfa.hpp), built lazily as before.
//
// HOOKS. Some tokens are not regular at all (Lua's [==[ ... ]==]). For
// those, a rule can name a C++ function instead of a regex: see hooks.hpp.
#pragma once

#include "grammar/symbol.hpp"
#include "lexer/dfa.hpp"
#include "lexer/hooks.hpp"
#include "lexer/regex.hpp"
#include "support/source.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace omni {

/// One token of the program.
struct Token {
    SymbolId kind;     // the terminal symbol of the grammar this token is
    std::string text;  // the exact characters, e.g. "42"
    SourceLoc loc;     // where it starts
};

/// One way to form a token.
struct TokenRule {
    std::string name;        // e.g. NUMBER, or "<=" for a literal
    std::string pattern;     // the regex, or the literal text
    bool is_literal = false; // match `pattern` exactly instead of as a regex
    bool skip = false;       // throw matches away (whitespace, comments)
    SymbolId terminal = -1;  // the grammar terminal produced (unused for skip rules)
    SourceLoc defined_at;    // where the pattern starts in the .lang file

    const LexerHook* hook = nullptr;          // match with this function instead (hooks.hpp)
    std::vector<std::string> hook_arguments;  // @nested("{-", "-}") -> {"{-", "-}"}

    // Modes (see MODES above).
    int mode = 0;  // the mode the rule belongs to; 0 is `default`
    enum class Action { None, Switch, Push, Pop };
    Action action = Action::None;  // what to do with the mode stack after a match
    int target_mode = -1;          // for Switch and Push
};

/// The terminals produced by the indentation hook (see INDENTATION above).
struct IndentationTokens {
    SymbolId newline = -1;
    SymbolId indent = -1;
    SymbolId dedent = -1;
};

class Lexer {
public:
    Lexer() = default;
    /// Compiles the rules of each mode into one automaton. The order of
    /// `rules` is the priority order. `modes` names the modes; mode 0 is the
    /// one lexing starts in. Throws `Error` (pointing into the .lang file)
    /// on a bad regex.
    explicit Lexer(std::vector<TokenRule> rules, std::vector<std::string> modes = {"default"});

    /// Turns on the indentation hook. Without it, newlines are ordinary
    /// characters that some (usually a skip) rule must match.
    void set_indentation(IndentationTokens tokens) { indentation_ = tokens; }

    /// Splits a whole program into tokens. Throws `Error` if some text
    /// matches no rule.
    std::vector<Token> tokenize(const SourceFile& file) const;

    const std::vector<TokenRule>& rules() const { return rules_; }

private:
    std::vector<Token> tokenize_with_indentation(const SourceFile& file) const;

    /// One match: the rule, how many bytes, and (from hooks only) the
    /// token's text. Otherwise the text is the matched bytes, copied only
    /// when a token is made (most matches are spaces, which are skipped).
    struct Lexeme {
        const TokenRule* rule;
        std::size_t length;
        std::optional<std::string> hook_text;
        std::string text(const std::string& source, std::size_t pos) const
        {
            return hook_text ? *hook_text : source.substr(pos, length);
        }
    };
    /// One mode: its automaton and its hook rules (by index into rules_).
    struct Mode {
        std::string name;
        LazyDfa dfa;
        std::vector<std::size_t> hooks;
    };
    /// The mode stack of one tokenize call, with where each mode was entered.
    struct ModeStack {
        std::vector<std::pair<int, std::size_t>> entries{{0, 0}};
        int current() const { return entries.back().first; }
    };

    /// Matches one token at `pos` in the current mode; throws if no rule matches.
    Lexeme match(const SourceFile& file, std::size_t pos, int mode) const;
    /// Applies a rule's mode action after it matched at `pos`.
    void change_mode(const TokenRule& rule, ModeStack& modes, const SourceFile& file, std::size_t pos) const;
    /// At the end of the file every mode entered must have been left.
    void check_finished(const ModeStack& modes, const SourceFile& file) const;

    std::vector<TokenRule> rules_;
    std::vector<Mode> modes_;
    std::optional<IndentationTokens> indentation_;
};

}  // namespace omni
