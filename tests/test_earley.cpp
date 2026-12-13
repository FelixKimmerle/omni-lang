// Tests for the Earley recognizer, Leo's optimisation, the parse-tree
// builder and disambiguation. Most grammars come from Earley's thesis.
#include "helpers.hpp"
#include "test_framework.hpp"

namespace {

/// A parse-only language with whitespace skipping around the given rules.
std::unique_ptr<omni::Language> grammar(const std::string& rules)
{
    return test::language("language g; tokens { skip WS = /[ \\n]+/; } grammar { " + rules + " }");
}

bool accepts(const omni::Language& lang, const std::string& input)
{
    try {
        test::parse(lang, input);
        return true;
    } catch (const omni::Error&) {
        return false;
    }
}

std::string repeat(const std::string& word, int times)
{
    std::string out;
    for (int i = 0; i < times; ++i) out += word + " ";
    return out;
}

}  // namespace

TEST(earley_grammar_ae)
{
    auto lang = grammar(R"~(E ::= T | E "+" T;  T ::= P | T "*" P;  P ::= "a";)~");
    CHECK(accepts(*lang, "a"));
    CHECK(accepts(*lang, "a + a * a"));
    CHECK(!accepts(*lang, "a +"));
    CHECK(!accepts(*lang, "a a"));
    CHECK(!accepts(*lang, ""));
}

TEST(earley_left_and_right_recursion)
{
    auto left = grammar(R"~(A ::= "x" | A "x";)~");
    auto right = grammar(R"~(A ::= "x" | "x" A;)~");
    for (int n : {1, 2, 7, 50}) {
        CHECK(accepts(*left, repeat("x", n)));
        CHECK(accepts(*right, repeat("x", n)));
    }
}

TEST(earley_palindromes_and_ambiguous_grammars)
{
    auto pal = grammar(R"~(A ::= "x" | "x" A "x";)~");
    CHECK(accepts(*pal, repeat("x", 9)));
    CHECK(!accepts(*pal, repeat("x", 8)));

    auto ubda = grammar(R"~(A ::= "x" | A A;)~");
    test::Parsed parsed = test::parse(*ubda, repeat("x", 6));
    CHECK(!parsed.tree->warnings().empty());  // it is ambiguous, and we say so
}

TEST(earley_empty_rules)
{
    // Nullable symbols everywhere: the case Earley's original completer gets wrong.
    auto lang = grammar(R"~(S ::= A B A "x" A;  A ::= | "a";  B ::= A A;)~");
    CHECK(accepts(*lang, "x"));
    CHECK(accepts(*lang, "a x"));
    CHECK(accepts(*lang, "a a a x a"));
    CHECK(accepts(*lang, "a a a a x a"));   // up to four a's before x: A, then B = A A, then A
    CHECK(!accepts(*lang, "a a a a a x"));
}

TEST(earley_infinitely_ambiguous_grammar_terminates)
{
    // Grammar INF (thesis page 110): R ::= R A with A ::= ε loops forever if
    // the tree builder is not careful.
    auto lang = grammar(R"~(R ::= A | R A;  A ::= "x" | ;)~");
    test::Parsed parsed = test::parse(*lang, "x x");
    CHECK(parsed.tree->root().end == 2);
}

TEST(earley_syntax_errors_list_expected_tokens)
{
    auto lang = grammar(R"~(E ::= T | E "+" T;  T ::= P | T "*" P;  P ::= "a" | "(" E ")";)~");
    CHECK_ERROR(test::parse(*lang, "a + * a"), "unexpected \"*\", expected one of: \"(\", \"a\"");
    CHECK_ERROR(test::parse(*lang, "(a + a"), "unexpected end of input, expected one of: \")\", \"*\", \"+\"");
}

TEST(leo_makes_right_recursion_linear)
{
    auto lang = grammar(R"~(A ::= "x" | "x" A;)~");
    omni::ParseOptions with_leo;
    omni::ParseOptions without_leo;
    without_leo.use_leo = false;

    // Measure the chart right after recognition: building the parse tree
    // afterwards re-creates the Leo chain that the tree goes through.
    auto chart_stats = [&](int n, const omni::ParseOptions& options) {
        omni::SourceFile file("p", repeat("x", n));
        std::vector<omni::Token> tokens = lang->lexer.tokenize(file);
        return omni::Chart::parse(lang->grammar, tokens, omni::end_of(file), options).stats();
    };
    omni::ChartStats small = chart_stats(100, with_leo);
    omni::ChartStats large = chart_stats(200, with_leo);
    // Linear: doubling the input roughly doubles the chart, and no set grows.
    CHECK(large.items < 2 * small.items + 10);
    CHECK(large.largest_set < 10);

    // Quadratic without Leo: the last set alone has more than n items.
    CHECK(chart_stats(200, without_leo).largest_set > 200);
}

TEST(leo_gives_the_same_tree)
{
    // Leo's shortcut skips chart items; the tree builder re-creates them.
    // The resulting trees must be identical with and without Leo.
    omni::ParseOptions without_leo;
    without_leo.use_leo = false;
    struct Case {
        const char* rules;
        std::string input;
    };
    for (const Case& c : {
             Case{R"~(A ::= "x" | "x" A;)~", repeat("x", 30)},
             Case{R"~(R ::= A B;  A ::= "a" | A "b";  B ::= "b" "c" | "b" B;)~", "a b b b b c"},
             Case{R"~(S ::= "a" S | "b" T;  T ::= "c" T | "d" | ;)~", "a a a b c c c d"},
             Case{R"~(L ::= | I L;  I ::= "x" | "(" L ")";)~", "x ( x x ( ) ) x"},
         }) {
        auto lang = grammar(c.rules);
        std::string fast = test::parse(*lang, c.input).tree->dump();
        std::string slow = test::parse(*lang, c.input, without_leo).tree->dump();
        CHECK_EQ(fast, slow);
    }
}

TEST(long_inputs_do_not_overflow_the_stack)
{
    auto lang = grammar(R"~(A ::= "x" | "x" A;)~");  // a parse tree 20000 levels deep
    test::Parsed parsed = test::parse(*lang, repeat("x", 20000));
    CHECK(parsed.tree->root().end == 20000);
}

TEST(precedence_and_associativity)
{
    // On its own, `E ::= E "-" E | ...` is ambiguous; the annotations pick
    // one tree. P prints the value so we can check which tree was taken.
    auto lang = test::language(R"~(
        language calc;
        tokens { skip WS = /[ ]+/; NUM = /[0-9]+/; }
        grammar {
            P ::= e:E => show;
            E ::= l:E "-" r:E => sub  %left 1
                | l:E "*" r:E => mul  %left 2
                | l:E "^" r:E => pow  %right 5
                | l:E "<" r:E => less %nonassoc 0
                | "-" e:E     => neg  %prec 4
                | n:NUM       => num
                | "(" E ")";
        }
        semantics {
            show { print($e); }
            sub  => $l - $r;   mul => $l * $r;   pow => pow($l, $r);
            less => $l < $r;   neg => -$e;       num => @int(n);
        }
    )~");
    auto eval = [&](const std::string& expr) { return test::run(*lang, expr); };
    CHECK_EQ(eval("10 - 3 - 2"), "5\n");      // left:  (10 - 3) - 2
    CHECK_EQ(eval("2 ^ 3 ^ 2"), "512\n");     // right: 2 ^ (3 ^ 2)
    CHECK_EQ(eval("2 - 3 * 4"), "-10\n");     // * binds tighter
    CHECK_EQ(eval("(2 - 3) * 4"), "-4\n");    // parentheses win
    CHECK_EQ(eval("- 2 ^ 2"), "-4\n");        // ^ binds tighter than unary -
    CHECK_EQ(eval("1 < 2"), "true\n");
    CHECK_ERROR(eval("1 < 2 < 3"), "rejected by the precedence");  // %nonassoc
}

TEST(lists_become_flat_list_nodes)
{
    auto lang = grammar(R"~(S ::= items:I*;  I ::= "x";)~");
    test::Parsed parsed = test::parse(*lang, repeat("x", 5));
    const omni::ParseNode& list = *parsed.tree->root().children[0];
    CHECK(list.kind == omni::ParseNode::Kind::List);
    CHECK_EQ(list.children.size(), 5u);
}
