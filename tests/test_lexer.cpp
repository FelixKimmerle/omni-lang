// Tests for the regex engine and the lexer.
#include "helpers.hpp"
#include "test_framework.hpp"

using omni::Nfa;
using omni::LazyDfa;

namespace {
/// Length of the longest match of `pattern` at the start of `input`, or -1.
long match_length(const std::string& pattern, const std::string& input)
{
    Nfa nfa;
    nfa.add_regex(pattern, 0);
    auto match = nfa.longest_match(input, 0);
    return match ? static_cast<long>(match->length) : -1;
}
}  // namespace

TEST(regex_literals_and_concatenation)
{
    CHECK_EQ(match_length("abc", "abcd"), 3);
    CHECK_EQ(match_length("abc", "abx"), -1);
}

TEST(regex_alternation_and_grouping)
{
    CHECK_EQ(match_length("cat|dog", "dog!"), 3);
    CHECK_EQ(match_length("(ab|a)c", "abc"), 3);
    CHECK_EQ(match_length("(ab|a)c", "ac"), 2);
}

TEST(regex_repetition)
{
    CHECK_EQ(match_length("a*", "aaab"), 3);
    CHECK_EQ(match_length("a*", "b"), -1);  // empty matches are not reported
    CHECK_EQ(match_length("a+b?", "aab"), 3);
    CHECK_EQ(match_length("(a*)*b", "aaab"), 4);  // nested stars: ε-cycles must not hang
}

TEST(regex_classes_and_escapes)
{
    CHECK_EQ(match_length("[a-c]+", "abcd"), 3);
    CHECK_EQ(match_length("[^\n]*", "line\nrest"), 4);
    CHECK_EQ(match_length("\\d+\\.\\d+", "3.14x"), 4);
    CHECK_EQ(match_length("[\\]x]+", "]x]y"), 3);
    CHECK_EQ(match_length("\"([^\"\\\\]|\\\\.)*\"", "\"a\\\"b\" rest"), 6);  // a string literal with \"
}

TEST(regex_errors_have_positions)
{
    try {
        Nfa nfa;
        nfa.add_regex("ab(c", 0);
        CHECK(false);
    } catch (const omni::RegexError& error) {
        CHECK_EQ(error.position, 4u);
    }
}

// The DFA must give exactly the NFA's answer (same length, same winning
// rule) at every position of the input.
TEST(dfa_agrees_with_nfa)
{
    Nfa nfa;
    const char* patterns[] = {"if", "in", "[a-z_][a-z0-9_]*", "[0-9]+(\\.[0-9]+)?", "<|<=|<<", "--[^\n]*",
                              "\"([^\"\\\\]|\\\\.)*\"", "(a*)*b", "[ \n]+"};
    int id = 0;
    for (const char* pattern : patterns) nfa.add_regex(pattern, id++);
    LazyDfa dfa(nfa);  // a copy: the NFA stays usable as the reference
    const std::string input = "if index <= 3.14 then x << \"a\\\"b\" -- note\n aab in_1 9. ? \"open";
    for (std::size_t pos = 0; pos < input.size(); ++pos) {
        auto expected = nfa.longest_match(input, pos);
        auto actual = dfa.longest_match(input, pos);
        CHECK_EQ(actual.has_value(), expected.has_value());
        if (!expected) continue;
        CHECK_EQ(actual->length, expected->length);
        CHECK_EQ(actual->accept_id, expected->accept_id);
    }
    CHECK(dfa.state_count() > 1);
}

TEST(lexer_longest_match_and_priority)
{
    auto lang = test::language(R"~(
        language t;
        tokens { skip WS = /[ \n]+/; NAME = /[a-z]+/; }
        grammar { S ::= X*; X ::= "let" | "<" | "<=" | NAME; }
    )~");
    auto tokens = lang->lexer.tokenize(omni::SourceFile("p", "let letter <= <"));
    CHECK_EQ(tokens.size(), 4u);
    CHECK_EQ(lang->grammar.symbol(tokens[0].kind).name, "\"let\"");  // keyword beats NAME (same length)
    CHECK_EQ(lang->grammar.symbol(tokens[1].kind).name, "NAME");     // longer match beats keyword
    CHECK_EQ(lang->grammar.symbol(tokens[2].kind).name, "\"<=\"");
    CHECK_EQ(lang->grammar.symbol(tokens[3].kind).name, "\"<\"");
}

TEST(lexer_reports_unknown_characters)
{
    auto lang = test::language("language t; grammar { S ::= \"a\"*; }");
    CHECK_ERROR(lang->lexer.tokenize(omni::SourceFile("p", "aa?")), "no token rule matches '?'");
}

namespace {
/// The token names the indentation-aware lexer produces for `program`.
std::string layout(const std::string& program)
{
    auto lang = test::language(R"~(
        language layout;
        tokens { @indentation(NL, IN, DE); skip WS = /[ \t]+/; skip COMMENT = /#[^\n]*/; X = /[a-z]+/; }
        grammar { S ::= Any*; Any ::= X | NL | IN | DE | "(" | ")"; }
    )~");
    omni::SourceFile file("p", program);
    std::string out;
    for (const omni::Token& token : lang->lexer.tokenize(file)) {
        std::string name = lang->grammar.symbol(token.kind).name;
        out += (out.empty() ? "" : " ") + (name == "X" ? token.text : name);
    }
    return out;
}
}  // namespace

TEST(indentation_becomes_tokens)
{
    CHECK_EQ(layout("a\n  b\n  c\nd\n"), "a NL IN b NL c NL DE d NL");
    // Several levels close at once; at the end of the file every open block closes.
    CHECK_EQ(layout("a\n b\n  c\nd\n e"), "a NL IN b NL IN c NL DE DE d NL IN e NL DE");
    // Blank lines and comment-only lines do not count, whatever their indentation.
    CHECK_EQ(layout("a\n\n      # note\n  b\n\n"), "a NL IN b NL DE");
    // Inside brackets a newline is just a space.
    CHECK_EQ(layout("a (b\n      c)\nd"), "a \"(\" b c \")\" NL d NL");
    // A tab advances to the next multiple of 8.
    CHECK_EQ(layout("a\n\tb\n        c\n"), "a NL IN b NL c NL DE");
    CHECK_ERROR(layout("a\n    b\n  c\n"), "this line's indentation matches no enclosing block");
}

namespace {
/// The tokens of `program` as "NAME(text)" (or just the literal), joined by spaces.
std::string token_list(const omni::Language& lang, const std::string& program)
{
    std::string out;
    for (const omni::Token& token : lang.lexer.tokenize(omni::SourceFile("p", program))) {
        std::string name = lang.grammar.symbol(token.kind).name;
        out += (out.empty() ? "" : " ") + (name[0] == '"' ? name : name + "(" + token.text + ")");
    }
    return out;
}

/// A language with string interpolation: "a{x}b" (a string mode, with
/// braces pushing and popping the default mode).
const char* kInterpolation = R"~(
    language interp;
    tokens {
        skip WS = /[ ]+/;
        NAME = /[a-z]+/;
        QUOTE = "\"" -> push(text);
        "{" -> push(default);
        "}" -> pop;
        skip OPEN = "/*" -> push(comment);
        mode text {
            END  = "\"" -> pop;
            CHARS = /[^"{]+/;
            "{" -> push(default);
        }
        mode comment {
            skip CLOSE = "*/" -> pop;
            skip ANY = /[^*]+|\*/;
        }
    }
    grammar { S ::= X*; X ::= NAME | QUOTE | END | CHARS | "{" | "}"; }
)~";
}  // namespace

TEST(lexer_modes_switch_rules)
{
    auto lang = test::language(kInterpolation);
    // Inside the string, "if x" is text, not two names; /* */ is skipped.
    CHECK_EQ(token_list(*lang, "a /* b \"c\" */ \"if x\" d"), "NAME(a) QUOTE(\") CHARS(if x) END(\") NAME(d)");
}

TEST(lexer_mode_stack_pairs_braces)
{
    auto lang = test::language(kInterpolation);
    // The inner { } of the code part must not end the interpolation.
    CHECK_EQ(token_list(*lang, "\"a{ {b} \"c{d}\" }e\""),
             "QUOTE(\") CHARS(a) \"{\" \"{\" NAME(b) \"}\" QUOTE(\") CHARS(c) \"{\" NAME(d) \"}\" END(\") \"}\" CHARS(e) END(\")");
}

TEST(lexer_mode_errors)
{
    auto lang = test::language(kInterpolation);
    CHECK_ERROR(token_list(*lang, "a \"open"), "the file ends in mode 'text'");
    CHECK_ERROR(token_list(*lang, "a /* open"), "the file ends in mode 'comment'");
    CHECK_ERROR(token_list(*lang, "a }"), "unbalanced \"}\": it ends a mode that was never entered");
    CHECK_ERROR(test::language("language x; tokens { A = /a/ -> push(nowhere); } grammar { S ::= A; }"),
                "unknown lexer mode 'nowhere'");
    CHECK_ERROR(test::language("language x; tokens { mode m { A = /a/; } mode m { } } grammar { S ::= A; }"),
                "the mode 'm' is defined twice");
}

TEST(lexer_hooks_count_brackets)
{
    auto lang = test::language(R"~(
        language hooks;
        tokens {
            skip WS = /[ \n]+/;
            skip LONG_COMMENT = @lua_long_bracket("--");
            skip COMMENT = /--([^\[\n][^\n]*|\[=*([^=\[\n][^\n]*)?)?/;
            skip NESTED = @nested("{-", "-}");
            LONG = @lua_long_bracket;
            NAME = /[a-z]+/;
        }
        grammar { S ::= X*; X ::= NAME | LONG | "[" | "]"; }
    )~");
    // The closing bracket needs as many '=' as the opening one, and a
    // first newline is dropped.
    CHECK_EQ(token_list(*lang, "[==[\nx]]y]=]z]==] a"), "LONG(x]]y]=]z) NAME(a)");
    CHECK_EQ(token_list(*lang, "[ a ]"), "\"[\" NAME(a) \"]\"");  // no long bracket: ordinary tokens
    // Long comments may end on the line they started; line comments run on.
    CHECK_EQ(token_list(*lang, "--[[ x ]] a --[x b\nc"), "NAME(a) NAME(c)");
    CHECK_EQ(token_list(*lang, "a {- x {- y -} z -} b"), "NAME(a) NAME(b)");
    CHECK_ERROR(token_list(*lang, "[=[ x ]]"), "this long bracket [=[ is never closed (expected ]=])");
    CHECK_ERROR(token_list(*lang, "{- {- -}"), "this {- is never closed with -}");
    CHECK_ERROR(test::language("language x; tokens { A = @nested(\"(\"); } grammar { S ::= A; }"),
                "@nested takes 2 argument(s), not 1");
    CHECK_ERROR(test::language("language x; tokens { A = @heredoc; } grammar { S ::= A; }"), "unknown lexer hook @heredoc");
}
