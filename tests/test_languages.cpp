// End-to-end tests: whole languages from examples/, plus error reporting of
// the .lang loader, the compiler and the virtual machine.
#include "helpers.hpp"
#include "test_framework.hpp"

TEST(brainfuck_hello_world)
{
    auto bf = test::language_file("examples/brainfuck/brainfuck.lang");
    CHECK_EQ(test::run(*bf, test::read_file("examples/brainfuck/hello.bf")), "Hello World!\n");
}

TEST(brainfuck_reads_input)
{
    auto bf = test::language_file("examples/brainfuck/brainfuck.lang");
    // cat: copy the input to the output until it ends (getc returns -1 then,
    // which leaves the cell at 0 because we cleared it first).
    CHECK_EQ(test::run(*bf, "[-],[.[-],]", "echo me"), "echo me");
    // Wrapping arithmetic: 0 - 1 is 255, and 255 + 1 is 0 again.
    CHECK_EQ(test::run(*bf, "-[>+<-]>.", ""), std::string(1, static_cast<char>(255)));
}

TEST(embedded_program_after_separator)
{
    auto bf = test::language_file("examples/brainfuck/hello.lang");
    CHECK(bf->embedded_program != nullptr);
    std::istringstream in;
    std::ostringstream out;
    omni::run_program(*bf, *bf->embedded_program, in, out);
    CHECK_EQ(out.str(), "Hello World!\n");
}

TEST(tiny_example_program)
{
    auto tiny = test::language_file("examples/tiny/tiny.lang");
    std::string output = test::run(*tiny, test::read_file("examples/tiny/fib.tiny"));
    CHECK(output.find("fib(14) = 377\n") != std::string::npos);
    CHECK(output.find("-4\n512\n14\n-4\ntrue\n") != std::string::npos);
    CHECK(output.find("FizzBuzz\n") != std::string::npos);
}

TEST(tiny_scoping_and_hygiene)
{
    auto tiny = test::language_file("examples/tiny/tiny.lang");
    // An inner `let` hides the outer variable only inside its block.
    CHECK_EQ(test::run(*tiny, "let x = 1; { let x = 2; print x; } print x;"), "2\n1\n");
    // User variables cannot collide with template helpers: the Core names
    // differ ("u:print" vs. the builtin print).
    CHECK_EQ(test::run(*tiny, "let tape = 5; print tape;"), "5\n");
    CHECK_ERROR(test::run(*tiny, "print y;"), "the variable 'y' is not declared");
}

TEST(runtime_errors_point_into_the_program)
{
    auto tiny = test::language_file("examples/tiny/tiny.lang");
    try {
        test::run(*tiny, "let a = 1;\nlet b = a / (a - 1);");
        CHECK(false);
    } catch (const omni::Error& error) {
        CHECK(error.message().find("division by zero") != std::string::npos);
        CHECK(error.format().find("program:2:") != std::string::npos);
    }
}

TEST(loader_errors)
{
    CHECK_ERROR(test::language("language x; grammar { S ::= A; }"), "'A' is used but has no rules");
    CHECK_ERROR(test::language("language x; grammar { S ::= \"a\" => a; } semantics { }"),
                "no semantic action for the label 'a'");
    CHECK_ERROR(test::language("language x; grammar { S ::= \"a\" \"b\"; } semantics { }"),
                "needs a label");
    CHECK_ERROR(test::language("language x; grammar { S ::= v:\"a\" => a; } semantics { a => $v; }"),
                "$v is a token");
    CHECK_ERROR(test::language("language x; grammar { S ::= \"a\" => a; } semantics { a => $w; }"),
                "has no child called 'w'");
    CHECK_ERROR(test::language("language x; tokens { N = /[0-9/; } grammar { S ::= N; }"),
                "invalid regular expression for token N");
    CHECK_ERROR(test::language("language x; grammar { S ::= \"a\" => a; } semantics { b => 1; }"),
                "no grammar alternative is labelled 'b'");
}

TEST(compile_errors)
{
    auto lang = test::language(R"~(
        language x;
        grammar { S ::= "a" => a | "b" => b; }
        semantics { a { nope(1); } b { print(1, 2); len(); } }
    )~");
    CHECK_ERROR(test::run(*lang, "a"), "'nope' is neither a builtin function nor a declared variable");
    CHECK_ERROR(test::run(*lang, "b"), "len expects 1 argument(s), got 0");
}

TEST(statement_actions_cannot_be_expressions)
{
    auto lang = test::language(R"~(
        language x;
        grammar { S ::= e:E => show;  E ::= "a" => a; }
        semantics { show { print($e); }  a { print(1); } }
    )~");
    CHECK_ERROR(test::run(*lang, "a"), "'a' produces statements, but it is used where an expression is expected");
}

TEST(lua_example_program)
{
    auto lua = test::language_file("examples/lua/lua.lang");
    CHECK_EQ(test::run(*lua, test::read_file("examples/lua/demo.lua")),
             "fib(20) = 6765\n"
             "counters: 3 1\n"
             "loop closures: 10 20 30\n"
             "squares: {1: 1, 2: 4, 3: 9, 4: 16, 5: 25}\n"
             "Ada has 123\n"
             "5 Buzz\n"
             "10 Buzz\n"
             "15 FizzBuzz\n"
             "countdown: 10 7 4 1 \n"
             "table function true 3 -4\n"
             "a long string, in which ]] is just text 3\n");
}

TEST(lua_long_strings_and_comments)
{
    auto lua = test::language_file("examples/lua/lua.lang");
    CHECK_EQ(test::run(*lua, "--[[ print(1)\nprint(2) ]] print(3)"), "3\n");
    CHECK_EQ(test::run(*lua, "--[==[ ]] ]==] print([[\nline]] .. [=[]]]=])"), "line]]\n");
    CHECK_EQ(test::run(*lua, "--[ just a comment\nprint('x') -- [[ also one"), "x\n");
    CHECK_ERROR(test::run(*lua, "print([[ open)"), "this long bracket [[ is never closed");
}

TEST(lua_scoping_globals_and_arguments)
{
    auto lua = test::language_file("examples/lua/lua.lang");
    // Globals may be used before they are defined (resolved at run time) ...
    CHECK_EQ(test::run(*lua, "f = function() return g() end  g = function() return 42 end  print(f())"), "42\n");
    // ... locals hide globals, and a block ends a local's scope.
    CHECK_EQ(test::run(*lua, "x = 1  do local x = 2 print(x) end  print(x)"), "2\n1\n");
    // Missing arguments are nil, extra ones are ignored.
    CHECK_EQ(test::run(*lua, "local function f(a, b) return b end  print(f(1), f(1, 2, 3))"), "nil 2\n");
    // and/or return their operands, as in Lua.
    CHECK_EQ(test::run(*lua, "print(nil or 'x', 1 and 2, false and 1)"), "x 2 false\n");
    // Nested table constructors each fill their own table.
    CHECK_EQ(test::run(*lua, "local t = {1, {2, 3}, k = {}} print(t, #t)"), "{1: 1, 2: {1: 2, 2: 3}, k: {}} 2\n");
}

TEST(lua_errors_point_into_the_program)
{
    auto lua = test::language_file("examples/lua/lua.lang");
    CHECK_ERROR(test::run(*lua, "print(nope(1))"), "cannot call a value of type nil");
    CHECK_ERROR(test::run(*lua, "local x = 1\nprint(x.y)"), "only arrays and tables can be indexed, this is int");
    CHECK_ERROR(test::run(*lua, "local x = = 1"), "unexpected \"=\"");
    CHECK_ERROR(test::run(*lua, "return 1"), "'return' outside of a function");
}

TEST(python_example_program)
{
    auto python = test::language_file("examples/python/python.lang");
    CHECK_EQ(test::run(*python, test::read_file("examples/python/demo.py")),
             "fib(20) = 6765\n"
             "15 2\n"
             "primes: [2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47]\n"
             "how many: 15 the largest: 47\n"
             "0 zero small\n"
             "1 odd small\n"
             "2 even big\n"
             "3 odd big\n"
             "[1, 2, 5, 7, 9]\n"
             "ada is 36\n"
             "alan is 41\n"
             "grace is 85\n"
             "{'ada': 36, 'alan': 41, 'grace': 85} unknown 3\n"
             "total: 21 matrix: [[1, 2, 3], [4, 5, 6]]\n"
             "63 1024 3 True [None, True, 'a']\n"
             "100 0\n"
             "ada scored 3, doubled 6\n"
             "bob scored 5, doubled 10\n");
}

TEST(python_fstrings)
{
    auto python = test::language_file("examples/python/python.lang");
    CHECK_EQ(test::run(*python, "x = 6\nprint(f\"x = {x}, {x * 2}{x}!\")\n"), "x = 6, 126!\n");
    // Code inside the braces may contain strings, dicts and f-strings.
    CHECK_EQ(test::run(*python, "d = {\"k\": [1]}\nprint(f\"{d[\"k\"]} { {\"a\": 1}[\"a\"] } {f\"{x}\"}\")\nx = 2\n"),
             "[1] 1 None\n");
    CHECK_EQ(test::run(*python, "print(f\"\", f\"{1}\" + \"!\")"), " 1!\n");
    CHECK_ERROR(test::run(*python, "print(f\"open {1}\n"), "no token rule matches byte 10 in mode 'fstring'");
}

TEST(python_layout_and_scoping)
{
    auto python = test::language_file("examples/python/python.lang");
    // One-line suites, a file without a final newline, comments between blocks.
    CHECK_EQ(test::run(*python, "def sign(n):\n    if n < 0: return -1\n    # zero?\n    elif n == 0: return 0\n"
                                "    return 1\nprint(sign(-5), sign(0), sign(7))"),
             "-1 0 1\n");
    // A for loop's variable lives on after the loop, as in Python.
    CHECK_EQ(test::run(*python, "for i in range(3):\n    pass\nprint(i)\n"), "2\n");
    // Functions read globals unless they assign to the name.
    CHECK_EQ(test::run(*python, "g = 1\ndef f():\n    return g + 1\ng = 10\nprint(f())\n"), "11\n");
    CHECK_ERROR(test::run(*python, "if True:\n        a = 1\n    b = 2\n"), "indentation matches no enclosing block");
    CHECK_ERROR(test::run(*python, "if True:\nprint(1)\n"), "unexpected");
    CHECK_ERROR(test::run(*python, "x = [1]\nx.pop()\n"), "'array' has no method 'pop' with 0 argument(s)");
    CHECK_ERROR(test::run(*python, "print(1 < 2 < 3)\n"), "every parse was rejected");  // %nonassoc: no chains
    CHECK_ERROR(test::run(*python, "return 1\n"), "'return' outside of a function");
}
