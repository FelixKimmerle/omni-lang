// Tests for Core itself: functions, closures, tables, nil and booleans,
// globals, and the errors around them. Each test embeds Core code in a
// one-rule language and runs it.
#include "helpers.hpp"
#include "test_framework.hpp"

namespace {

/// Runs Core statements (the body of a statement action) and returns the output.
std::string core(const std::string& statements)
{
    auto lang = test::language("language core; grammar { S ::= \"go\" => go; } semantics { go { " + statements + " } }");
    return test::run(*lang, "go");
}

}  // namespace

TEST(core_functions_and_recursion)
{
    CHECK_EQ(core(R"~(
        var square = fun (x) { return x * x; };
        print(square(7));
        var fact = nil;
        fact = fun (n) { if (n <= 1) { return 1; } return n * fact(n - 1); };
        print(fact(10));
        var nothing = fun () { };
        print(nothing());
    )~"),
             "49\n3628800\nnil\n");
}

TEST(core_closures_keep_their_variables)
{
    CHECK_EQ(core(R"~(
        var make_counter = fun () {
            var count = 0;
            return fun () { count = count + 1; return count; };
        };
        var a = make_counter();
        var b = make_counter();
        a(); a();
        print(a(), b());
    )~"),
             "3 1\n");
}

TEST(core_each_loop_iteration_has_its_own_variable)
{
    // `var j` runs once per iteration and creates a new cell each time, so
    // every closure sees its own j.
    CHECK_EQ(core(R"~(
        var fs = array(3, nil);
        var i = 0;
        while (i < 3) {
            var j = i;
            fs[i] = fun () { return j; };
            i = i + 1;
        }
        print(fs[0](), fs[1](), fs[2]());
    )~"),
             "0 1 2\n");
}

TEST(core_captures_through_several_levels)
{
    CHECK_EQ(core(R"~(
        var x = 1;
        var outer = fun () { return fun () { x = x + 1; return x; }; };
        var inner = outer();
        inner();
        print(inner(), x);
        var adder = fun (n) { return fun (m) { return n + m; }; };
        print(adder(40)(2));
    )~"),
             "3 3\n42\n");
}

TEST(core_tables)
{
    CHECK_EQ(core(R"~(
        var t = table();
        t.name = "omni";
        t[1] = 10;
        t[2] = 20;
        print(t.name, len(t), t.missing, keys(t));
        t[1] = nil;
        print(t, len(t));
        t.self = t;
        print(t.self.self.name, t);
    )~"),
             "omni 2 nil [1, 2, name]\n{2: 20, name: omni} 0\nomni {2: 20, name: omni, self: ...}\n");
}

TEST(core_values_and_logic)
{
    CHECK_EQ(core(R"~(
        print(nil || 5, 0 && 1, "a" && "b", false || nil, !nil, 1 == 1);
        print(type(nil), type(true), type(1), type("s"), type(table()), type(fun () { }), type(print));
        var p = print;
        p("builtin", "as value");
        print(str(12) + "!", nil == false, table() == table());
    )~"),
             "5 0 b nil true true\nnil bool int string table function function\nbuiltin as value\n12! false false\n");
}

TEST(core_block_expressions_and_break)
{
    CHECK_EQ(core(R"~(
        var y = do { var a = 2; var b = 21; } in a * b;
        print(y);
        var i = 0;
        while (true) { i = i + 1; if (i == 5) { break; } }
        print(i);
    )~"),
             "42\n5\n");
}

TEST(core_globals)
{
    // @global names a global unless a variable of that name is declared.
    CHECK_EQ(core(R"~(
        @global("g") = 5;
        print(@global("g"), @global("h"));
        var f = fun () { @global("g") = @global("g") + 1; };
        f();
        print(@global("g"));
        var @var("g") = 100;
        print(@global("g"));
    )~"),
             "5 nil\n6\n100\n");
}

TEST(core_errors)
{
    CHECK_ERROR(core("var x = 1; x();"), "cannot call a value of type int");
    CHECK_ERROR(core("var f = fun (a) { return a; }; f();"), "expects 1 argument(s), got 0");
    CHECK_ERROR(core("return 1;"), "'return' outside of a function");
    CHECK_ERROR(core("break;"), "'break' outside of a loop");
    CHECK_ERROR(core("var f = nil; f = fun () { return f(); }; f();"), "stack overflow");
    CHECK_ERROR(core("var t = table(); t[nil] = 1;"), "a table key cannot be nil");
    CHECK_ERROR(core("print(nil + 1);"), "cannot add nil and int");
    CHECK_ERROR(core("var f = fun (a, a) { };"), "two parameters are called 'a'");
    CHECK_ERROR(core("print = 1;"), "cannot assign to the builtin function 'print'");
}

TEST(separated_lists_and_list_arguments)
{
    // {E ","}* is a list of E separated by commas. As a call argument, a list
    // child expands into one argument per element; as `fun` parameters,
    // @var(list of tokens) gives one parameter per token.
    auto lang = test::language(R"~(
        language calls;
        tokens { skip WS = /[ ]+/; NUM = /[0-9]+/; NAME = /[a-z]+/; }
        grammar {
            S ::= "sum" "(" xs:{E ","}* ")"         => sum
                | "three" names:{NAME ","}+          => three;
            E ::= n:NUM => num;
        }
        semantics {
            sum   { print(do { var add = fun (a, b, c) { return a + b + c; }; } in add($xs)); }
            three { var f = fun (@var(names)) { return "ok"; }; print(f(1, 2, 3)); }
            num   => @int(n);
        }
    )~");
    CHECK_EQ(test::run(*lang, "sum(1, 2, 3)"), "6\n");
    CHECK_ERROR(test::run(*lang, "sum(1, 2)"), "expects 3 argument(s), got 2");
    CHECK_ERROR(test::run(*lang, "sum(1 2 3)"), "unexpected NUM '2'");
    CHECK_EQ(test::run(*lang, "three a, b, c"), "ok\n");
    CHECK_ERROR(test::run(*lang, "three a, b"), "expects 2 argument(s), got 3");
}

TEST(list_holes_are_checked_at_load_time)
{
    CHECK_ERROR(test::language(R"~(language x; grammar { S ::= xs:"a"* => s; } semantics { s => 1 + $xs; })~"),
                "lists can only be spliced where statements, call arguments or");
    CHECK_ERROR(test::language(R"~(language x; tokens { N = /n/; } grammar { S ::= xs:N* => s; }
                                   semantics { s => @var(xs); })~"),
                "a list of tokens is allowed only as `fun` parameters");
}

namespace {

/// Compiles Core statements and runs them, returning the collector's statistics.
omni::HeapStats core_heap(const std::string& statements, const omni::ExecuteOptions& options = {})
{
    auto lang = test::language("language core; grammar { S ::= \"go\" => go; } semantics { go { " + statements + " } }");
    test::Parsed parsed = test::parse(*lang, "go");
    omni::Chunk chunk = omni::compile(omni::lower(*lang, *parsed.tree));
    std::istringstream in;
    std::ostringstream out;
    return omni::execute(chunk, in, out, options);
}

}  // namespace

TEST(garbage_collector_frees_cycles)
{
    // Every iteration makes a table that refers to itself, and a recursive
    // closure (its cell holds the closure, which captures the cell). Both
    // become garbage at the end of the iteration. Reference counting could
    // never free them; the tracing collector does.
    omni::HeapStats stats = core_heap(R"~(
        var i = 0;
        while (i < 20000) {
            var t = table();
            t.self = t;
            var f = nil;
            f = fun () { return f; };
            i = i + 1;
        }
    )~");
    CHECK(stats.allocated >= 60000);  // a table, a cell and a closure per iteration
    CHECK(stats.collections > 0);
    CHECK(stats.freed > stats.allocated / 2);
}

TEST(garbage_collector_keeps_everything_reachable)
{
    // Collect before every instruction: if the VM forgot a root, an object
    // still in use would be freed, and the output (or the address
    // sanitizer) would show it.
    omni::ExecuteOptions stress;
    stress.gc_stress = true;
    auto lua = test::language_file("examples/lua/lua.lang");
    std::string normal = test::run(*lua, test::read_file("examples/lua/demo.lua"));
    CHECK_EQ(test::run(*lua, test::read_file("examples/lua/demo.lua"), "", {}, stress), normal);
    auto python = test::language_file("examples/python/python.lang");
    const std::string program = test::read_file("examples/python/demo.py");
    CHECK_EQ(test::run(*python, program, "", {}, stress), test::run(*python, program));
    auto cee = test::language_file("examples/cee/cee.lang");
    const std::string structs = test::read_file("examples/cee/structs.cee");
    CHECK_EQ(test::run(*cee, structs, "", {}, stress), test::run(*cee, structs));
    omni::HeapStats stats = core_heap(R"~(
        var make = fun (n) { var t = table(); t.n = n; t.next = nil; return t; };
        var list = nil;
        var i = 0;
        while (i < 50) { var node = make(i); node.next = list; list = node; i = i + 1; }
        var sum = 0;
        while (list != nil) { sum = sum + list.n; list = list.next; }
        if (sum != 1225) { print(1 / 0); }
    )~", stress);
    CHECK(stats.collections > 100);
}

TEST(core_local_follows_pythons_rule)
{
    // @local(x) as an assignment target: at the top level a global, inside a
    // function a variable of that function, wherever in it the assignment is.
    CHECK_EQ(core(R"~(
        @local("x") = 1;
        var f = fun () {
            if (true) { @local("x") = 2; }
            var g = fun () { return @global("x"); };   // captures f's x
            return g();
        };
        print(f(), @global("x"));
        // A parameter stays a parameter.
        var h = fun (@var("x")) { @local("x") = @global("x") + 1; return @global("x"); };
        print(h(41));
    )~"),
             "2 1\n42\n");
}

TEST(core_lists_and_errors)
{
    CHECK_EQ(core(R"~(
        var xs = list(1, "two");
        push(xs, list());
        push(xs[2], 3);
        print(xs, len(xs), list());
    )~"),
             "[1, two, [3]] 3 []\n");
    CHECK_ERROR(core("push(table(), 1);"), "push needs an array, got table");
    CHECK_ERROR(core("error(\"custom \" + str(42));"), "custom 42");
}

TEST(core_manual_memory)
{
    CHECK_EQ(core(R"~(
        var t = manual(table());
        t.x = 1;
        var inner = table();
        inner.y = 2;
        var value = table();
        value.inner = inner;
        value.pointer = t;
        var c = copy(value);
        c.inner.y = 3;            // the copy has its own inner table ...
        c.pointer.x = 4;          // ... but shares the manual one
        print(inner.y, t.x, copy(5), copy(nil));
        free(t);
        free(nil);
        print(t, c.pointer);
    )~"),
             "2 4 5 nil\n<deleted> <deleted>\n");
    CHECK_ERROR(core("var a = manual(array(2, 0)); free(a); print(len(a));"), "use after free");
    CHECK_ERROR(core("var a = manual(array(2, 0)); free(a); free(a);"), "double delete");
    CHECK_ERROR(core("free(table());"), "delete needs memory allocated with new, this table was not");
    CHECK_ERROR(core("manual(1);"), "manual needs an array or a table, got int");
}
