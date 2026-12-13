// =============================================================================
// langfile/meta_lexer.hpp — the tokenizer for .lang files themselves
// =============================================================================
//
// There are two levels of language in this project:
//
//   * object languages (Brainfuck, tiny, ...): defined by .lang files and
//     parsed by the general Earley parser, because they are only known at
//     run time;
//   * the meta language: the fixed format of .lang files. It never changes,
//     so a small hand-written lexer and recursive-descent parser are the
//     simplest tools for it.
//
// The meta lexer produces identifiers, integers, string literals and
// punctuation. Regular expressions (/.../) are a special case: a '/' can
// also be Core's division operator, so the parser asks for a regex
// explicitly (read_regex) exactly where one is expected.
//
// Comments: // to the end of the line, and /* ... */.
#pragma once

#include "support/source.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace omni {

struct MetaToken {
    enum class Kind { Identifier, Integer, String, Punct, End };
    Kind kind = Kind::End;
    std::string text;  // for String: the decoded content, without quotes
    SourceLoc loc;
};

class MetaLexer {
public:
    /// Lexes `file` from the beginning up to byte offset `end`.
    MetaLexer(const SourceFile& file, std::size_t end);

    const MetaToken& peek();
    MetaToken next();

    /// Is the next token the punctuation or identifier `text`?
    bool check(std::string_view text);
    /// If so, consume it and return true.
    bool accept(std::string_view text);
    /// Consume `text` or fail with "expected `text` <context>".
    MetaToken expect(std::string_view text, std::string_view context);
    MetaToken expect_identifier(std::string_view context);
    MetaToken expect_integer(std::string_view context);

    /// Reads a regex literal /.../ and returns its raw text (escapes are kept
    /// for the regex engine) and the location of the opening '/'.
    /// Must be called when no token has been peeked.
    std::pair<std::string, SourceLoc> read_regex();
    /// True if the next token would start a regex literal (a '/'). Must
    /// be called when no token has been peeked.
    bool at_regex();

    [[noreturn]] void fail(const MetaToken& at, const std::string& message) const;

private:
    void skip_whitespace_and_comments();
    MetaToken lex();
    SourceLoc here() const { return SourceLoc{&file_, pos_}; }

    const SourceFile& file_;
    const std::string& text_;
    std::size_t pos_ = 0;
    std::size_t end_;
    std::optional<MetaToken> peeked_;
};

/// A human-readable name for a token in error messages.
std::string describe(const MetaToken& token);

}  // namespace omni
