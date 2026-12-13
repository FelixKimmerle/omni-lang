// Tests for the LR(0) automaton and the LRE recognizer (McLean & Horspool).
// The plain Earley chart is the reference: both recognizers must describe
// the same Earley sets, and the tree builder must get the same tree from both.
#include "helpers.hpp"
#include "test_framework.hpp"

namespace {

std::unique_ptr<omni::Language> grammar(const std::string& rules)
{
    return test::language("language g; tokens { skip WS = /[ \\n]+/; } grammar { " + rules + " }");
}

std::string repeat(const std::string& word, int times)
{
    std::string out;
    for (int i = 0; i < times; ++i) out += word + " ";
    return out;
}

omni::ParseOptions options(omni::ParserKind parser, bool use_leo)
{
    omni::ParseOptions o;
    o.parser = parser;
    o.use_leo = use_leo;
    return o;
}

/// The tree and the ambiguity warnings must be the same for every
/// combination of recognizer and Leo on/off. For an ambiguous input "take
/// the first parse" may legitimately pick different trees (the order of the
/// derivations differs), so then only the warnings are compared.
void check_all_agree(const omni::Language& lang, const std::string& input, bool ambiguous = false)
{
    auto describe = [&](const omni::ParseOptions& o) {
        test::Parsed parsed = test::parse(lang, input, o);
        std::string text = ambiguous ? "" : parsed.tree->dump();
        for (const std::string& warning : parsed.tree->warnings()) text += "warning: " + warning + "\n";
        return text;
    };
    const std::string reference = describe(options(omni::ParserKind::Earley, false));
    CHECK_EQ(describe(options(omni::ParserKind::Earley, true)), reference);
    CHECK_EQ(describe(options(omni::ParserKind::Lre, false)), reference);
    CHECK_EQ(describe(options(omni::ParserKind::Lre, true)), reference);
}

}  // namespace

TEST(lr0_states_bundle_the_predictions)
{
    // The initial state of grammar AE holds the start item plus the five
    // items the predictor would add one by one (compare S0 in docs/earley.md).
    auto lang = grammar(R"~(E ::= T | E "+" T;  T ::= P | T "*" P;  P ::= "a";)~");
    omni::Lr0Automaton automaton(lang->grammar);
    const omni::Lr0State& initial = automaton.state(automaton.initial_state());
    CHECK_EQ(initial.items.size(), 6u);
    CHECK_EQ(initial.kernel_size, 1);
    CHECK_EQ(initial.slot_count, 0);  // all dot-0 items: no origins to store

    // goto(initial, E) has the kernel {<start> → E •, E → E • "+" T}: two
    // items with a stored origin each.
    const omni::Transition& on_e = automaton.transition(automaton.initial_state(), *lang->grammar.find("E"));
    CHECK(on_e.target > 0);
    CHECK_EQ(automaton.state(on_e.target).kernel_size, 2);
    CHECK_EQ(on_e.moves.size(), 2u);
    // Lazy: only the states asked for so far exist.
    CHECK_EQ(automaton.state_count(), 2);
}

TEST(lr0_closure_skips_nullable_symbols)
{
    // S ::= A A "x" with A nullable: predicting A also moves the dot over it,
    // twice, inside the same state (the Aycock-Horspool fix, precomputed).
    // [S → A • A "x"] starts right here (seeded with the set's position),
    // and [S → A A • "x"] inherits its origins (a feed edge).
    auto lang = grammar(R"~(S ::= A A "x";  A ::= | "a";)~");
    omni::Lr0Automaton automaton(lang->grammar);
    const omni::Lr0State& initial = automaton.state(automaton.initial_state());
    const omni::RuleId s_rule = lang->grammar.symbol(*lang->grammar.find("S")).rules.front();
    CHECK(initial.find(s_rule, 1) >= 0);
    CHECK(initial.find(s_rule, 2) >= 0);
    const int first = initial.slot[static_cast<std::size_t>(initial.find(s_rule, 1))];
    const int second = initial.slot[static_cast<std::size_t>(initial.find(s_rule, 2))];
    CHECK(initial.seeded_slots == std::vector<int>{first});
    CHECK(initial.slot_feeds[static_cast<std::size_t>(first)] == std::vector<int>{second});
}

TEST(lre_and_earley_build_the_same_trees)
{
    struct Case {
        const char* rules;
        std::string input;
        bool ambiguous = false;
    };
    for (const Case& c : {
             Case{R"~(E ::= T | E "+" T;  T ::= P | T "*" P;  P ::= "a" | "(" E ")";)~", "a + ( a * a + a ) * a"},
             Case{R"~(A ::= "x" | "x" A;)~", repeat("x", 30)},
             Case{R"~(R ::= A B;  A ::= "a" | A "b";  B ::= "b" "c" | "b" B;)~", "a b b b b c"},
             Case{R"~(S ::= "a" S | "b" T;  T ::= "c" T | "d" | ;)~", "a a a b c c c d"},
             Case{R"~(L ::= | I L;  I ::= "x" | "(" L ")";)~", "x ( x x ( ) ) x"},
             Case{R"~(S ::= A A "x";  A ::= | "a";)~", "a x"},
             Case{R"~(S ::= A B C "z";  A ::= | "a";  B ::= "b" A;  C ::= B | "c";)~", "b c z"},
             Case{R"~(S ::= A B C "z";  A ::= | "a";  B ::= A A;  C ::= B | "c";)~", "a c z", true},
             Case{R"~(S ::= items:I*;  I ::= "x" | "y" "z"?;)~", "x y z y x y z"},
             Case{R"~(A ::= A A | "x";)~", "x x x x", true},  // UBDA
             Case{R"~(S ::= "x" S "x" | "x";)~", repeat("x", 9)},  // PAL
         }) {
        auto lang = grammar(c.rules);
        check_all_agree(*lang, c.input, c.ambiguous);
    }
}

TEST(lre_and_earley_agree_on_the_examples)
{
    for (const char* name : {"ae", "gap", "inf", "pal", "rr", "ubda"}) {
        auto lang = test::language_file(std::string("examples/thesis/") + name + ".lang");
        bool ambiguous = std::string(name) == "gap" || std::string(name) == "inf" || std::string(name) == "ubda";
        check_all_agree(*lang, lang->embedded_program->text(), ambiguous);
    }
    auto tiny = test::language_file("examples/tiny/tiny.lang");
    check_all_agree(*tiny, test::read_file("examples/tiny/fib.tiny"));
    auto brainfuck = test::language_file("examples/brainfuck/brainfuck.lang");
    check_all_agree(*brainfuck, test::read_file("examples/brainfuck/hello.bf"));
    auto lua = test::language_file("examples/lua/lua.lang");
    check_all_agree(*lua, test::read_file("examples/lua/demo.lua"));
    auto cee = test::language_file("examples/cee/cee.lang");
    check_all_agree(*cee, test::read_file("examples/cee/demo.cee"));
    check_all_agree(*cee, test::read_file("examples/cee/structs.cee"));
    auto python = test::language_file("examples/python/python.lang");
    check_all_agree(*python, test::read_file("examples/python/demo.py"));
}

TEST(lre_represents_exactly_the_earley_items)
{
    // Without Leo both recognizers compute the same sets: the number of
    // Earley items the tuples stand for must equal the size of the chart.
    auto tiny = test::language_file("examples/tiny/tiny.lang");
    omni::SourceFile file("fib", test::read_file("examples/tiny/fib.tiny"));
    std::vector<omni::Token> tokens = tiny->lexer.tokenize(file);
    omni::ParseOptions no_leo;
    no_leo.use_leo = false;
    omni::ChartStats earley = omni::Chart::parse(tiny->grammar, tokens, omni::end_of(file), no_leo).stats();
    omni::LreStats lre = omni::LreChart::parse(tiny->grammar, tokens, omni::end_of(file), no_leo).stats();
    CHECK_EQ(lre.items, earley.items);
    // ... while storing far fewer things: a few tuples per token, and only
    // the origins of non-predicted items.
    CHECK(lre.tuples * 5 < earley.items);
    CHECK(lre.origins < earley.items);
}

TEST(lre_with_leo_is_linear_on_right_recursion)
{
    auto lang = grammar(R"~(A ::= "x" | "x" A;)~");
    auto stats = [&](int n, bool use_leo) {
        omni::SourceFile file("p", repeat("x", n));
        std::vector<omni::Token> tokens = lang->lexer.tokenize(file);
        omni::ParseOptions o;
        o.use_leo = use_leo;
        return omni::LreChart::parse(lang->grammar, tokens, omni::end_of(file), o).stats();
    };
    CHECK(stats(200, true).origins < 2 * stats(100, true).origins + 10);
    // Without Leo the last set alone holds an origin for every earlier x.
    CHECK(stats(200, false).origins > 200 * 100);

    test::Parsed parsed = test::parse(*lang, repeat("x", 20000));  // and the tree is fine too
    CHECK(parsed.tree->root().end == 20000);
}

TEST(lre_reports_the_same_syntax_errors)
{
    auto lang = grammar(R"~(E ::= T | E "+" T;  T ::= P | T "*" P;  P ::= "a" | "(" E ")";)~");
    for (omni::ParserKind parser : {omni::ParserKind::Lre, omni::ParserKind::Earley}) {
        omni::ParseOptions o;
        o.parser = parser;
        CHECK_ERROR(test::parse(*lang, "a + * a", o), "unexpected \"*\", expected one of: \"(\", \"a\"");
        CHECK_ERROR(test::parse(*lang, "(a + a", o), "unexpected end of input, expected one of: \")\", \"*\", \"+\"");
        CHECK_ERROR(test::parse(*lang, "", o), "unexpected end of input");
    }
}

TEST(one_automaton_serves_many_parses)
{
    // The language caches its automaton: the second parse builds no new states.
    auto tiny = test::language_file("examples/tiny/tiny.lang");
    test::parse(*tiny, test::read_file("examples/tiny/fib.tiny"));
    const int states = tiny->automaton->state_count();
    test::parse(*tiny, test::read_file("examples/tiny/fib.tiny"));
    CHECK_EQ(tiny->automaton->state_count(), states);
}
