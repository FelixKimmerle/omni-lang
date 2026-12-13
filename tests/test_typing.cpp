// Tests for the type system: the unification store on its own, then the
// typing section (synthesized and inherited attributes, scopes, errors)
// with a small made-up language.
#include "helpers.hpp"
#include "test_framework.hpp"

using omni::TypeId;
using omni::TypeStore;

TEST(unification_binds_variables_both_ways)
{
    TypeStore store;
    TypeStore::Mismatch why{};
    TypeId a = store.fresh();
    TypeId b = store.fresh();
    TypeId integer = store.constructor("int");
    // array(?a) = array(?b), then ?b = int: now ?a is int too.
    CHECK(store.unify(store.constructor("array", {a}), store.constructor("array", {b}), why));
    CHECK(store.unify(b, integer, why));
    CHECK_EQ(store.to_string(a), "int");
    CHECK_EQ(store.to_string(store.constructor("fn", {a, store.constructor("bool"), b}, true)), "fn(int, bool) -> int");
}

TEST(unification_reports_clashes_and_infinite_types)
{
    TypeStore store;
    TypeStore::Mismatch why{};
    TypeId integer = store.constructor("int");
    CHECK(!store.unify(integer, store.constructor("bool"), why));
    CHECK(why.kind == TypeStore::Mismatch::Kind::Different);
    // Same name, different number of arguments: different types.
    CHECK(!store.unify(store.constructor("fn", {integer}, true), store.constructor("fn", {integer, integer}, true), why));
    // ?a = array(?a) has no finite solution.
    TypeId a = store.fresh();
    CHECK(!store.unify(a, store.constructor("array", {a}), why));
    CHECK(why.kind == TypeStore::Mismatch::Kind::Infinite);
    // Error messages name unknown types ?a, ?b, ... in order of appearance.
    std::map<TypeId, std::string> names;
    TypeId x = store.fresh();
    TypeId y = store.fresh();
    CHECK_EQ(store.to_string(store.constructor("pair", {y, x, y}), &names), "pair(?a, ?b, ?a)");
}

namespace {

// Items run left to right; `want T { ... }` sets the inherited attribute
// ^wanted for everything inside, and `give e` must give that type.
const char* kTyped = R"~(
    language typed;
    tokens { skip WS = /[ \n]+/; NUM = /[0-9]+/; NAME = /[a-z]+/; }
    grammar {
        Prog ::= items:Item*                          => prog;
        Item ::= "want" t:Type "{" items:Item* "}"    => want
               | "let" name:NAME "=" e:Exp            => let
               | "{" items:Item* "}"                  => block
               | "give" e:Exp                         => give
               | "loop"                               => loop
               | "local" t:Type e:Exp                 => local;
        Type ::= "int" => int_t | "bool" => bool_t;
        Exp  ::= n:NUM => num | "yes" => yes | name:NAME => use
               | "pair" a:Exp b:Exp => pair | "(" Exp ")";
    }
    typing {
        want   : scope, ^wanted := $t;
        let    : declare(name, $e);
        block  : scope;
        give   : $e = ^wanted;
        loop   : $$ = list($$);
        local  : before ^wanted := $t, $e = ^wanted;
        int_t  : $$ = int;
        bool_t : $$ = bool;
        num    : $$ = int;
        yes    : $$ = bool;
        use    : $$ = lookup(name);
        pair   : $$ = pair($a, $b);
    }
)~";

/// Type-checks `program` and returns the annotated tree.
std::string check(const omni::Language& lang, const std::string& program)
{
    test::Parsed parsed = test::parse(lang, program);
    omni::TypeInfo types = omni::check_types(lang, *parsed.tree);
    return types.dump(*parsed.tree);
}

}  // namespace

TEST(inherited_attributes_come_from_the_nearest_ancestor)
{
    auto lang = test::language(kTyped);
    check(*lang, "want int { give 1 want bool { give yes } give 2 }");
    // After the inner block, ^wanted is int again.
    CHECK_ERROR(check(*lang, "want int { want bool { } give yes }"), "type mismatch: found bool, expected int");
    CHECK_ERROR(check(*lang, "give 1"), "^wanted is not set here");
    // `before ^x := ...` is visible to the node's own clauses, and ends with the node.
    check(*lang, "want int { local bool yes give 1 }");
    CHECK_ERROR(check(*lang, "want int { local bool 1 }"), "found int, expected bool");
    // Pass-through rules (the parentheses) keep the type.
    check(*lang, "want int { give ((1)) }");
    CHECK_ERROR(check(*lang, "want int { give ((yes)) }"), "found bool, expected int");
}

TEST(declarations_follow_the_scopes)
{
    auto lang = test::language(kTyped);
    check(*lang, "let x = 1 { let x = yes } want int { give x }");
    CHECK_ERROR(check(*lang, "let x = 1 let x = 2"), "'x' is already declared in this scope");
    CHECK_ERROR(check(*lang, "{ let y = 1 } let z = y"), "'y' is not declared");
    // A declaration is visible only after it.
    CHECK_ERROR(check(*lang, "let a = b let b = 1"), "'b' is not declared");
}

TEST(types_flow_through_declarations)
{
    auto lang = test::language(kTyped);
    std::string tree = check(*lang, "let p = pair 1 yes let q = p");
    CHECK(tree.find("Exp  => use  : pair(int, bool)") != std::string::npos);
    CHECK_ERROR(check(*lang, "let p = pair 1 yes want pair { }"), "unexpected");  // pair is not a Type
    CHECK_ERROR(check(*lang, "loop"), "infinite type: ?a would have to contain itself (list(?a))");
}

TEST(typing_sections_are_checked_at_load_time)
{
    auto with = [](const std::string& typing) {
        std::string text = kTyped;
        text.replace(text.find("typing {"), std::string::npos, "typing { " + typing + " }");
        return test::language(text);
    };
    CHECK_ERROR(with("nope : scope;"), "no grammar alternative is labelled 'nope'");
    CHECK_ERROR(with("let : $name = int;"), "$name is a token, and tokens have no type");
    CHECK_ERROR(with("prog : $items = int;"), "$items is a list");
    CHECK_ERROR(with("let : declare(e, int);"), "'e' must be a token child");
    CHECK_ERROR(with("let : $nothing = int;"), "has no child called 'nothing'");
    CHECK_ERROR(with("let : $e int;"), "between the two types");
    CHECK_ERROR(with("let : scope; let : scope;"), "'let' has two typing rules");
}

// -- cee: the C-like example language ------------------------------------------

TEST(cee_example_program)
{
    auto cee = test::language_file("examples/cee/cee.lang");
    CHECK_EQ(test::run(*cee, test::read_file("examples/cee/demo.cee")),
             "fib(15) = 610 after 1973 calls\n"
             "the sum of &[2, 3, 5, 7, 11][0] is 28\n"
             "squares: &[0, 1, 4, 9, 16, 25][0]\n"
             "primes below 100: 25\n"
             "sorted: &[1, 2, 3, 5, 7, 9][0]\n"
             "0 is zero\n"
             "1 is odd\n"
             "2 is even\n"
             "defaults: false 0 true\n");
}

TEST(cee_type_errors_stop_the_program_before_it_runs)
{
    auto cee = test::language_file("examples/cee/cee.lang");
    auto run = [&](const std::string& body) { return test::run(*cee, body); };
    CHECK_ERROR(run("int main() { print(1); int x = true; return 0; }"), "type mismatch: found bool, expected int");
    CHECK_ERROR(run("int main() { if (1) { } return 0; }"), "found int, expected bool");
    CHECK_ERROR(run("int f(int a, int b) { return a + b; } int main() { return f(1); }"),
                "found fn(int) -> ?a, expected fn(int, int) -> int");
    CHECK_ERROR(run("bool f() { return; } int main() { return 0; }"), "found void, expected bool");
    CHECK_ERROR(run("string f() { return 1; } int main() { return 0; }"), "found int, expected string");
    CHECK_ERROR(run("int main() { int x = 1; int x = 2; return 0; }"), "'x' is already declared in this scope");
    CHECK_ERROR(run("int main() { return y; }"), "'y' is not declared");
    CHECK_ERROR(run("void main() { }"), "found fn() -> void, expected fn() -> int");
    CHECK_ERROR(run("int f() { return 1; }"), "'main' is not declared");
    CHECK_ERROR(run("int main() { auto a = 1; a = \"s\"; return 0; }"), "found string, expected int");
    CHECK_ERROR(run("int main() { int[] a = {1, true}; return 0; }"), "found bool, expected int");
    CHECK_ERROR(run("int main() { int x = 1; x[0] = 2; return 0; }"), "found int, expected ptr(?a)");
    // No prototypes: g is not declared yet where f calls it.
    CHECK_ERROR(run("int f() { return g(); } int g() { return 1; } int main() { return f(); }"), "'g' is not declared");
}

TEST(cee_scopes_and_inference)
{
    auto cee = test::language_file("examples/cee/cee.lang");
    // Blocks and for loops open scopes; inner declarations may shadow.
    CHECK_EQ(test::run(*cee, R"~(
        int main() {
            int x = 1;
            { string x = "inner"; print(x); }
            for (int x = 10; x < 12; x++) { print(x); }
            print(x);
            return 0;
        }
    )~"),
             "inner\n10\n11\n1\n");
    // auto takes the type of its initialiser: here bool, so `+` is an error.
    CHECK_ERROR(test::run(*cee, "int main() { auto b = 1 < 2; int c = b + 1; return 0; }"), "found bool, expected int");
    // {1, 2} is only allowed as an initialiser, not as an expression.
    CHECK_ERROR(test::run(*cee, "int main() { int n = len({1, 2}); return 0; }"), "unexpected");
}

// -- cee: structs and manual memory ------------------------------------------------

namespace {

const char* kShapes = "struct Point { int x; int y; }; struct Node { int v; Node* next; };\n";

/// Runs a cee program and returns the heap statistics (to count leaks).
omni::HeapStats cee_heap(const omni::Language& cee, const std::string& program)
{
    test::Parsed parsed = test::parse(cee, program);
    omni::check_types(cee, *parsed.tree);
    omni::Chunk chunk = omni::compile(omni::lower(cee, *parsed.tree));
    std::istringstream in;
    std::ostringstream out;
    return omni::execute(chunk, in, out);
}

}  // namespace

TEST(cee_structs_example_program)
{
    auto cee = test::language_file("examples/cee/cee.lang");
    const std::string program = test::read_file("examples/cee/structs.cee");
    CHECK_EQ(test::run(*cee, program),
             "a = {x: 1, y: 2} b = {x: 10, y: 2}\n"
             "after shift_copy(a): {x: 1, y: 2}\n"
             "rect: {max: {x: 4, y: 6}, min: {x: 1, y: 2}} area: 12\n"
             "on the heap: 105 0\n"
             "first: 25 sum: 55\n"
             "numbers: &[0, 10, 20, 30, 40][0] corners: &[{x: 0, y: 0}, {x: 7, y: 40}][0]\n"
             "swapped: 2 1\n"
             "through pointers: {x: 11, y: 1} 41 41\n");
    // The program deletes everything it allocates.
    CHECK_EQ(cee_heap(*cee, program).leaked, 0u);
}

TEST(cee_struct_values_are_copied)
{
    auto cee = test::language_file("examples/cee/cee.lang");
    // Assignment copies, including nested structs; pointers share.
    CHECK_EQ(test::run(*cee, std::string(kShapes) + R"~(
        struct Line { Point from; Point to; };
        int main() {
            Line a;
            a.to.x = 1;
            Line b = a;
            b.to.x = 2;
            Point* shared = new Point;
            Point* alias = shared;
            alias->y = 9;
            Point[] points = {a.to, b.to};
            points[0].x = 5;
            print(a.to.x, b.to.x, shared->y, points[0].x, a.to.x);
            delete shared;
            return 0;
        }
    )~"),
             "1 2 9 5 1\n");
}

TEST(cee_struct_type_errors)
{
    auto cee = test::language_file("examples/cee/cee.lang");
    auto run = [&](const std::string& body) { return test::run(*cee, std::string(kShapes) + body); };
    CHECK_ERROR(run("int main() { Point p; p.z = 1; return 0; }"), "'Point' has no field 'z'");
    CHECK_ERROR(run("int main() { Point* p = new Point; p.x = 1; return 0; }"), "'ptr(Point)' has no field 'x'");
    CHECK_ERROR(run("int main() { Point p; p->x = 1; return 0; }"), "found Point, expected ptr(?a)");
    CHECK_ERROR(run("int main() { Point p; p.x = true; return 0; }"), "found bool, expected int");
    CHECK_ERROR(run("int main() { Point p; Node n; p = n; return 0; }"), "found Node, expected Point");
    CHECK_ERROR(run("int main() { Foo f; return 0; }"), "the type 'Foo' is not declared");
    CHECK_ERROR(run("struct Point { int z; }; int main() { return 0; }"), "the type 'Point' is already declared");
    CHECK_ERROR(test::run(*cee, "struct P { int x; int x; }; int main() { return 0; }"), "'P' already has a field 'x'");
    CHECK_ERROR(run("int main() { delete 5; return 0; }"), "found int, expected ptr(?a)");
    CHECK_ERROR(run("int main() { int* p = new bool; return 0; }"), "found ptr(bool), expected ptr(int)");
    CHECK_ERROR(run("int main() { auto q = null; q->x = 1; return 0; }"), "the type is not known here (it is ?a)");
    // Struct names and variable names live in different namespaces, as in C.
    CHECK_EQ(run("int main() { Point Point; Point.x = 3; print(Point.x); return 0; }"), "3\n");
}

TEST(cee_memory_errors_are_caught_at_run_time)
{
    auto cee = test::language_file("examples/cee/cee.lang");
    auto run = [&](const std::string& body) { return test::run(*cee, std::string(kShapes) + body); };
    CHECK_ERROR(run("int main() {\n int* p = new int[3];\n delete p;\n print(p[0]);\n return 0; }"),
                "use after free: this memory was deleted at program:4:");
    CHECK_ERROR(run("int main() { Node* n = new Node; Node* m = n; delete n; m->v = 1; return 0; }"), "use after free");
    CHECK_ERROR(run("int main() { int* p = new int; delete p; delete p; return 0; }"), "double delete");
    CHECK_ERROR(run("int main() { int a[3]; delete a; return 0; }"), "delete needs memory allocated with new");
    CHECK_ERROR(run("int main() { Node* n = null; print(n->v); return 0; }"), "cannot dereference nil (a null pointer)");
    // delete null does nothing, as in C++. A dangling pointer can still be
    // copied, compared and printed; only using the memory is an error.
    CHECK_EQ(run("int main() { Node* n = null; delete n; n = new Node; Node* d = n; delete n; "
                 "print(d == n, d); return 0; }"),
             "true <dangling pointer>\n");
}

TEST(cee_pointers_to_variables_fields_and_elements)
{
    auto cee = test::language_file("examples/cee/cee.lang");
    auto run = [&](const std::string& body) { return test::run(*cee, std::string(kShapes) + body); };
    // swap through pointers to variables (the variables move into cells).
    CHECK_EQ(run("void swap(int* a, int* b) { int t = *a; *a = *b; *b = t; }\n"
                 "int main() { int x = 1; int y = 2; swap(&x, &y); print(x, y); return 0; }"),
             "2 1\n");
    // A pointer to a pointer, and equality by place.
    CHECK_EQ(run("int main() { int x = 1; int* p = &x; int** pp = &p; **pp = 5; (*p)++;\n"
                 "print(x, p == &x, &x == &x, p == null); return 0; }"),
             "6 true true false\n");
    // Fields and elements; &p[i] moves within an array, p[i] reads there.
    CHECK_EQ(run("int main() { Point s; int* y = &s.y; *y = 4; int[] a = {1, 2, 3}; int* m = &a[1];\n"
                 "m[1] = 30; *m += 18; print(s, a[1], a[2], len(m), *&a[0]); return 0; }"),
             "{x: 0, y: 4} 20 30 2 1\n");
    // Assigning a whole struct through a pointer replaces the variable's value.
    CHECK_EQ(run("int main() { Point a; Point* p = &a; Point b; b.x = 9; *p = b; b.x = 1; print(a.x, p->x); return 0; }"),
             "9 9\n");
    // A pointer captured by a closure-free loop: each &i is the same variable.
    CHECK_EQ(run("int main() { int total = 0; int* t = &total; for (int i = 1; i <= 4; i++) { *t += i; } print(total); return 0; }"),
             "10\n");
}

TEST(cee_pointer_errors)
{
    auto cee = test::language_file("examples/cee/cee.lang");
    auto run = [&](const std::string& body) { return test::run(*cee, std::string(kShapes) + body); };
    // Types: *x needs a pointer, &x has a pointer type.
    CHECK_ERROR(run("int main() { int x = 1; print(*x); return 0; }"), "type mismatch: found int, expected ptr(");
    CHECK_ERROR(run("int main() { int x = 1; int y = &x; return 0; }"), "found ptr(int), expected int");
    CHECK_ERROR(run("int main() { bool b = true; int* p = &b; return 0; }"), "found ptr(bool), expected ptr(int)");
    // Only places have addresses.
    CHECK_ERROR(run("int f() { return 1; } int main() { int* p = &f(); return 0; }"),
                "cannot take the address of this expression");
    CHECK_ERROR(run("int main() { int* p = &5; return 0; }"), "cannot take the address of this expression");
    // At run time: null, moving a pointer to a variable, delete in the middle.
    CHECK_ERROR(run("int main() { int* p = null; *p = 1; return 0; }"), "cannot dereference nil (a null pointer)");
    CHECK_ERROR(run("int main() { int x = 1; int* p = &x; print(p[1]); return 0; }"),
                "only a pointer into an array can be indexed with a number other than 0");
    CHECK_ERROR(run("int main() { int* a = new int[3]; delete &a[1]; return 0; }"), "points into the middle of an array");
    CHECK_ERROR(run("int main() { int x = 1; delete &x; return 0; }"), "this one points to a variable");
    CHECK_ERROR(run("int main() { int[] a = {1, 2}; int* p = &a[2]; return 0; }"), "out of");
    CHECK_ERROR(run("int main() { int* a = new int[2]; int* b = &a[1]; delete a; print(*b); return 0; }"), "use after free");
}

TEST(cee_leaks_are_counted)
{
    auto cee = test::language_file("examples/cee/cee.lang");
    // Two nodes are lost when the pointer is overwritten (the collector finds
    // them, or they are still there at the end); the third is deleted.
    omni::HeapStats stats = cee_heap(*cee, std::string(kShapes) + R"~(
        int main() {
            Node* n = new Node;
            n->next = new Node;
            n = new Node;
            delete n;
            int i = 0;
            while (i < 3000) { Point p; i++; }   // automatic values are no leaks
            return 0;
        }
    )~");
    CHECK_EQ(stats.leaked, 2u);
}
